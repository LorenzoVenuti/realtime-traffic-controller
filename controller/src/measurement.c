#include "measurement.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define STEP_CAP 50000
#define COMMAND_CAP 50000
#define SIGNAL_CAP 50000

typedef struct {
    gl_cmd_t cmd;
    _Atomic int result;
    uint64_t dequeue_ns;
    uint64_t ack_ns;
    uint64_t observed_ns;
    uint64_t first_state_ns;
    double first_state_sim;
    double observed_sim_time_s;
    const char *status;
} command_measure_t;

typedef struct {
    uint64_t id,ack_ns,at_ns;
    double sim;
    const char *stage;
    char state[32];
} signal_measure_t;
static signal_measure_t G_signals[SIGNAL_CAP];
static size_t G_signal_count;
typedef struct {
    double sim_time_s;
    uint64_t start_ns, end_ns;
    int result;
    traci_io_measure_t io;
} io_measure_t;
static io_measure_t G_io[STEP_CAP];
static size_t G_io_count;
static bool G_io_overflow;
static gl_step_measure_t G_steps[STEP_CAP];
static command_measure_t G_commands[COMMAND_CAP];
static _Atomic size_t G_step_count = 0;
static _Atomic size_t G_command_count = 0;
static _Atomic bool G_command_overflow = false;

uint64_t gl_measure_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

void gl_measure_step(const gl_step_measure_t *record)
{
    size_t i = atomic_fetch_add(&G_step_count, 1);
    if (i < STEP_CAP) G_steps[i] = *record;
}

void gl_measure_simstep_io(double sim_time_s, uint64_t start_ns, uint64_t end_ns,
                           int result, const traci_io_measure_t *io)
{
    if (!io || !io->enabled) return;
    if (G_io_count >= STEP_CAP) { G_io_overflow = true; return; }
    G_io[G_io_count++] = (io_measure_t){.sim_time_s=sim_time_s,.start_ns=start_ns,
                                      .end_ns=end_ns,.result=result,.io=*io};
}

/* Called while the command queue mutex is held; IDs start at one. */
void gl_measure_command_enqueued(const gl_cmd_t *cmd)
{
    size_t i = (size_t)(cmd->id - 1);
    if (i >= COMMAND_CAP) { atomic_store(&G_command_overflow, true); return; }
    atomic_store(&G_commands[i].result, GL_COMMAND_PENDING);
    G_commands[i].cmd = *cmd;
    G_commands[i].status = "queued";
    atomic_store(&G_command_count, i + 1);
}

void gl_measure_command_dequeued(uint64_t id, uint64_t at_ns)
{
    if (id > 0 && id <= COMMAND_CAP)
        G_commands[id - 1].dequeue_ns = at_ns;
}

void gl_measure_command_finished(uint64_t id, uint64_t ack_ns,
                                 uint64_t observed_ns, double observed_sim_time_s,
                                 const char *status)
{
    if (id == 0 || id > COMMAND_CAP) return;
    command_measure_t *r = &G_commands[id - 1];
    if (atomic_load_explicit(&r->result,memory_order_acquire) != GL_COMMAND_PENDING) return;
    bool success = strcmp(status,"state_confirmed")==0 || strcmp(status,"program_confirmed")==0;
    if (success && ((r->cmd.deadline_ns && observed_ns>r->cmd.deadline_ns) ||
        (r->cmd.deadline_sim>0 && observed_sim_time_s>r->cmd.deadline_sim+1e-9)))
        status="deadline_missed";
    if(!r->ack_ns) r->ack_ns = ack_ns;
    r->observed_ns = observed_ns;
    r->observed_sim_time_s = observed_sim_time_s;
    r->status = status;
    atomic_store_explicit(&r->result,
        strcmp(status, "state_confirmed") == 0 || strcmp(status, "program_confirmed") == 0
        ? GL_COMMAND_CONFIRMED : GL_COMMAND_FAILED, memory_order_release);
}

gl_command_result_t gl_measure_command_result(uint64_t id)
{
    if (id == 0 || id > COMMAND_CAP) return GL_COMMAND_FAILED;
    return (gl_command_result_t)atomic_load_explicit(&G_commands[id - 1].result, memory_order_acquire);
}

void gl_measure_signal_stage(uint64_t id,const char *stage,uint64_t ack_ns,uint64_t at_ns,double sim,
                             const char *state)
{
    if(id==0 || id>COMMAND_CAP) return;
    command_measure_t *command=&G_commands[id-1];
    if(!command->ack_ns) command->ack_ns=ack_ns;
    if(!command->first_state_ns) {
        command->first_state_ns=at_ns;
        command->first_state_sim=sim;
    }
    size_t i=G_signal_count++;
    if(i>=SIGNAL_CAP) return;
    signal_measure_t *record=&G_signals[i];
    record->id=id; record->ack_ns=ack_ns; record->at_ns=at_ns; record->sim=sim; record->stage=stage;
    size_t length=strnlen(state,sizeof record->state-1);
    memcpy(record->state,state,length); record->state[length]='\0';
}

int gl_measure_flush_csv(const char *directory)
{
    char path[512];
    snprintf(path, sizeof path, "%s/gateway_steps.csv", directory);
    FILE *f = fopen(path, "w");
    if (!f) return -1;
    fprintf(f, "sim_time_s,step_ns,simstep_ns,vehicle_ids_ns,vehicle_type_ns,vclass_ns,emergency_attrs_ns,vehicle_count,vehicle_type_calls,vclass_calls,emergency_attr_calls\n");
    size_t n = atomic_load(&G_step_count);
    if (n > STEP_CAP) n = STEP_CAP;
    for (size_t i = 0; i < n; ++i) {
        const gl_step_measure_t *r = &G_steps[i];
        fprintf(f, "%.3f,%llu,%llu,%llu,%llu,%llu,%llu,%u,%u,%u,%u\n",
                r->sim_time_s, (unsigned long long)r->step_ns,
                (unsigned long long)r->simstep_ns,
                (unsigned long long)r->vehicle_ids_ns,
                (unsigned long long)r->vehicle_type_ns,
                (unsigned long long)r->vclass_ns,
                (unsigned long long)r->emergency_attrs_ns,
                r->vehicle_count, r->vehicle_type_calls, r->vclass_calls,
                r->emergency_attr_calls);
    }
    if (ferror(f)) { fclose(f); return -1; }
    if (fclose(f) != 0) return -1;

    snprintf(path, sizeof path, "%s/commands.csv", directory);
    f = fopen(path, "w");
    if (!f) return -1;
    fprintf(f, "id,type,tl_idx,phase,program,enqueue_ns,dequeue_ns,ack_ns,observed_ns,status,origin_wall_ns,origin_sim_time_s,origin_vehicle,observed_sim_time_s,decision_deadline_ns,start_deadline_ns,deadline_ns,deadline_sim,first_state_ns,first_state_sim\n");
    n = atomic_load(&G_command_count);
    if (n > COMMAND_CAP) n = COMMAND_CAP;
    for (size_t i = 0; i < n; ++i) {
        const command_measure_t *r = &G_commands[i];
        fprintf(f, "%llu,%d,%d,%d,%s,%llu,%llu,%llu,%llu,%s,%llu,%.3f,%s,%.3f,%llu,%llu,%llu,%.3f,%llu,%.3f\n",
                (unsigned long long)r->cmd.id, r->cmd.type, r->cmd.tl_idx,
                r->cmd.phase, r->cmd.program,
                (unsigned long long)r->cmd.enqueue_ns,
                (unsigned long long)r->dequeue_ns,
                (unsigned long long)r->ack_ns,
                (unsigned long long)r->observed_ns,
                r->status ? r->status : "unknown",
                (unsigned long long)r->cmd.origin_wall_ns,
                r->cmd.origin_sim_time_s, r->cmd.origin_vehicle,
                r->observed_sim_time_s,
                (unsigned long long)r->cmd.decision_deadline_ns,
                (unsigned long long)r->cmd.start_deadline_ns,
                (unsigned long long)r->cmd.deadline_ns,r->cmd.deadline_sim,
                (unsigned long long)r->first_state_ns,r->first_state_sim);
    }
    if (ferror(f)) { fclose(f); return -1; }
    if (fclose(f) != 0) return -1;
    snprintf(path,sizeof path,"%s/signal_stages.csv",directory);
    f=fopen(path,"w");
    if(!f) return -1;
    fprintf(f,"id,stage,at_ns,sim_time_s,state,ack_ns\n");
    n=G_signal_count>SIGNAL_CAP ? SIGNAL_CAP : G_signal_count;
    for(size_t i=0;i<n;++i) {
        const signal_measure_t *r=&G_signals[i];
        fprintf(f,"%llu,%s,%llu,%.3f,%s,%llu\n",(unsigned long long)r->id,r->stage,
                (unsigned long long)r->at_ns,r->sim,r->state,(unsigned long long)r->ack_ns);
    }
    if(ferror(f)) { fclose(f); return -1; }
    if(fclose(f)!=0) return -1;
    snprintf(path,sizeof path,"%s/gateway_io.csv",directory);
    f=fopen(path,"w");
    if(!f) return -1;
    fprintf(f,"sim_time_s,start_ns,end_ns,result,wait_ns,send_ns,receive_ns,bytes_sent,bytes_received,wait_calls,send_calls,receive_calls\n");
    for(size_t i=0;i<G_io_count;++i) {
        const io_measure_t *r=&G_io[i];
        fprintf(f,"%.3f,%llu,%llu,%d,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu\n",
                r->sim_time_s,(unsigned long long)r->start_ns,(unsigned long long)r->end_ns,r->result,
                (unsigned long long)r->io.wait_ns,(unsigned long long)r->io.send_ns,
                (unsigned long long)r->io.receive_ns,(unsigned long long)r->io.bytes_sent,
                (unsigned long long)r->io.bytes_received,(unsigned long long)r->io.wait_calls,
                (unsigned long long)r->io.send_calls,(unsigned long long)r->io.receive_calls);
    }
    if(ferror(f)) { fclose(f); return -1; }
    if(fclose(f)!=0) return -1;
    return G_io_overflow || atomic_load(&G_step_count)>STEP_CAP || atomic_load(&G_command_overflow) ||
           G_signal_count>SIGNAL_CAP ? -1 : 0;
}
