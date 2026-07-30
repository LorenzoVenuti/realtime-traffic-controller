/*
 * watchdog.c — implementation, see watchdog.h.
 */

#include "watchdog.h"
#include "cmdq.h"
#include "common.h"
#include "eventlog.h"
#include "tl_config.h"

#include <stdatomic.h>
#include <stdio.h>
#include <time.h>

#define MAX_WATCHED 4

typedef struct {
    gl_rt_task_t   *task;
    unsigned long   last_hb;
    struct timespec last_change;
    struct timespec registered_at;   /* for the startup grace period */
} watched_t;

static watched_t   G_watched[MAX_WATCHED];
static int          G_n_watched = 0;
static atomic_bool  G_failsafe  = false;

int gl_watchdog_register(gl_rt_task_t *t)
{
    if (G_n_watched >= MAX_WATCHED) return -1;
    watched_t *w = &G_watched[G_n_watched++];
    w->task    = t;
    w->last_hb = 0;
    clock_gettime(CLOCK_MONOTONIC, &w->last_change);
    w->registered_at = w->last_change;
    return 0;
}

bool gl_watchdog_failsafe_active(void)
{
    return atomic_load(&G_failsafe);
}

static void trigger_failsafe(const char *reason)
{
    if (atomic_exchange(&G_failsafe, true)) return;   /* already latched */

    fprintf(stderr, "[watchdog] *** FAILSAFE *** %s\n", reason);
    /* No simulated time here: the watchdog deliberately does not read the
     * snapshot, so that a failure in the sensing path cannot also disable the
     * thing meant to catch it. -1 means "wall-clock only". */
    gl_eventlog_push(-1.0, "FAILSAFE %s", reason);

    for (int i = 0; i < GL_NUM_INTERSECTIONS; ++i) {
        gl_cmd_t c = { .type = GL_CMD_FAILSAFE, .prio = GL_CMDPRIO_FAILSAFE, .tl_idx = i };
        if (gl_cmdq_push(&c) != 0)
            fprintf(stderr, "[watchdog] WARN: command queue full, FAILSAFE %s not queued\n",
                    GL_TL_IDS[i]);
    }
}

void *gl_watchdog_task(void *arg)
{
    gl_rt_task_t *self = arg;
    gl_rt_task_start(self);

    while (!gl_rt_should_stop()) {
        if (!atomic_load(&G_failsafe)) {
            struct timespec now;
            clock_gettime(CLOCK_MONOTONIC, &now);

            for (int i = 0; i < G_n_watched; ++i) {
                watched_t *w = &G_watched[i];

                /* Startup grace period. A task's first real job can cost far
                 * more than its steady-state work — the gateway's first step
                 * attaches thirty subscriptions — and that varies by host. No
                 * stall evaluation at all until it has elapsed. */
                long since_reg_ns = (now.tv_sec  - w->registered_at.tv_sec)  * 1000000000L
                                  + (now.tv_nsec - w->registered_at.tv_nsec);
                if (since_reg_ns < GL_WATCHDOG_GRACE_NS) {
                    w->last_change = now;
                    continue;
                }

                unsigned long hb = atomic_load(&w->task->heartbeat);
                /* hb == 0 means the task has not completed its first job yet;
                 * the baseline was taken in register(), before the thread even
                 * started. Keep the baseline fresh until the first heartbeat
                 * arrives, so startup delay is not counted as a stall. No
                 * coverage is lost: nothing can block before the first
                 * heartbeat. */
                if (hb == 0) {
                    w->last_change = now;
                    continue;
                }
                if (hb != w->last_hb) {
                    w->last_hb     = hb;
                    w->last_change = now;
                    continue;
                }
                long elapsed_ns = (now.tv_sec  - w->last_change.tv_sec)  * 1000000000L
                                + (now.tv_nsec - w->last_change.tv_nsec);
                long threshold_ns = GL_WATCHDOG_STALL_PERIODS * w->task->period_ns;
                if (threshold_ns < GL_WATCHDOG_MIN_THRESHOLD_NS)
                    threshold_ns = GL_WATCHDOG_MIN_THRESHOLD_NS;
                if (elapsed_ns > threshold_ns) {
                    char reason[80];
                    snprintf(reason, sizeof reason, "task '%s' stalled for %.1fs (threshold %.1fs)",
                             w->task->name, (double)elapsed_ns / 1e9, (double)threshold_ns / 1e9);
                    trigger_failsafe(reason);
                    break;
                }
            }
        }
        gl_rt_task_sleep_until_next_period(self);
    }
    return NULL;
}
