/*
 * cmdq.c — fixed-capacity priority command queue.
 *
 * Deliberately small. In steady state the gateway drains the queue every 50 ms,
 * so more than a handful of pending commands means something is wrong — and a
 * failed push is how that gets noticed, instead of a growing queue hiding it.
 *
 * Linear scan over 32 slots on every push and pop. With this capacity that is a
 * few hundred nanoseconds inside the critical section, and a bounded, trivially
 * analysable cost matters more here than an asymptotically better structure
 * whose worst case is harder to argue about.
 */

#include "cmdq.h"
#include "rt_task.h"

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>

#define CMDQ_CAP 32

typedef struct {
    bool     used;
    uint64_t order;    /* for FIFO ordering within a priority */
    gl_cmd_t cmd;
} slot_t;

static pthread_mutex_t G_mu;
static slot_t          G_slots[CMDQ_CAP];
static uint64_t        G_order = 0;

int gl_cmdq_init(void)
{
    for (int i = 0; i < CMDQ_CAP; ++i)
        G_slots[i].used = false;
    return gl_mutex_init_pi(&G_mu);
}

int gl_cmdq_push(const gl_cmd_t *c)
{
    int rc = -1;
    pthread_mutex_lock(&G_mu);
    for (int i = 0; i < CMDQ_CAP; ++i) {
        if (!G_slots[i].used) {
            G_slots[i].used  = true;
            G_slots[i].order = G_order++;
            G_slots[i].cmd   = *c;
            rc = 0;
            break;
        }
    }
    pthread_mutex_unlock(&G_mu);
    return rc;
}

int gl_cmdq_pop(gl_cmd_t *out)
{
    int best = -1;
    pthread_mutex_lock(&G_mu);
    for (int i = 0; i < CMDQ_CAP; ++i) {
        if (!G_slots[i].used) continue;
        if (best < 0 ||
            G_slots[i].cmd.prio >  G_slots[best].cmd.prio ||
           (G_slots[i].cmd.prio == G_slots[best].cmd.prio &&
            G_slots[i].order    <  G_slots[best].order)) {
            best = i;
        }
    }
    if (best >= 0) {
        *out = G_slots[best].cmd;
        G_slots[best].used = false;
    }
    pthread_mutex_unlock(&G_mu);
    return best >= 0 ? 0 : -1;
}
