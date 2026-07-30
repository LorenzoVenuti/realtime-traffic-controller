/*
 * emergency.c — the emergency handler: memory only, no I/O.
 */

#include "emergency.h"
#include "cmdq.h"
#include "common.h"
#include "eventlog.h"
#include "rt_task.h"
#include "snapshot.h"
#include "tl_config.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

static atomic_int G_preempted_tl = -1;

int gl_emergency_preempted_tl(void)
{
    return atomic_load(&G_preempted_tl);
}

static void push_program(int tl_idx, const char *program)
{
    gl_cmd_t c = {
        .type   = GL_CMD_SET_PROGRAM,
        .prio   = GL_CMDPRIO_EMERGENCY,
        .tl_idx = tl_idx,
    };
    snprintf(c.program, sizeof c.program, "%s", program);
    if (gl_cmdq_push(&c) != 0)
        fprintf(stderr, "[emergency] WARN: command queue full (%s->%s)\n",
                GL_TL_IDS[tl_idx], program);
}

void *gl_emergency_task(void *arg)
{
    gl_rt_task_t *self = arg;
    gl_rt_task_start(self);

    bool active = false;
    char last_id[TRACI_MAX_ID_LEN] = "";
    gl_snapshot_t snap;

    /* State for the preemption safety ceiling (GL_EMERG_MAX_PREEMPT_S): when the
     * current intersection started being preempted, and which edge we gave up on
     * to break a deadlock — no intersection is preempted again until the vehicle
     * leaves that edge. */
    double preempt_since  = 0.0;
    char   abandoned_road[TRACI_MAX_ID_LEN] = "";

    while (!gl_rt_should_stop()) {
        gl_snapshot_read(&snap);
        if (!snap.valid) {
            gl_rt_task_sleep_until_next_period(self);
            continue;
        }

        bool        found = snap.n_emerg > 0;
        const char *road  = found ? snap.emerg[0].road : "";
        const char *id    = found ? snap.emerg[0].id   : "";

        /* an internal edge ":..." means the vehicle is inside the intersection:
         * leave the preemption state exactly as it is */
        if (found && road[0] == ':') {
            gl_rt_task_sleep_until_next_period(self);
            continue;
        }

        if (found && !active) {
            fprintf(stderr, "[emergency] DETECT t=%.1fs vehicle=%s road=%s\n",
                    snap.sim_time, id, road);
            gl_eventlog_push(snap.sim_time, "DETECT vehicle=%s road=%s", id, road);
        } else if (!found && active) {
            fprintf(stderr, "[emergency] CLEAR  t=%.1fs (last vehicle=%s)\n",
                    snap.sim_time, last_id);
            gl_eventlog_push(snap.sim_time, "CLEAR last_vehicle=%s", last_id);
        }

        /* The target intersection is the one at the end of the current edge, but
         * it is preempted only once the vehicle enters the approach zone:
         * remaining distance <= max(threshold * speed, minimum distance).
         *
         * The remaining distance uses the REAL lane length read from the
         * simulator, not the node-to-node distance. netconvert shortens lanes for
         * the intersection geometry, so using the nominal 80 m kept the estimate
         * above the threshold until the vehicle had already left the edge — and
         * the first intersection was never preempted at all. */
        int    cur       = atomic_load(&G_preempted_tl);
        int    target_tl = found ? gl_edge_to_tl_idx(road) : -1;
        double remaining = -1.0;
        int    new_tl    = -1;

        /* Once the vehicle leaves the edge we gave up on, the give-up expires
         * and preemption is allowed again. */
        if (abandoned_road[0] && strcmp(road, abandoned_road) != 0)
            abandoned_road[0] = '\0';

        if (target_tl >= 0 && strcmp(road, abandoned_road) != 0) {
            double len   = snap.emerg[0].lane_len;
            double speed = snap.emerg[0].speed;
            double pos   = snap.emerg[0].lane_pos;
            if (len > 0.0) {
                remaining = len - pos;
                if (remaining < 0.0) remaining = 0.0;
                double zone = GL_EMERG_ETA_THRESHOLD_S * speed;
                if (zone < GL_EMERG_MIN_DIST_M) zone = GL_EMERG_MIN_DIST_M;
                if (remaining <= zone) new_tl = target_tl;
            } else {
                /* Lane length unknown, the query failed. Fall back to preempting
                 * as soon as the vehicle is on the edge: too early is wasteful,
                 * too late is a missed emergency. */
                new_tl = target_tl;
            }
        }

        /* Safety ceiling. Holding the same intersection this long means the
         * vehicle is stuck, and the preemption is now starving every other
         * approach — including the ones whose traffic has to move before the
         * emergency vehicle can. Release it, and give up on this edge until the
         * vehicle leaves it. */
        if (new_tl >= 0 && new_tl == cur &&
            (snap.sim_time - preempt_since) > GL_EMERG_MAX_PREEMPT_S) {
            fprintf(stderr, "[emergency] GIVE-UP %s after %.0fs (vehicle stuck, "
                            "releasing to avoid gridlock) t=%.1fs\n",
                    GL_TL_IDS[cur], snap.sim_time - preempt_since, snap.sim_time);
            gl_eventlog_push(snap.sim_time, "giveup %s after %.0fs",
                             GL_TL_IDS[cur], snap.sim_time - preempt_since);
            snprintf(abandoned_road, sizeof abandoned_road, "%s", road);
            new_tl = -1;
        }

        if (new_tl != cur) {
            if (cur >= 0) {
                push_program(cur, GL_PROG_STATIC);
                fprintf(stderr, "[emergency] restore %s -> %s (t=%.1fs)\n",
                        GL_TL_IDS[cur], GL_PROG_STATIC, snap.sim_time);
                gl_eventlog_push(snap.sim_time, "restore %s->%s", GL_TL_IDS[cur], GL_PROG_STATIC);
            }
            if (new_tl >= 0) {
                push_program(new_tl, GL_PROG_EMERGENCY);
                fprintf(stderr, "[emergency] preempt %s -> %s (t=%.1fs, dist=%.1fm)\n",
                        GL_TL_IDS[new_tl], GL_PROG_EMERGENCY, snap.sim_time, remaining);
                gl_eventlog_push(snap.sim_time, "preempt %s->%s dist=%.1fm",
                                 GL_TL_IDS[new_tl], GL_PROG_EMERGENCY, remaining);
                preempt_since = snap.sim_time;   /* start the ceiling timer */
            }
            atomic_store(&G_preempted_tl, new_tl);
        }

        active = found;
        if (found)
            snprintf(last_id, sizeof last_id, "%s", id);

        gl_rt_task_sleep_until_next_period(self);
    }
    return NULL;
}
