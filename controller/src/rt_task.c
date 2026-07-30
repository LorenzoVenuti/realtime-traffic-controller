/*
 * rt_task.c — periodic real-time tasks (pthreads + SCHED_FIFO).
 *
 * Without the privileges for SCHED_FIFO the code falls back to SCHED_OTHER with
 * a warning. That is fine for development; for measurements it is not, which is
 * why the warning is loud and the measurement script checks for it. Real runs
 * need Linux plus either sudo or
 * `setcap cap_sys_nice+ep ./build/greenlight_rt`.
 *
 * Portability: macOS has no clock_nanosleep/TIMER_ABSTIME, so absolute sleep is
 * emulated with a relative nanosleep recomputed from CLOCK_MONOTONIC. Accurate
 * enough for functional development, NOT for the jitter measurements — those are
 * Linux only.
 */

#include "rt_task.h"
#include "common.h"
#include "logbuf.h"
#include "telemetry.h"

#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static atomic_bool g_stop = false;

/* Watchdog test hook: see gl_rt_debug_freeze in rt_task.h. Disabled by default
 * (G_freeze_after_s < 0). */
static char   G_freeze_name[32] = "";
static double G_freeze_after_s  = -1.0;

void gl_rt_debug_freeze(const char *task_name, double after_s)
{
    snprintf(G_freeze_name, sizeof G_freeze_name, "%s", task_name);
    G_freeze_after_s = after_s;
}

void gl_rt_request_stop(void)  { atomic_store(&g_stop, true);  }
bool gl_rt_should_stop (void)  { return  atomic_load(&g_stop); }

/* ---- portable absolute sleep on CLOCK_MONOTONIC ---- */
static int sleep_until_abs(const struct timespec *abs_t)
{
#if defined(__APPLE__)
    for (;;) {
        struct timespec now, rel;
        clock_gettime(CLOCK_MONOTONIC, &now);
        rel.tv_sec  = abs_t->tv_sec  - now.tv_sec;
        rel.tv_nsec = abs_t->tv_nsec - now.tv_nsec;
        if (rel.tv_nsec < 0) { rel.tv_nsec += 1000000000L; rel.tv_sec -= 1; }
        if (rel.tv_sec < 0 || (rel.tv_sec == 0 && rel.tv_nsec == 0))
            return 0;                      /* release time already passed */
        if (nanosleep(&rel, NULL) == 0)
            return 0;
        if (errno != EINTR)
            return -1;
        /* EINTR: recompute what is left and retry */
    }
#else
    int rc;
    do {
        rc = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, abs_t, NULL);
    } while (rc == EINTR);
    return rc == 0 ? 0 : -1;
#endif
}

int gl_mutex_init_pi(pthread_mutex_t *m)
{
    pthread_mutexattr_t attr;
    if (pthread_mutexattr_init(&attr) != 0)
        return pthread_mutex_init(m, NULL);

    int rc = pthread_mutexattr_setprotocol(&attr, PTHREAD_PRIO_INHERIT);
    if (rc != 0)
        fprintf(stderr, "[rt_task] WARN: PTHREAD_PRIO_INHERIT unavailable "
                        "(%s), falling back to a standard mutex.\n", strerror(rc));

    rc = pthread_mutex_init(m, &attr);
    pthread_mutexattr_destroy(&attr);
    return rc;
}

static int try_sched_fifo(pthread_attr_t *attr, int prio)
{
    int rc;
    if ((rc = pthread_attr_setinheritsched(attr, PTHREAD_EXPLICIT_SCHED)) != 0)
        return rc;
    if ((rc = pthread_attr_setschedpolicy(attr, SCHED_FIFO)) != 0)
        return rc;
    struct sched_param sp = { .sched_priority = prio };
    return pthread_attr_setschedparam(attr, &sp);
}

/* Pin the attribute set to the single core GL_RT_AFFINITY_CPU. Linux only:
 * pthread_attr_setaffinity_np is glibc-specific and does not exist on macOS or
 * BSD. Its absence does not affect functional correctness, only how repeatable
 * measurements are — and measurements are taken on Linux anyway. */
static void init_attr(pthread_attr_t *attr)
{
    pthread_attr_init(attr);
#ifdef __linux__
    cpu_set_t cpuset;
    CPU_ZERO(&cpuset);
    CPU_SET(GL_RT_AFFINITY_CPU, &cpuset);
    if (pthread_attr_setaffinity_np(attr, sizeof cpuset, &cpuset) != 0)
        fprintf(stderr, "[rt_task] WARN: setaffinity failed, measurements may be "
                        "less repeatable.\n");
#endif
}

int gl_rt_task_create(gl_rt_task_t *t)
{
    if (t->deadline_ns <= 0)
        t->deadline_ns = t->period_ns;   /* default D = T */

    t->telemetry_slot = gl_telemetry_register(t->name, t->prio, t->period_ns);

    pthread_attr_t attr;
    init_attr(&attr);

    bool fifo_ok = false;
    if (t->prio > 0) {
        if (try_sched_fifo(&attr, t->prio) == 0)
            fifo_ok = true;
    }

    int rc = pthread_create(&t->tid, &attr, t->entry, t->arg);
    if (rc == EPERM && fifo_ok) {
        /* No CAP_SYS_NICE. Retry as an ordinary thread rather than failing to
         * start: useful during development, and reported clearly enough that
         * nobody mistakes such a run for a measurement. */
        fprintf(stderr,
            "[rt_task] WARN: task '%s' cannot use SCHED_FIFO (no CAP_SYS_NICE), "
            "falling back to SCHED_OTHER.\n", t->name);
        fifo_ok = false;
        pthread_attr_destroy(&attr);
        init_attr(&attr);
        rc = pthread_create(&t->tid, &attr, t->entry, t->arg);
    }

    pthread_attr_destroy(&attr);
    if (rc != 0) {
        fprintf(stderr, "[rt_task] ERROR: pthread_create('%s') = %d (%s)\n",
                t->name, rc, strerror(rc));
        return -1;
    }
    fprintf(stderr, "[rt_task] task '%s' created (prio=%d, policy=%s, T=%ld ms)\n",
            t->name, t->prio, fifo_ok ? "SCHED_FIFO" : "SCHED_OTHER",
            t->period_ns / (1000L * 1000L));
    return 0;
}

int gl_rt_task_join(gl_rt_task_t *t)
{
    return pthread_join(t->tid, NULL);
}

static inline uint64_t ts_to_ns(const struct timespec *ts)
{
    return (uint64_t)ts->tv_sec * 1000000000ULL + (uint64_t)ts->tv_nsec;
}

void gl_rt_task_start(gl_rt_task_t *t)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    t->next_release = now;
    gl_ts_add_ns(&t->next_release, t->period_ns);

    /* Logging bootstrap: job #0 — the one running right after this call — has no
     * release time measured by a previous sleep, because there is none yet.
     * 'now' is a reasonable approximation, and it is the only imprecise job in a
     * whole run. */
    t->job_release = now;
    t->job_start   = now;
    t->job_seq     = 0;
    t->debug_start = now;

    gl_telemetry_set_state(t->telemetry_slot, GL_TASK_STATE_RUNNING);
}

void gl_rt_task_sleep_until_next_period(gl_rt_task_t *t)
{
    atomic_fetch_add(&t->heartbeat, 1);
    gl_telemetry_bump_activation(t->telemetry_slot);

    /* 'now' is the end of the job that has just finished its body: its release
     * and start were captured at the END of the previous sleep, at the bottom of
     * this same function. */
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);

    /* A deadline miss means the job finished after its own deadline
     * (job_release + deadline_ns), which is not necessarily the next release
     * (job_release + period_ns). For most tasks D == T and the two coincide; the
     * TraCI gateway is the exception — see rt_task.h and docs/notable-bugs.md. */
    struct timespec deadline_abs = t->job_release;
    gl_ts_add_ns(&deadline_abs, t->deadline_ns);
    bool miss = (now.tv_sec  > deadline_abs.tv_sec) ||
                (now.tv_sec == deadline_abs.tv_sec && now.tv_nsec >= deadline_abs.tv_nsec);
    if (miss) {
        t->deadline_misses++;
        gl_telemetry_bump_deadline_miss(t->telemetry_slot);
    }

    /* If the job overran its next scheduled release, resynchronise to a future
     * period instead of chasing the original schedule. Otherwise one long job is
     * followed by a burst of back-to-back jobs trying to catch up, which is both
     * useless and hard to read in the measurements. */
    if ((now.tv_sec  > t->next_release.tv_sec) ||
        (now.tv_sec == t->next_release.tv_sec && now.tv_nsec >= t->next_release.tv_nsec)) {
        t->next_release = now;
    }

    gl_logbuf_push(t->name, t->job_seq, ts_to_ns(&t->job_release),
                  ts_to_ns(&t->job_start), ts_to_ns(&now), miss ? 1 : 0);
    t->job_seq++;

    /* Watchdog test hook, disabled by default: if configured for this task and
     * the delay has elapsed, stall here forever with a frozen heartbeat instead
     * of continuing the periodic cycle. Still responsive to global shutdown. */
    if (G_freeze_after_s >= 0.0 && strcmp(t->name, G_freeze_name) == 0) {
        double elapsed_s = (double)(ts_to_ns(&now) - ts_to_ns(&t->debug_start)) / 1e9;
        if (elapsed_s >= G_freeze_after_s) {
            fprintf(stderr, "[rt_task] DEBUG: task '%s' stalling deliberately "
                            "(watchdog test, t=%.1fs)\n", t->name, elapsed_s);
            gl_telemetry_set_state(t->telemetry_slot, GL_TASK_STATE_STOPPED);
            struct timespec nap = { .tv_sec = 0, .tv_nsec = 100000000L };
            while (!gl_rt_should_stop())
                nanosleep(&nap, NULL);
            return;
        }
    }

    gl_telemetry_set_state(t->telemetry_slot, GL_TASK_STATE_SLEEPING);
    (void)sleep_until_abs(&t->next_release);

    struct timespec wake;
    clock_gettime(CLOCK_MONOTONIC, &wake);
    gl_telemetry_set_state(t->telemetry_slot, GL_TASK_STATE_RUNNING);

    /* Release and start of the NEXT job — the one the caller is about to run.
     * They get logged on the next pass through this function. */
    t->job_release = t->next_release;
    t->job_start   = wake;

    gl_ts_add_ns(&t->next_release, t->period_ns);
}
