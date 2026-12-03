/* Exercise the real periodic helper and logger with empty job bodies.
 * One or four workers; no SUMO, TraCI, signal logic or shared-memory dashboard.
 * Usage: probe_runtime <handler_samples> <1|4> <jobs.csv> [cpu]
 */
#include "rt_task.h"
#include "logbuf.h"
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned long G_samples;

static void stop(int signal_number)
{
    (void)signal_number;
    gl_rt_request_stop();
}

static void *worker(void *argument)
{
    gl_rt_task_t *self = argument;
    gl_rt_task_start(self);
    while (!gl_rt_should_stop()) {
        if (!strcmp(self->name,"emergency_handler") && self->job_seq+1 >= G_samples) {
            gl_rt_task_finish(self);
            gl_rt_request_stop();
            break;
        }
        gl_rt_task_sleep_until_next_period(self);
    }
    gl_rt_task_finish(self);
    return NULL;
}

int main(int argc,char **argv)
{
    char *end = NULL;
    if (argc != 4 && argc != 5) return 1;
    errno = 0;
    G_samples = strtoul(argv[1],&end,10);
    if (errno || *end || !G_samples || G_samples > 150000 ||
        (strcmp(argv[2],"1") && strcmp(argv[2],"4"))) return 1;
    if (argc==5) {
        errno=0;
        long cpu=strtol(argv[4],&end,10);
        if (errno || end==argv[4] || *end || cpu<0 || cpu>65535 || gl_rt_set_cpu((int)cpu)) return 1;
    }
    signal(SIGINT,stop);
    signal(SIGTERM,stop);
    gl_rt_require_fifo(true);
    gl_rt_task_t tasks[] = {
        {.name="emergency_handler",.prio=94,.period_ns=50000000,.deadline_ns=100000000,.enforce_deadline=true,.entry=worker},
        {.name="watchdog",.prio=95,.period_ns=200000000,.deadline_ns=200000000,.enforce_deadline=true,.entry=worker},
        {.name="traci_gateway",.prio=93,.period_ns=50000000,.deadline_ns=100000000,.entry=worker},
        {.name="phase_planner",.prio=90,.period_ns=500000000,.deadline_ns=500000000,.entry=worker},
    };
    unsigned count = !strcmp(argv[2],"4") ? 4 : 1;
    unsigned created = 0;
    for (;created<count;++created) {
        tasks[created].arg = &tasks[created];
        if (gl_rt_task_create(&tasks[created])) { gl_rt_request_failure(); break; }
    }
    for (unsigned i=0;i<created;++i) gl_rt_task_join(&tasks[i]);
    if (gl_logbuf_flush_csv(argv[3])) return 3;
    if (created != count || tasks[0].job_seq != G_samples) return 1;
    return gl_rt_failed() ? 2 : 0;
}
