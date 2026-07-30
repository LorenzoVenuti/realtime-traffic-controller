/*
 * rt_task.h — periodic real-time tasks.
 *
 * Wraps pthreads, SCHED_FIFO and absolute sleep on CLOCK_MONOTONIC to get
 * stable periodicity and bounded jitter.
 *
 * Portability: Linux uses clock_nanosleep(TIMER_ABSTIME); macOS — development
 * only, never measurements — falls back to an equivalent shim built on relative
 * nanosleep (see rt_task.c).
 *
 * Life of a periodic task:
 *
 *   void *my_task(void *arg) {
 *       gl_rt_task_t *self = arg;
 *       gl_rt_task_start(self);                  // takes t0 from the monotonic clock
 *       while (!gl_rt_should_stop()) {
 *           // ----- periodic body -----
 *           ...
 *           // -------------------------
 *           gl_rt_task_sleep_until_next_period(self);
 *       }
 *       return NULL;
 *   }
 */

#ifndef GREENLIGHT_RT_TASK_H
#define GREENLIGHT_RT_TASK_H

#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <time.h>

typedef struct {
    const char     *name;
    int             prio;          /* SCHED_FIFO priority; <=0 => SCHED_OTHER */
    long            period_ns;     /* activation period, already scaled by --time-scale */
    /* Relative deadline (ns), used ONLY for counting deadline misses and for
     * telemetry — never for releases, which stay driven by period_ns. Left <=0
     * at initialisation, gl_rt_task_create() sets it equal to period_ns, the
     * common D = T case.
     *
     * It exists for tasks whose real work has a different cadence from their
     * activation period: the TraCI gateway activates every 50 ms to drain the
     * command queue, but performs the actual simulation step — the work with a
     * timing constraint — only every second activation, with a natural deadline
     * of 100 ms, the simulator's step length. See GL_SIM_STEP_LENGTH_S in
     * common.h and docs/notable-bugs.md. */
    long            deadline_ns;
    void          *(*entry)(void *);
    void           *arg;

    pthread_t       tid;
    struct timespec next_release;
    unsigned long   deadline_misses;

    /* Incremented on every completed job; the watchdog checks that it advances.
     * Atomic because another thread reads it without a lock. */
    _Atomic unsigned long heartbeat;

    /* Slot in the telemetry shared memory (docs/architecture.md), assigned by
     * gl_rt_task_create(); -1 when telemetry is disabled. The generic states
     * (running, sleeping) are handled automatically by gl_rt_task_start and
     * gl_rt_task_sleep_until_next_period; the gateway writes its own substates
     * directly. */
    int             telemetry_slot;

    /* Per-job logging: release and start of the CURRENT job, captured at the end
     * of the previous sleep. The complete record — with end taken as the entry
     * into the next sleep — is appended to the log buffer by
     * gl_rt_task_sleep_until_next_period. */
    struct timespec job_release;
    struct timespec job_start;
    unsigned long   job_seq;

    /* Task start wall-clock, for the gl_rt_debug_freeze test hook. */
    struct timespec debug_start;
} gl_rt_task_t;

/* Create the thread with SCHED_FIFO if possible, SCHED_OTHER otherwise. */
int  gl_rt_task_create(gl_rt_task_t *t);

/* Wait for the thread to terminate. */
int  gl_rt_task_join(gl_rt_task_t *t);

/* Call from the thread body, at the top of the entry function. */
void gl_rt_task_start(gl_rt_task_t *t);

/* Sleep until the next absolute release time (job_release + period_ns) and
 * advance it. The job that just finished is checked for a deadline miss against
 * job_release + deadline_ns, which is not necessarily period_ns (see above); a
 * late job is counted but does NOT resynchronise the release schedule, which
 * stays driven by period_ns alone. */
void gl_rt_task_sleep_until_next_period(gl_rt_task_t *t);

/* Global shutdown signalling. */
void gl_rt_request_stop(void);
bool gl_rt_should_stop(void);

/* Initialise a mutex with the priority inheritance protocol. Falls back to a
 * standard mutex with a warning if the protocol is unavailable. Returns 0 on
 * success. */
int gl_mutex_init_pi(pthread_mutex_t *m);

/* Test hook for the watchdog: makes the task named 'task_name' deliberately
 * stall — it stops advancing its heartbeat while staying responsive to
 * gl_rt_request_stop, so shutdown remains clean — 'after_s' wall-clock seconds
 * after its own start. No effect unless called; call it from main() before
 * creating the tasks. Exposed on the command line as --freeze-task.
 *
 * The failsafe path is worth demonstrating on demand rather than arguing about
 * on paper. */
void gl_rt_debug_freeze(const char *task_name, double after_s);

#endif /* GREENLIGHT_RT_TASK_H */
