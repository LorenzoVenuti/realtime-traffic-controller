/* Deterministic admission/state tests. Scheduling is intentionally stubbed. */
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <stdatomic.h>
#include <stdint.h>
#include "rt_task.h"
#include "cmdq.h"
#include "measurement.h"

int gl_mutex_init_pi(pthread_mutex_t *mutex) { return pthread_mutex_init(mutex, NULL); }
void gl_rt_task_start(gl_rt_task_t *task) { (void)task; }
void gl_rt_task_finish(gl_rt_task_t *task) { (void)task; }
void gl_rt_task_sleep_until_next_period(gl_rt_task_t *task) { (void)task; }
bool gl_rt_should_stop(void) { return true; }

#include "../controller/src/watchdog.c"

static atomic_uint red_seen;
static void *producer(void *argument)
{
    bool urgent=(uintptr_t)argument!=0;
    for(unsigned i=0;i<2000;++i) {
        gl_cmd_t command={.type=GL_CMD_SET_PHASE,.prio=urgent?GL_CMDPRIO_EMERGENCY:GL_CMDPRIO_PLANNER,
                          .tl_idx=(int)(i%4),.phase=1};
        (void)gl_cmdq_push(&command);
    }
    return NULL;
}
static void *consumer(void *argument)
{
    (void)argument;
    for(unsigned i=0;i<15000;++i) {
        gl_cmd_t command;
        if(gl_cmdq_pop(&command)==0) {
            if(command.type==GL_CMD_FAILSAFE) atomic_fetch_or(&red_seen,1U<<command.tl_idx);
            gl_measure_command_finished(command.id,1,1,0,"state_confirmed");
            gl_cmdq_complete(command.id);
        }
    }
    return NULL;
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    assert(gl_cmdq_init() == 0);
    gl_cmd_t ordinary = { .type = GL_CMD_SET_PHASE, .prio = GL_CMDPRIO_PLANNER,
                         .tl_idx = 0, .phase = 1 };
    if (!strcmp(argv[1], "saturation")) {
        int inserted = 0;
        while (gl_cmdq_push(&ordinary) == 0) ++inserted;
        assert(inserted == 32);
        gl_watchdog_trigger_failsafe("saturated queue");
        gl_watchdog_trigger_failsafe("idempotent trigger");
        assert(gl_watchdog_failsafe_active());
        assert(gl_cmdq_push(&ordinary) == -1);
        unsigned seen = 0;
        gl_cmd_t command;
        while (gl_cmdq_pop(&command) == 0) {
            assert(command.type == GL_CMD_FAILSAFE);
            assert(!(seen & (1U << command.tl_idx)));
            seen |= 1U << command.tl_idx;
        }
        assert(seen == 15);
    } else if (!strcmp(argv[1], "batch")) {
        for (int i = 0; i < 31; ++i) assert(gl_cmdq_push(&ordinary) == 0);
        gl_cmd_t pair[2] = { ordinary, ordinary };
        assert(gl_cmdq_push_batch(pair, 2, NULL) == -1);
        int count = 0;
        while (gl_cmdq_pop(&ordinary) == 0) ++count;
        assert(count == 31);
    } else if (!strcmp(argv[1], "program")) {
        assert(gl_cmdq_push(&ordinary) == 0);
        gl_cmd_t program = { .type = GL_CMD_SET_PROGRAM, .prio = GL_CMDPRIO_EMERGENCY,
                             .tl_idx = 0, .program = "emergency_we" };
        assert(gl_cmdq_push(&program) == 0);
        assert(gl_cmdq_pop(&ordinary) == 0 && ordinary.type == GL_CMD_SET_PROGRAM);
        assert(gl_cmdq_pop(&ordinary) == -1);
    } else if (!strcmp(argv[1], "startup")) {
        gl_rt_task_t frozen = { .name = "first-job-never-completes", .period_ns = 50000000 };
        assert(gl_watchdog_register(&frozen) == 0);
        struct timespec future = G_watched[0].registered_at;
        future.tv_sec += 5;
        check_watchdog_at(&future);
        assert(gl_watchdog_failsafe_active());
    } else if (!strcmp(argv[1], "priority")) {
        assert(gl_cmdq_push(&ordinary) == 0);
        gl_cmd_t urgent = ordinary;
        urgent.prio = GL_CMDPRIO_EMERGENCY;
        urgent.tl_idx = 1;
        uint64_t ids[2];
        gl_cmd_t pair[2] = { urgent, urgent };
        pair[1].tl_idx=2;
        assert(gl_cmdq_push_batch(pair, 2, ids) == 0);
        assert(gl_cmdq_pop_urgent(&urgent) == 0 && urgent.id == ids[0]);
        assert(gl_cmdq_pop_urgent(&urgent) == 0 && urgent.id == ids[1]);
        assert(gl_cmdq_pop_urgent(&urgent) == -1);
        assert(gl_cmdq_pop(&urgent) == 0 && urgent.prio == GL_CMDPRIO_PLANNER);
    } else if (!strcmp(argv[1], "reserved")) {
        ordinary.tl_idx=3;
        for(int i=0;i<32;++i) assert(gl_cmdq_push(&ordinary)==0);
        gl_cmd_t critical=ordinary; critical.prio=GL_CMDPRIO_EMERGENCY;
        gl_cmd_t group[4]; uint64_t ids[4];
        for(int i=0;i<4;++i) { group[i]=critical; group[i].tl_idx=i; }
        assert(gl_cmdq_push_batch(group,4,ids)==0);
        for(int i=0;i<4;++i) assert(gl_cmdq_pop(&critical)==0 && critical.id==ids[i]);
        assert(gl_cmdq_push(&critical)==-1); /* Active work owns all four entries. */
        gl_cmdq_complete(ids[0]);
        critical.tl_idx=1;
        assert(gl_cmdq_push(&critical)==-1); /* No duplicate active TL, even with room. */
        critical.tl_idx=0;
        assert(gl_cmdq_push(&critical)==0);
        gl_watchdog_trigger_failsafe("reserved path override");
        unsigned seen=0;
        while(gl_cmdq_pop(&critical)==0) { assert(critical.type==GL_CMD_FAILSAFE); seen|=1U<<critical.tl_idx; }
        assert(seen==15);
    } else if (!strcmp(argv[1], "late")) {
        ordinary.prio=GL_CMDPRIO_EMERGENCY;
        ordinary.deadline_ns=100;
        assert(gl_cmdq_push(&ordinary)==0);
        assert(gl_cmdq_pop(&ordinary)==0);
        gl_measure_command_finished(ordinary.id,90,101,0,"state_confirmed");
        assert(gl_measure_command_result(ordinary.id)==GL_COMMAND_FAILED);
        gl_measure_command_finished(ordinary.id,90,99,0,"state_confirmed");
        assert(gl_measure_command_result(ordinary.id)==GL_COMMAND_FAILED);
        gl_cmdq_complete(ordinary.id);
    } else if (!strcmp(argv[1], "contention")) {
        pthread_t threads[4];
        assert(pthread_create(&threads[0],NULL,producer,(void *)(uintptr_t)0)==0);
        assert(pthread_create(&threads[1],NULL,producer,(void *)(uintptr_t)1)==0);
        assert(pthread_create(&threads[2],NULL,consumer,NULL)==0);
        assert(pthread_create(&threads[3],NULL,producer,(void *)(uintptr_t)0)==0);
        for(unsigned i=0;i<4;++i) assert(pthread_join(threads[i],NULL)==0);
        gl_watchdog_trigger_failsafe("contention shutdown");
        gl_cmd_t command;
        while(gl_cmdq_pop(&command)==0) {
            assert(command.type==GL_CMD_FAILSAFE);
            atomic_fetch_or(&red_seen,1U<<command.tl_idx);
            gl_cmdq_complete(command.id);
        }
        assert(atomic_load(&red_seen)==15);
    } else return 2;
    puts("PASS");
    return 0;
}
