/* Queue lock protects bounded metadata only; active transitions retain capacity. */
#include "cmdq.h"
#include "common.h"
#include "rt_task.h"
#include "measurement.h"
#include <pthread.h>
#include <stdbool.h>
#include <string.h>
#define CMDQ_CAP 32
#define CRITICAL_CAP GL_NUM_INTERSECTIONS

typedef struct { bool used; bool active; uint64_t order; gl_cmd_t cmd; } slot_t;
static pthread_mutex_t G_mu;
static slot_t G_slots[CMDQ_CAP], G_critical[CRITICAL_CAP], G_red[GL_NUM_INTERSECTIONS];
static uint64_t G_order;
static bool G_latched;

static void enqueue(slot_t *slot,const gl_cmd_t *input)
{
    slot->cmd=*input;
    slot->cmd.id=++G_order;
    slot->cmd.enqueue_ns=gl_measure_now_ns();
    if(slot->cmd.prio>=GL_CMDPRIO_EMERGENCY && slot->cmd.start_deadline_ns==0)
        slot->cmd.start_deadline_ns=slot->cmd.enqueue_ns+GL_EMERGENCY_START_NS;
    slot->order=G_order; slot->used=true; slot->active=false;
    gl_measure_command_enqueued(&slot->cmd);
}
static void cancel(slot_t *slot,const char *reason)
{
    gl_measure_command_finished(slot->cmd.id,0,0,-1.0,reason);
    slot->used=false;
}
int gl_cmdq_init(void)
{
    memset(G_slots,0,sizeof G_slots); memset(G_critical,0,sizeof G_critical);
    memset(G_red,0,sizeof G_red); G_order=0; G_latched=false;
    return gl_mutex_init_pi(&G_mu);
}
int gl_cmdq_push(const gl_cmd_t *command) { return gl_cmdq_push_batch(command,1,NULL); }
int gl_cmdq_push_batch(const gl_cmd_t *commands,size_t count,uint64_t *ids)
{
    if(!commands || count==0 || count>CMDQ_CAP) return -1;
    bool critical=commands[0].prio>=GL_CMDPRIO_EMERGENCY;
    if(critical && count>CRITICAL_CAP) return -1;
    uint64_t now=gl_measure_now_ns();
    for(size_t k=0;k<count;++k)
        if(commands[k].tl_idx<0 || commands[k].tl_idx>=GL_NUM_INTERSECTIONS ||
           (commands[k].type!=GL_CMD_SET_PHASE && commands[k].type!=GL_CMD_SET_PROGRAM) ||
           (commands[k].prio>=GL_CMDPRIO_EMERGENCY)!=critical ||
           (commands[k].decision_deadline_ns && now>commands[k].decision_deadline_ns)) return -1;
    pthread_mutex_lock(&G_mu);
    now=gl_measure_now_ns();
    bool expired=false;
    for(size_t k=0;k<count;++k)
        expired |= commands[k].decision_deadline_ns && now>commands[k].decision_deadline_ns;
    if(G_latched || expired) { pthread_mutex_unlock(&G_mu); return -1; }
    slot_t *pool=critical?G_critical:G_slots;
    size_t capacity=critical?CRITICAL_CAP:CMDQ_CAP,free_count=0;
    for(size_t i=0;i<capacity;++i) if(!pool[i].used) ++free_count;
    if(free_count<count) { pthread_mutex_unlock(&G_mu); return -1; }
    if(critical) {
        for(size_t k=0;k<count;++k) {
            bool duplicate=false;
            for(size_t j=0;j<k;++j) duplicate |= commands[j].tl_idx==commands[k].tl_idx;
            for(size_t i=0;i<CRITICAL_CAP;++i)
                duplicate |= G_critical[i].used && G_critical[i].cmd.tl_idx==commands[k].tl_idx;
            if(duplicate) { pthread_mutex_unlock(&G_mu); return -1; }
        }
    }
    for(size_t k=0;k<count;++k)
        if(commands[k].type==GL_CMD_SET_PROGRAM)
            for(size_t i=0;i<CMDQ_CAP;++i)
                if(G_slots[i].used && G_slots[i].cmd.tl_idx==commands[k].tl_idx)
                    cancel(&G_slots[i],"superseded_program");
    size_t next=0;
    for(size_t i=0;i<capacity && next<count;++i)
        if(!pool[i].used) {
            enqueue(&pool[i],&commands[next]);
            if(ids) ids[next]=pool[i].cmd.id;
            ++next;
        }
    pthread_mutex_unlock(&G_mu);
    return 0;
}
void gl_cmdq_activate_failsafe(void)
{
    pthread_mutex_lock(&G_mu);
    if(!G_latched) {
        G_latched=true;
        for(size_t i=0;i<CMDQ_CAP;++i) if(G_slots[i].used) cancel(&G_slots[i],"cancelled_by_failsafe");
        /* The gateway alone terminates active transitions, avoiding ledger races. */
        for(size_t i=0;i<CRITICAL_CAP;++i)
            if(G_critical[i].used && !G_critical[i].active) cancel(&G_critical[i],"cancelled_by_failsafe");
        for(int i=0;i<GL_NUM_INTERSECTIONS;++i) {
            gl_cmd_t command={.type=GL_CMD_FAILSAFE,.prio=GL_CMDPRIO_FAILSAFE,.tl_idx=i};
            enqueue(&G_red[i],&command);
        }
    }
    pthread_mutex_unlock(&G_mu);
}
static int pop(gl_cmd_t *out,bool urgent_only)
{
    pthread_mutex_lock(&G_mu);
    slot_t *best=NULL;
    bool critical=false;
    for(size_t i=0;i<GL_NUM_INTERSECTIONS;++i)
        if(G_red[i].used && (!best || G_red[i].order<best->order)) best=&G_red[i];
    if(!best && !G_latched) {
        for(size_t i=0;i<CRITICAL_CAP;++i)
            if(G_critical[i].used && !G_critical[i].active && (!best || G_critical[i].order<best->order))
                best=&G_critical[i];
        if(best) critical=true;
        if(!best && !urgent_only)
            for(size_t i=0;i<CMDQ_CAP;++i)
                if(G_slots[i].used && (!best || G_slots[i].cmd.prio>best->cmd.prio ||
                   (G_slots[i].cmd.prio==best->cmd.prio && G_slots[i].order<best->order))) best=&G_slots[i];
    }
    if(best) {
        *out=best->cmd;
        if(critical) best->active=true;
        else best->used=false;
        gl_measure_command_dequeued(out->id,gl_measure_now_ns());
    }
    pthread_mutex_unlock(&G_mu);
    return best?0:-1;
}
int gl_cmdq_pop(gl_cmd_t *out) { return pop(out,false); }
int gl_cmdq_pop_urgent(gl_cmd_t *out) { return pop(out,true); }
void gl_cmdq_complete(uint64_t id)
{
    pthread_mutex_lock(&G_mu);
    for(size_t i=0;i<CRITICAL_CAP;++i)
        if(G_critical[i].used && G_critical[i].cmd.id==id) G_critical[i].used=false;
    pthread_mutex_unlock(&G_mu);
}

int gl_cmdq_shutdown(void)
{
    pthread_mutex_lock(&G_mu);
    G_latched=true;
    int critical_cancelled=0;
    for(size_t i=0;i<CMDQ_CAP;++i) if(G_slots[i].used) cancel(&G_slots[i],"cancelled_on_shutdown");
    for(size_t i=0;i<CRITICAL_CAP;++i)
        if(G_critical[i].used && !G_critical[i].active) {
            cancel(&G_critical[i],"cancelled_on_shutdown"); ++critical_cancelled;
        }
    for(size_t i=0;i<GL_NUM_INTERSECTIONS;++i) if(G_red[i].used) cancel(&G_red[i],"cancelled_on_shutdown");
    pthread_mutex_unlock(&G_mu);
    return critical_cancelled;
}
