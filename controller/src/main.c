/*
 * main.c — entry point.
 *
 * The TraCI socket belongs to the gateway task alone; the planner and the
 * emergency handler work from a copied snapshot under a priority-inheritance
 * mutex, and actuate through the priority command queue. See
 * docs/architecture.md.
 *
 * Task set, in Rate Monotonic order except for the watchdog:
 *   traci_gateway      T =  50 ms  prio 90   ceiling, resource server
 *   watchdog           T = 200 ms  prio 85   heartbeat and failsafe
 *   emergency_handler  T =  50 ms  prio 80
 *   phase_planner      T = 500 ms  prio 50
 *
 * The watchdog sits above the emergency handler despite its longer period: it
 * must be able to force the failsafe before a stuck task does more damage. It
 * stays below the gateway, because preempting the gateway would delay I/O for
 * everyone, including the failsafe it is trying to deliver.
 *
 * Options:
 *   --time-scale <f>   scale every period (0.1 = ten times faster).
 *                      Functional testing only, never for measurements.
 *   --sim-end <s>      stop at simulated time s.
 *   --log-dir <path>   destination of jobs.csv and events.csv; default "logs",
 *                      relative to the working directory.
 *   --freeze-task <name>@<seconds>
 *                      Testing only: deliberately stall task 'name' after
 *                      'seconds', to demonstrate the watchdog live rather than
 *                      argue about it on paper (e.g. "phase_planner@10").
 */

#include "common.h"
#include "cmdq.h"
#include "emergency.h"
#include "eventlog.h"
#include "gateway.h"
#include "logbuf.h"
#include "planner.h"
#include "rt_task.h"
#include "snapshot.h"
#include "telemetry.h"
#include "traci.h"
#include "watchdog.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TRACI_CONNECT_TIMEOUT_S  15.0

static void on_sigint(int sig) { (void)sig; gl_rt_request_stop(); }

static void usage(const char *argv0)
{
    fprintf(stderr,
        "usage: %s [--time-scale f] [--sim-end s] [--log-dir path] [--freeze-task name@s]\n"
        "  --time-scale f   scale the real-time periods (default 1.0; below 1 is\n"
        "                   faster, for functional testing only)\n"
        "  --sim-end s      stop at simulated time s (default: until SUMO ends)\n"
        "  --log-dir path   directory for jobs.csv and events.csv (default: logs)\n"
        "  --freeze-task name@s   watchdog demo only: stall 'name' after s seconds\n",
        argv0);
}

int main(int argc, char **argv)
{
    double      time_scale = 1.0;
    double      sim_end    = 0.0;
    const char *log_dir    = "logs";

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--time-scale") == 0 && i + 1 < argc) {
            time_scale = atof(argv[++i]);
        } else if (strcmp(argv[i], "--sim-end") == 0 && i + 1 < argc) {
            sim_end = atof(argv[++i]);
        } else if (strcmp(argv[i], "--log-dir") == 0 && i + 1 < argc) {
            log_dir = argv[++i];
        } else if (strcmp(argv[i], "--freeze-task") == 0 && i + 1 < argc) {
            char *spec = argv[++i];
            char *at   = strchr(spec, '@');
            if (!at) { usage(argv[0]); return 1; }
            *at = '\0';
            gl_rt_debug_freeze(spec, atof(at + 1));
        } else {
            usage(argv[0]);
            return 1;
        }
    }
    if (time_scale <= 0.0 || time_scale > 10.0) {
        fprintf(stderr, "[greenlight_rt] invalid time-scale: %f\n", time_scale);
        return 1;
    }
    if (time_scale != 1.0)
        fprintf(stderr, "[greenlight_rt] WARN: time-scale=%.3f — functional test "
                        "mode, timing measurements from this run are not valid.\n",
                time_scale);

    signal(SIGINT,  on_sigint);
    signal(SIGTERM, on_sigint);

    fprintf(stderr, "[greenlight_rt] connecting TraCI %s:%d (timeout %.0fs)...\n",
            GL_TRACI_HOST, GL_TRACI_PORT, TRACI_CONNECT_TIMEOUT_S);
    gl_traci_t *traci = traci_connect_retry(GL_TRACI_HOST, GL_TRACI_PORT,
                                            TRACI_CONNECT_TIMEOUT_S);
    if (!traci) {
        fprintf(stderr, "[greenlight_rt] TraCI connect failed.\n");
        return 1;
    }
    fprintf(stderr, "[greenlight_rt] TraCI connected.\n");

    if (gl_snapshot_init() != 0 || gl_cmdq_init() != 0) {
        fprintf(stderr, "[greenlight_rt] module init failed.\n");
        traci_close(traci);
        return 1;
    }
    /* Observation only: a failure here is not fatal, see telemetry.h. */
    (void)gl_telemetry_init();
    if (gl_gateway_init(traci, sim_end) != 0) {
        fprintf(stderr, "[greenlight_rt] gateway init failed.\n");
        traci_close(traci);
        return 1;
    }

    gl_rt_task_t t_gateway = {
        .name = "traci_gateway", .prio = GL_PRIO_GATEWAY,
        .period_ns   = (long)((double)GL_PERIOD_GATEWAY_NS   * time_scale),
        .deadline_ns = (long)((double)GL_DEADLINE_GATEWAY_NS * time_scale),
        .entry = gl_gateway_task,
    };
    gl_rt_task_t t_emergency = {
        .name = "emergency_handler", .prio = GL_PRIO_EMERGENCY,
        .period_ns = (long)((double)GL_PERIOD_EMERGENCY_NS * time_scale),
        .entry = gl_emergency_task,
    };
    gl_rt_task_t t_planner = {
        .name = "phase_planner", .prio = GL_PRIO_PLANNER,
        .period_ns = (long)((double)GL_PERIOD_PLANNER_NS * time_scale),
        .entry = gl_planner_task,
    };
    gl_rt_task_t t_watchdog = {
        .name = "watchdog", .prio = GL_PRIO_WATCHDOG,
        .period_ns = (long)((double)GL_PERIOD_WATCHDOG_NS * time_scale),
        .entry = gl_watchdog_task,
    };
    t_gateway.arg   = &t_gateway;
    t_emergency.arg = &t_emergency;
    t_planner.arg   = &t_planner;
    t_watchdog.arg  = &t_watchdog;

    /* The watchdog supervises the other three tasks, not itself: a stalled
     * watchdog cannot detect its own stall. See watchdog.h. */
    (void)gl_watchdog_register(&t_gateway);
    (void)gl_watchdog_register(&t_emergency);
    (void)gl_watchdog_register(&t_planner);

    if (gl_rt_task_create(&t_gateway)   != 0) goto fail;
    if (gl_rt_task_create(&t_watchdog)  != 0) goto fail;
    if (gl_rt_task_create(&t_emergency) != 0) goto fail;
    if (gl_rt_task_create(&t_planner)   != 0) goto fail;

    gl_rt_task_join(&t_gateway);
    gl_rt_task_join(&t_watchdog);
    gl_rt_task_join(&t_emergency);
    gl_rt_task_join(&t_planner);

    fprintf(stderr, "[greenlight_rt] deadline misses: gateway=%lu watchdog=%lu emergency=%lu "
                    "planner=%lu%s\n",
            t_gateway.deadline_misses,
            t_watchdog.deadline_misses,
            t_emergency.deadline_misses,
            t_planner.deadline_misses,
            gl_watchdog_failsafe_active() ? " -- FAILSAFE FIRED" : "");

    char jobs_path[300], events_path[300];
    snprintf(jobs_path,   sizeof jobs_path,   "%s/jobs.csv",   log_dir);
    snprintf(events_path, sizeof events_path, "%s/events.csv", log_dir);
    (void)gl_logbuf_flush_csv(jobs_path);
    (void)gl_eventlog_flush_csv(events_path);

    gl_telemetry_close();
    traci_close(traci);
    return 0;

fail:
    gl_rt_request_stop();
    gl_telemetry_close();
    traci_close(traci);
    return 1;
}
