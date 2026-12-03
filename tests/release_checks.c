/* Synthetic-clock regression: real task helper, deterministic input delays. */
#include "rt_task.h"
#include "logbuf.h"
#include <assert.h>
#include <string.h>
#include <errno.h>
static uint64_t wall=1000000000, cpu, delay;
static int sleep_failure;
static unsigned faults;
static uint64_t ns(struct timespec t) { return (uint64_t)t.tv_sec*1000000000+t.tv_nsec; }
static struct timespec ts(uint64_t n) { return (struct timespec){(time_t)(n/1000000000),(long)(n%1000000000)}; }
int clock_gettime(clockid_t id,struct timespec *out) { *out=ts(id==CLOCK_THREAD_CPUTIME_ID?cpu:wall); return 0; }
int nanosleep(const struct timespec *time,struct timespec *left) { (void)left; if(sleep_failure){errno=EINVAL;return -1;} wall+=ns(*time)+delay; delay=0; return 0; }
#ifndef __APPLE__
int clock_nanosleep(clockid_t id,int flags,const struct timespec *time,struct timespec *left)
{ (void)id;(void)flags;(void)left; if(sleep_failure)return EINVAL; if(ns(*time)>wall)wall=ns(*time);wall+=delay;delay=0;return 0; }
#endif
static void work(uint64_t duration) { wall+=duration;cpu+=duration; }
static void fault(const char *reason) { assert(reason && *reason);++faults; }
int main(int argc,char **argv)
{
    assert(argc==3);
    gl_rt_set_fault_handler(fault);
    gl_rt_task_t task={.name="critical",.period_ns=50000000,.deadline_ns=100000000,
                      .enforce_deadline=true,.telemetry_slot=-1};
    gl_rt_task_start(&task);
    uint64_t origin=ns(task.job_release);
    work(10000);
    if(!strcmp(argv[1],"sleep_error")) {
        sleep_failure=1;
        gl_rt_task_sleep_until_next_period(&task);
        assert(gl_rt_failed() && gl_rt_should_stop() && faults==1);
        assert(task.job_seq==1 && !task.job_open);
        return gl_logbuf_flush_csv(argv[2])!=0;
    }
    delay=!strcmp(argv[1],"body")?23069000:(!strcmp(argv[1],"overload")?150000000:69831000);
    gl_rt_task_sleep_until_next_period(&task);
    assert(ns(task.job_release)==origin+50000000);
    work(!strcmp(argv[1],"body")?27729000:11000);
    gl_rt_task_finish(&task);
    if(!strcmp(argv[1],"overload")) {
        assert(faults==1 && task.deadline_misses==1 && gl_rt_failed());
        assert(ns(task.next_release)>wall);
    } else {
        assert(!faults && !task.deadline_misses);
        assert(ns(task.next_release)==origin+100000000);
        gl_rt_task_sleep_until_next_period(&task);
        assert(ns(task.job_release)==origin+100000000);
        work(10000);
        gl_rt_task_sleep_until_next_period(&task);
        assert(ns(task.job_release)==origin+150000000);
        work(10000);
        gl_rt_task_finish(&task);
        assert(task.job_seq==4 && !task.deadline_misses);
    }
    unsigned long count=task.job_seq;
    gl_rt_task_finish(&task);
    assert(task.job_seq==count);
    return gl_logbuf_flush_csv(argv[2])!=0;
}
