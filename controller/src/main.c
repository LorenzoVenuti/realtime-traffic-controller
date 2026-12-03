/*
 * main.c — entry point di greenlight_rt.
 *
 * Architettura M1 (ARCHITETTURA.md par. 4): il socket TraCI appartiene al
 * solo task gateway; planner ed emergency lavorano su snapshot (copia,
 * mutex PRIO_INHERIT) e attuano tramite la coda comandi a priorita'.
 *
 * Task set:
 *   traci_gateway      T =  50 ms  D = 100 ms  prio 93
 *   watchdog           T = 200 ms  D = 200 ms  prio 95
 *   emergency_handler  T =  50 ms  D = 100 ms  prio 94
 *   phase_planner      T = 500 ms  D = 500 ms  prio 90
 *
 * Opzioni:
 *   --time-scale <f>   scala i periodi (es. 0.1 = 10x piu' veloce).
 *                      SOLO per test funzionali, mai per misure RT.
 *   --sim-end <s>      ferma il controller al tempo simulato s.
 *   --log-dir <path>   directory di destinazione di jobs.csv/events.csv
 *                      (PLANNING.md M2); default "logs" (relativa alla
 *                      cwd, tipicamente la cartella dello scenario).
 *   --freeze-task <nome>@<secondi>
 *                      SOLO test/demo (M3): fa bloccare deliberatamente
 *                      il task 'nome' dopo 'secondi', per dimostrare il
 *                      watchdog dal vivo (es. "phase_planner@10").
 */

#include "common.h"
#include "cmdq.h"
#include "emergency.h"
#include "eventlog.h"
#include "gateway.h"
#include "logbuf.h"
#include "measurement.h"
#include "planner.h"
#include "rt_task.h"
#include "snapshot.h"
#include "telemetry.h"
#include "traci.h"
#include "watchdog.h"

#include <signal.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TRACI_CONNECT_TIMEOUT_S  15.0

static void on_sigint(int sig) { (void)sig; gl_rt_request_stop(); }

static void usage(const char *argv0)
{
    fprintf(stderr,
        "uso: %s [--time-scale f] [--sim-end s] [--log-dir path] [--freeze-task nome@s]\n"
        "  --traci-port n   TraCI TCP port (default 8813)\n"
        "  --require-fifo   fail startup unless every thread uses SCHED_FIFO\n"
        "  --rt-cpu n       Linux worker CPU; strict mode verifies actual affinity\n"
        "  --diagnose-io    record optional SIMSTEP socket timing breakdown\n"
        "  --time-scale f   scala dei periodi RT (default 1.0; <1 = piu' veloce,\n"
        "                   solo per test funzionali)\n"
        "  --sim-end s      termina al tempo simulato s (default: fino a fine SUMO)\n"
        "  --log-dir path   directory per jobs.csv/events.csv (default: logs)\n"
        "  --freeze-task nome@s   SOLO test/demo watchdog: blocca 'nome' dopo s secondi\n",
        argv0);
}

int main(int argc, char **argv)
{
    int traci_port = GL_TRACI_PORT;
    double      time_scale = 1.0;
    double      sim_end    = 0.0;
    const char *log_dir    = "logs";

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--require-fifo") == 0) {
            gl_rt_require_fifo(true);
        } else if (strcmp(argv[i], "--diagnose-io") == 0) {
            gl_gateway_diagnose_io(true);
        } else if (strcmp(argv[i], "--rt-cpu") == 0 && i+1<argc) {
            char *end = NULL;
            const char *value_text=argv[++i];
            long value=strtol(value_text,&end,10);
            if (end==value_text || *end || value<0 || value>65535 || gl_rt_set_cpu((int)value)!=0) {
                fprintf(stderr,"[greenlight_rt] requested worker CPU is unavailable\n");
                return 1;
            }
        } else if (strcmp(argv[i], "--traci-port") == 0 && i + 1 < argc) {
            char *end = NULL;
            long value = strtol(argv[++i], &end, 10);
            if (*end || value < 1 || value > 65535) { usage(argv[0]); return 1; }
            traci_port = (int)value;
        } else if (strcmp(argv[i], "--time-scale") == 0 && i + 1 < argc) {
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
    if (!isfinite(time_scale) || time_scale <= 0.0 || time_scale > 10.0 ||
        (double)GL_PERIOD_GATEWAY_NS * time_scale < 1.0) {
        fprintf(stderr, "[greenlight_rt] time-scale non valida: %f\n", time_scale);
        return 1;
    }
    if (time_scale != 1.0)
        fprintf(stderr, "[greenlight_rt] WARN: time-scale=%.3f, modalita' di test "
                        "funzionale: le misure RT non sono valide.\n", time_scale);

    if (!isfinite(sim_end) || sim_end < 0) return 1;

    signal(SIGINT,  on_sigint);
    signal(SIGTERM, on_sigint);

    fprintf(stderr, "[greenlight_rt] connecting TraCI %s:%d (timeout %.0fs)...\n",
            GL_TRACI_HOST, traci_port, TRACI_CONNECT_TIMEOUT_S);
    gl_traci_t *traci = traci_connect_retry(GL_TRACI_HOST, traci_port,
                                            TRACI_CONNECT_TIMEOUT_S);
    if (!traci) {
        fprintf(stderr, "[greenlight_rt] TraCI connect failed.\n");
        return 1;
    }
    fprintf(stderr, "[greenlight_rt] TraCI connected.\n");

    if (gl_snapshot_init() != 0 || gl_cmdq_init() != 0) {
        fprintf(stderr, "[greenlight_rt] init moduli fallita.\n");
        traci_close(traci);
        return 1;
    }
    /* Osservabilita' pura: se fallisce non e' fatale (vedi telemetry.h). */
    (void)gl_telemetry_init();
    if (gl_gateway_init(traci, sim_end) != 0) {
        fprintf(stderr, "[greenlight_rt] init gateway fallita.\n");
        gl_telemetry_close();
        traci_close(traci);
        return 1;
    }

    gl_rt_set_fault_handler(gl_watchdog_trigger_failsafe);

    gl_rt_task_t t_gateway = {
        .name = "traci_gateway", .prio = GL_PRIO_GATEWAY,
        .period_ns   = (long)((double)GL_PERIOD_GATEWAY_NS   * time_scale),
        .deadline_ns = (long)((double)GL_DEADLINE_GATEWAY_NS * time_scale),
        .entry = gl_gateway_task,
    };
    gl_rt_task_t t_emergency = {
        .name = "emergency_handler", .prio = GL_PRIO_EMERGENCY,
        .enforce_deadline = time_scale == 1.0,
        .period_ns   = (long)((double)GL_PERIOD_EMERGENCY_NS * time_scale),
        .deadline_ns = (long)((double)GL_DEADLINE_EMERGENCY_NS * time_scale),
        .entry = gl_emergency_task,
    };
    gl_rt_task_t t_planner = {
        .name = "phase_planner", .prio = GL_PRIO_PLANNER,
        .period_ns = (long)((double)GL_PERIOD_PLANNER_NS * time_scale),
        .entry = gl_planner_task,
    };
    gl_rt_task_t t_watchdog = {
        .name = "watchdog", .prio = GL_PRIO_WATCHDOG,
        .enforce_deadline = time_scale == 1.0,
        .period_ns = (long)((double)GL_PERIOD_WATCHDOG_NS * time_scale),
        .entry = gl_watchdog_task,
    };
    t_gateway.arg   = &t_gateway;
    t_emergency.arg = &t_emergency;
    t_planner.arg   = &t_planner;
    t_watchdog.arg  = &t_watchdog;

    /* Il watchdog sorveglia gli altri tre task (non se stesso: un
     * watchdog bloccato non puo' rilevare se stesso, vedi watchdog.h). */
    (void)gl_watchdog_register(&t_gateway);
    (void)gl_watchdog_register(&t_emergency);
    (void)gl_watchdog_register(&t_planner);

    gl_rt_task_t *tasks[] = { &t_watchdog, &t_emergency, &t_planner, &t_gateway };
    size_t created = 0;
    for (; created < sizeof tasks / sizeof tasks[0]; ++created) {
        if (gl_rt_task_create(tasks[created]) != 0)
            goto fail;
    }

    for (size_t i = 0; i < created; ++i)
        gl_rt_task_join(tasks[i]);

    fprintf(stderr, "[greenlight_rt] deadline misses: gateway=%lu watchdog=%lu emergency=%lu "
                    "planner=%lu%s\n",
            t_gateway.deadline_misses,
            t_watchdog.deadline_misses,
            t_emergency.deadline_misses,
            t_planner.deadline_misses,
            gl_watchdog_failsafe_active() ? " -- FAILSAFE ATTIVATO" : "");

    char jobs_path[300], events_path[300];
    snprintf(jobs_path,   sizeof jobs_path,   "%s/jobs.csv",   log_dir);
    snprintf(events_path, sizeof events_path, "%s/events.csv", log_dir);
    int logs_failed = gl_logbuf_flush_csv(jobs_path) != 0;
    logs_failed |= gl_eventlog_flush_csv(events_path) != 0;
    logs_failed |= gl_measure_flush_csv(log_dir) != 0;
    if (logs_failed)
        fprintf(stderr, "[greenlight_rt] ERROR: incomplete or unwritable evidence.\n");

    gl_telemetry_close();
    traci_close(traci);
    return logs_failed ? 3 : (gl_rt_failed() || gl_watchdog_failsafe_active() ? 2 : 0);

fail:
    gl_rt_request_stop();
    for (size_t i = 0; i < created; ++i)
        gl_rt_task_join(tasks[i]);
    gl_telemetry_close();
    traci_close(traci);
    return 1;
}
