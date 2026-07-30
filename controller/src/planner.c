/*
 * planner.c — the phase planner: memory only, no I/O.
 */

#include "planner.h"
#include "cmdq.h"
#include "common.h"
#include "emergency.h"
#include "rt_task.h"
#include "snapshot.h"
#include "tl_config.h"

#include <stdio.h>

void *gl_planner_task(void *arg)
{
    gl_rt_task_t *self = arg;
    gl_rt_task_start(self);

    /* local tracking: last phase seen, and the simulated time it changed */
    int    last_phase[GL_NUM_INTERSECTIONS];
    double change_at [GL_NUM_INTERSECTIONS];
    for (int i = 0; i < GL_NUM_INTERSECTIONS; ++i) {
        last_phase[i] = -1;
        change_at [i] = 0.0;
    }
    int prev_preempted = -1;

    gl_snapshot_t snap;

    while (!gl_rt_should_stop()) {
        gl_snapshot_read(&snap);
        if (!snap.valid) {
            gl_rt_task_sleep_until_next_period(self);
            continue;
        }

        int preempted = gl_emergency_preempted_tl();
        /* When an intersection leaves preemption its program was restored from
         * outside this task. Reset the tracking, or the program change gets
         * mistaken for a natural phase transition and the green timer starts
         * from the wrong instant. */
        if (prev_preempted >= 0 && preempted != prev_preempted)
            last_phase[prev_preempted] = -1;
        prev_preempted = preempted;

        for (int i = 0; i < GL_NUM_INTERSECTIONS; ++i) {
            if (i == preempted || snap.tl_stale[i]) continue;

            int phase = snap.tl_phase[i];
            if (phase < 0) continue;

            if (phase != last_phase[i]) {
                last_phase[i] = phase;
                change_at [i] = snap.sim_time;
            }

            /* only act during the green phases (0 and 2) */
            if (phase != 0 && phase != 2) continue;

            const gl_tl_config_t *cfg = gl_tl_cfg(i);
            const gl_direction_t *cur_dirs = (phase == 0) ? cfg->dirs_phase0 : cfg->dirs_phase2;
            int                   n_cur    = (phase == 0) ? cfg->n_dirs_phase0 : cfg->n_dirs_phase2;
            const gl_direction_t *oth_dirs = (phase == 0) ? cfg->dirs_phase2 : cfg->dirs_phase0;
            int                   n_oth    = (phase == 0) ? cfg->n_dirs_phase2 : cfg->n_dirs_phase0;

            int q_cur = 0;
            for (int k = 0; k < n_cur; ++k) q_cur += snap.queue_len[i][cur_dirs[k]];
            int q_oth = 0;
            for (int k = 0; k < n_oth; ++k) q_oth += snap.queue_len[i][oth_dirs[k]];

            double time_in_green = snap.sim_time - change_at[i];
            const char *why = NULL;

            if (time_in_green >= GL_MAX_GREEN_S)
                why = "max-green";
            else if (time_in_green >= GL_MIN_GREEN_S &&
                     q_oth > q_cur + GL_QUEUE_BIAS)
                why = "queue-bias";

            if (why) {
                gl_cmd_t c = {
                    .type   = GL_CMD_SET_PHASE,
                    .prio   = GL_CMDPRIO_PLANNER,
                    .tl_idx = i,
                    .phase  = phase + 1,   /* 0 -> yellow 1, 2 -> yellow 3 */
                };
                if (gl_cmdq_push(&c) == 0) {
                    printf("[planner] %s phase %d->%d (%s, t=%.1fs, q_cur=%d q_oth=%d)\n",
                           GL_TL_IDS[i], phase, phase + 1, why,
                           snap.sim_time, q_cur, q_oth);
                } else {
                    fprintf(stderr, "[planner] WARN: command queue full (%s)\n",
                            GL_TL_IDS[i]);
                }
            }
        }

        /* one status line per cycle */
        printf("[planner t=%6.1fs] queues =", snap.sim_time);
        for (int i = 0; i < GL_NUM_INTERSECTIONS; ++i) {
            int tot = 0;
            for (int d = 0; d < GL_DIR_COUNT; ++d) tot += snap.queue_len[i][d];
            printf(" %s=%d", GL_TL_IDS[i], tot);
        }
        if (snap.n_emerg > 0) {
            printf(" | emergency=YES id=%s road=%s preempt=%s",
                   snap.emerg[0].id, snap.emerg[0].road,
                   preempted >= 0 ? GL_TL_IDS[preempted] : "-");
        }
        printf("\n");

        gl_rt_task_sleep_until_next_period(self);
    }
    return NULL;
}
