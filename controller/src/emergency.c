/* Periodic wrapper; each intersection has one bounded shared reservation. */
#include "emergency.h"
#include "emergency_core.h"
#include "cmdq.h"
#include "eventlog.h"
#include "measurement.h"
#include "rt_task.h"
#include "tl_config.h"
#include "watchdog.h"
#include <stdatomic.h>
#include <string.h>

static atomic_uint G_reserved;

bool gl_emergency_controls_tl(int index)
{
    return index>=0 && index<GL_NUM_INTERSECTIONS &&
           (atomic_load(&G_reserved) & (1U<<index))!=0;
}

void *gl_emergency_task(void *argument)
{
    gl_rt_task_t *self=argument;
    gl_rt_task_start(self);
    gl_emergency_core_t state;
    gl_emergency_core_init(&state);
    uint64_t pending[GL_NUM_INTERSECTIONS]={0};
    while(!gl_rt_should_stop()) {
        gl_snapshot_t snapshot;
        gl_snapshot_read(&snapshot);
        self->job_snapshot_age_ns=gl_snapshot_age_ns(&snapshot);
        self->job_sample_age_ns=gl_snapshot_sample_age_ns(&snapshot);
        if(snapshot.valid && self->job_sample_age_ns>GL_SNAPSHOT_MAX_AGE_NS)
            gl_watchdog_trigger_failsafe("emergency snapshot expired");
        if(!gl_watchdog_failsafe_active()) {
            bool completed[GL_NUM_INTERSECTIONS]={false},failed[GL_NUM_INTERSECTIONS]={false};
            for(int tl=0;tl<GL_NUM_INTERSECTIONS;++tl) {
                if(!pending[tl]) continue;
                gl_command_result_t result=gl_measure_command_result(pending[tl]);
                completed[tl]=result==GL_COMMAND_CONFIRMED;
                failed[tl]=result==GL_COMMAND_FAILED;
            }
            gl_emergency_action_t action;
            gl_emergency_core_step(&state,&snapshot,gl_measure_now_ns(),completed,failed,&action);
            for(int tl=0;tl<GL_NUM_INTERSECTIONS;++tl)
                if(!state.pending[tl]) pending[tl]=0;
            atomic_store(&G_reserved,action.reserved);
            if(action.fault) gl_watchdog_trigger_failsafe(action.fault);
            for(size_t i=0;i<action.notice_count;++i) {
                const gl_emergency_notice_t *record=&action.notices[i];
                gl_emergency_event_t kind=record->kind==GL_NOTICE_DETECT ? GL_EV_DETECT :
                    record->kind==GL_NOTICE_CLEAR ? GL_EV_CLEAR : GL_EV_ZONE;
                gl_eventlog_emergency(snapshot.sim_time,kind,record->tl_idx,0,
                                      record->vehicle,record->road,record->distance);
            }
            if(action.count && !gl_watchdog_failsafe_active()) {
                gl_cmd_t commands[GL_NUM_INTERSECTIONS]={0};
                uint64_t ids[GL_NUM_INTERSECTIONS]={0};
                double scale=(double)self->period_ns/(double)GL_PERIOD_EMERGENCY_NS;
                for(size_t i=0;i<action.count;++i) {
                    const gl_emergency_request_t *request=&action.requests[i];
                    gl_cmd_t *command=&commands[i];
                    command->type=GL_CMD_SET_PROGRAM;
                    command->prio=GL_CMDPRIO_EMERGENCY;
                    command->tl_idx=request->tl_idx;
                    const char *program=request->emergency ? GL_PROG_EMERGENCY : GL_PROG_STATIC;
                    memcpy(command->program,program,strlen(program)+1);
                    command->origin_wall_ns=request->origin_ns;
                    command->origin_sim_time_s=request->origin_sim;
                    command->decision_deadline_ns=request->origin_ns+GL_EMERGENCY_DECISION_NS;
                    command->deadline_ns=request->origin_ns+(uint64_t)((GL_EMERGENCY_COMPLETE_S*scale+1.0)*1e9);
                    command->deadline_sim=request->origin_sim+GL_EMERGENCY_COMPLETE_S;
                    if(request->emergency) memcpy(command->origin_vehicle,request->vehicle,sizeof command->origin_vehicle);
                }
                if(gl_cmdq_push_batch(commands,action.count,ids)!=0)
                    gl_watchdog_trigger_failsafe("critical transition admission failed");
                else {
                    gl_emergency_core_admitted(&state,&action);
                    for(size_t i=0;i<action.count;++i) {
                        const gl_emergency_request_t *request=&action.requests[i];
                        pending[request->tl_idx]=ids[i];
                        gl_eventlog_emergency(snapshot.sim_time,request->emergency ? GL_EV_PREEMPT : GL_EV_RESTORE,
                            request->tl_idx,ids[i],request->vehicle,"",request->distance);
                    }
                }
            }
        }
        gl_rt_task_sleep_until_next_period(self);
    }
    gl_rt_task_finish(self);
    return NULL;
}
