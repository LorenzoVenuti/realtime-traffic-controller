/*
 * planner.c — implementazione del task planner (solo memoria, zero I/O).
 */

#include "planner.h"
#include "cmdq.h"
#include "common.h"
#include "emergency.h"
#include "eventlog.h"
#include "rt_task.h"
#include "snapshot.h"
#include "tl_config.h"
#include "watchdog.h"

void *gl_planner_task(void *arg)
{
    gl_rt_task_t *self = arg;
    gl_rt_task_start(self);

    /* tracking locale: ultima fase vista e istante (simulato) del cambio */
    int    last_phase[GL_NUM_INTERSECTIONS];
    double change_at [GL_NUM_INTERSECTIONS];
    for (int i = 0; i < GL_NUM_INTERSECTIONS; ++i) {
        last_phase[i] = -1;
        change_at [i] = 0.0;
    }

    gl_snapshot_t snap;

    while (!gl_rt_should_stop()) {
        gl_snapshot_read(&snap);
        self->job_snapshot_age_ns = gl_snapshot_age_ns(&snap);
        self->job_sample_age_ns = gl_snapshot_sample_age_ns(&snap);
        if (snap.valid && self->job_sample_age_ns > GL_SNAPSHOT_MAX_AGE_NS)
            gl_watchdog_trigger_failsafe("planner snapshot expired");
        if (!snap.valid || gl_watchdog_failsafe_active()) {
            gl_rt_task_sleep_until_next_period(self);
            continue;
        }

        for (int i = 0; i < GL_NUM_INTERSECTIONS; ++i) {
            if (gl_emergency_controls_tl(i)) {
                last_phase[i]=-1; /* Restart phase timing after confirmed restoration. */
                continue;
            }
            if (snap.tl_stale[i]) continue;

            int phase = snap.tl_phase[i];
            if (phase < 0) continue;

            if (phase != last_phase[i]) {
                last_phase[i] = phase;
                change_at [i] = snap.sim_time;
            }

            /* si interviene solo nelle fasi green (0 o 2) */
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
                    .expected_phase = phase,
                    .phase  = phase + 1,   /* 0 -> giallo 1, 2 -> giallo 3 */
                };
                if (gl_cmdq_push(&c) == 0) {
                    gl_eventlog_push(snap.sim_time,
                                     "PHASE_REQUEST tl=%s from=%d to=%d reason=%s q_cur=%d q_oth=%d",
                                     GL_TL_IDS[i], phase, phase + 1, why, q_cur, q_oth);
                } else {
                    gl_eventlog_push(snap.sim_time, "QUEUE_REJECTED planner tl=%s",
                                     GL_TL_IDS[i]);
                }
            }
        }

        gl_rt_task_sleep_until_next_period(self);
    }
    gl_rt_task_finish(self);
    return NULL;
}
