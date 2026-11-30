/*
 * watchdog.c — implementazione (vedi watchdog.h).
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
    struct timespec registered_at;   /* per il periodo di grazia di avvio */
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

void gl_watchdog_trigger_failsafe(const char *reason)
{
    if (atomic_exchange(&G_failsafe, true)) return;   /* gia' attivo: latch */

    /* sim_time non disponibile qui (il watchdog non dipende dallo
     * snapshot, per restare il piu' possibile disaccoppiato): -1
     * significa "solo tempo wall-clock, nessun tempo simulato noto". */
    gl_eventlog_push(-1.0, "FAILSAFE %s", reason);

    gl_cmdq_activate_failsafe();
}

static void check_watchdog_at(const struct timespec *now)
{
    if (atomic_load(&G_failsafe)) return;
    for (int i = 0; i < G_n_watched; ++i) {
        watched_t *w = &G_watched[i];
        long age = (now->tv_sec - w->registered_at.tv_sec) * 1000000000L
                 + now->tv_nsec - w->registered_at.tv_nsec;
        if (age < GL_WATCHDOG_GRACE_NS) { w->last_change = *now; continue; }
        unsigned long heartbeat = atomic_load(&w->task->heartbeat);
        if (heartbeat != w->last_hb) {
            w->last_hb = heartbeat;
            w->last_change = *now;
            continue;
        }
        long elapsed = (now->tv_sec - w->last_change.tv_sec) * 1000000000L
                     + now->tv_nsec - w->last_change.tv_nsec;
        long threshold = GL_WATCHDOG_STALL_PERIODS * w->task->period_ns;
        if (threshold < GL_WATCHDOG_MIN_THRESHOLD_NS) threshold = GL_WATCHDOG_MIN_THRESHOLD_NS;
        if (elapsed > threshold) {
            char reason[80];
            snprintf(reason, sizeof reason, "task '%s' stalled for %.1fs", w->task->name,
                     (double)elapsed / 1e9);
            gl_watchdog_trigger_failsafe(reason);
            break;
        }
    }
}

void *gl_watchdog_task(void *arg)
{
    gl_rt_task_t *self = arg;
    gl_rt_task_start(self);
    while (!gl_rt_should_stop()) {
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        check_watchdog_at(&now);
        gl_rt_task_sleep_until_next_period(self);
    }
    gl_rt_task_finish(self);
    return NULL;
}
