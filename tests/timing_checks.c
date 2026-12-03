/* Exercise real completion accounting and the nominal release grid. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <sched.h>
#include "rt_task.h"
#include "logbuf.h"

static uint64_t ns(struct timespec value)
{
    return (uint64_t)value.tv_sec * 1000000000ULL + (uint64_t)value.tv_nsec;
}

static void *unused_entry(void *argument) { return argument; }

int main(int argc, char **argv)
{
    assert(argc == 2);
    if (!strcmp(argv[1],"cpu")) {
        assert(gl_rt_set_cpu(-1)==-1 && gl_rt_set_cpu(65535)==-1);
#ifdef __linux__
        int current_cpu=sched_getcpu();
        assert(current_cpu>=0 && gl_rt_set_cpu(current_cpu)==0);
#else
        assert(gl_rt_set_cpu(0)==-1);
#endif
        return 0;
    }
    if (!strcmp(argv[1], "strict")) {
        gl_rt_require_fifo(true);
        gl_rt_task_t invalid_policy = { .name = "strict", .period_ns = 1000000,
                                      .prio = 0, .entry = unused_entry };
        assert(gl_rt_task_create(&invalid_policy) == -1);
        return 0;
    }
    gl_rt_task_t task = { .name = "accounting", .period_ns = 1000000,
                         .deadline_ns = 1000000, .telemetry_slot = -1 };
    gl_rt_task_start(&task);
    uint64_t origin = ns(task.job_release);
    struct timespec delay = { .tv_sec = 0, .tv_nsec = 4000000 };
    nanosleep(&delay, NULL);
    gl_rt_task_finish(&task);
    assert(task.job_seq == 1 && task.deadline_misses == 1);
    assert((ns(task.next_release) - origin) % 1000000ULL == 0);
    assert(ns(task.next_release) > origin + 4000000ULL);
    gl_rt_task_finish(&task);
    assert(task.job_seq == 1); /* An early exit is recorded exactly once. */
    assert(gl_logbuf_flush_csv(argv[1]) == 0);
    puts("PASS");
    return 0;
}
