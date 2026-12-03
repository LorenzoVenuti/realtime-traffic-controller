/*
 * rt_task.c — helper per task RT periodici (pthread + SCHED_FIFO).
 *
 * Senza privilegi per SCHED_FIFO il codice ricade su SCHED_OTHER con un
 * warning (utile in sviluppo; per le misure RT: Linux + sudo oppure
 * `setcap cap_sys_nice+ep ./build/greenlight_rt`).
 *
 * Nota portabilita': macOS non ha clock_nanosleep/TIMER_ABSTIME, quindi
 * lo sleep assoluto e' emulato con nanosleep relativo ricalcolato da
 * CLOCK_MONOTONIC. La precisione e' sufficiente per lo sviluppo
 * funzionale, NON per le misure di jitter della relazione (solo Linux).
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
static atomic_bool g_failed = false;
static bool G_require_fifo;
#ifdef __linux__
static int G_affinity_cpu = GL_RT_AFFINITY_CPU;
#endif
static void (*G_fault_handler)(const char *);
static atomic_bool G_contract_failed;
void gl_rt_set_fault_handler(void (*handler)(const char *)) { G_fault_handler=handler; }
void gl_rt_require_fifo(bool required) { G_require_fifo = required; }

int gl_rt_set_cpu(int cpu)
{
#ifdef __linux__
    cpu_set_t available;
    if (cpu < 0 || cpu >= CPU_SETSIZE ||
        sched_getaffinity(0,sizeof available,&available) != 0 || !CPU_ISSET(cpu,&available))
        return -1;
    G_affinity_cpu = cpu;
    return 0;
#else
    (void)cpu;
    return -1;
#endif
}

/* Hook di test/demo per il watchdog (M3): vedi gl_rt_debug_freeze in
 * rt_task.h. Disattivo di default (G_freeze_after_s < 0). */
static char   G_freeze_name[32] = "";
static double G_freeze_after_s  = -1.0;

void gl_rt_debug_freeze(const char *task_name, double after_s)
{
    snprintf(G_freeze_name, sizeof G_freeze_name, "%s", task_name);
    G_freeze_after_s = after_s;
}

void gl_rt_request_stop(void)  { atomic_store(&g_stop, true);  }
void gl_rt_request_failure(void) { atomic_store(&g_failed, true); gl_rt_request_stop(); }
bool gl_rt_failed(void) { return atomic_load(&g_failed); }
bool gl_rt_should_stop (void)  { return  atomic_load(&g_stop); }

/* ---- sleep assoluto su CLOCK_MONOTONIC, portabile ---- */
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
            return 0;                      /* release gia' passato */
        if (nanosleep(&rel, NULL) == 0)
            return 0;
        if (errno != EINTR)
            return -1;
        /* EINTR: ricalcola il residuo e riprova */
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
        fprintf(stderr, "[rt_task] WARN: PTHREAD_PRIO_INHERIT non disponibile "
                        "(%s), uso mutex standard.\n", strerror(rc));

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

/* Keep workers on the configured Linux CPU (default GL_RT_AFFINITY_CPU).
 * Strict mode verifies the actual mask after creation. Guest affinity does
 * not reserve a physical host CPU. Darwin has no equivalent pthread API. */
static void init_attr(pthread_attr_t *attr)
{
    pthread_attr_init(attr);
#ifdef __linux__
    cpu_set_t cpuset;
    CPU_ZERO(&cpuset);
    CPU_SET(G_affinity_cpu, &cpuset);
    if (pthread_attr_setaffinity_np(attr, sizeof cpuset, &cpuset) != 0)
        fprintf(stderr, "[rt_task] WARN: setaffinity fallita, misure potenzialmente "
                        "meno ripetibili.\n");
#endif
}

int gl_rt_task_create(gl_rt_task_t *t)
{
    if (!t || !t->name || !t->entry || t->period_ns <= 0) {
        fprintf(stderr, "[rt_task] ERROR: task non valido (periodo deve essere positivo).\n");
        return -1;
    }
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

    if (G_require_fifo && !fifo_ok) { pthread_attr_destroy(&attr); return -1; }

    int rc = pthread_create(&t->tid, &attr, t->entry, t->arg);
    if (rc == EPERM && fifo_ok && !G_require_fifo) {
        /* Fallback: mancano i privilegi (CAP_SYS_NICE). SCHED_OTHER. */
        fprintf(stderr,
            "[rt_task] WARN: task '%s' non puo' usare SCHED_FIFO (manca CAP_SYS_NICE), "
            "ricado su SCHED_OTHER.\n", t->name);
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
    int actual_policy = -1;
    struct sched_param actual_param = { 0 };
    int sched_rc = pthread_getschedparam(t->tid, &actual_policy, &actual_param);
    int actual_cpu = -1;
    bool affinity_ok = true;
#ifdef __linux__
    cpu_set_t actual_set;
    affinity_ok = pthread_getaffinity_np(t->tid,sizeof actual_set,&actual_set)==0 &&
                  CPU_COUNT(&actual_set)==1 && CPU_ISSET(G_affinity_cpu,&actual_set);
    if (affinity_ok) actual_cpu = G_affinity_cpu;
#endif
    const char *policy_name = sched_rc != 0 ? "UNKNOWN" :
                              actual_policy == SCHED_FIFO ? "SCHED_FIFO" :
                              actual_policy == SCHED_RR ? "SCHED_RR" :
                              actual_policy == SCHED_OTHER ? "SCHED_OTHER" : "OTHER";
    fprintf(stderr, "[rt_task] task '%s' creato (requested_prio=%d, "
                    "policy=%s, actual_prio=%d, actual_cpu=%d, T=%ld ms, D=%ld ms)\n",
            t->name, t->prio, policy_name, actual_param.sched_priority,
            actual_cpu,
            t->period_ns / (1000L * 1000L), t->deadline_ns / (1000L * 1000L));
    if (G_require_fifo && (sched_rc != 0 || actual_policy != SCHED_FIFO ||
                          actual_param.sched_priority != t->prio || !affinity_ok)) {
        gl_rt_request_failure();
        pthread_join(t->tid, NULL);
        return -1;
    }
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
#ifdef __linux__
    char name[16];
    snprintf(name,sizeof name,"%.15s",t->name);
    (void)pthread_setname_np(pthread_self(),name);
#endif
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    t->next_release = now;
    gl_ts_add_ns(&t->next_release, t->period_ns);

    /* Bootstrap del logging: il job #0 (quello che gira ora, subito dopo
     * gl_rt_task_start) non ha un "release" misurato da una sleep
     * precedente perche' non esiste ancora; usiamo 'now' come
     * approssimazione ragionevole (unico job impreciso su un'intera run). */
    t->job_release = now;
    t->job_start   = now;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t->job_cpu_start);
    t->job_simstep_roundtrip_ns = 0;
    t->job_snapshot_age_ns = UINT64_MAX;
    t->job_sample_age_ns = UINT64_MAX;
    t->job_sleep_enter_ns = 0;
    t->job_previous_end_ns = 0;
    t->last_job_end_ns = 0;
    t->job_seq     = 0;
    t->job_open = true;
    t->debug_start = now;

    gl_telemetry_set_state(t->telemetry_slot, GL_TASK_STATE_RUNNING);
}

void gl_rt_task_finish(gl_rt_task_t *t)
{
    if (!t->job_open) return;
    struct timespec body_end, cpu_end;
    clock_gettime(CLOCK_MONOTONIC, &body_end);
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &cpu_end);
    gl_telemetry_bump_activation(t->telemetry_slot);
    size_t record = gl_logbuf_push(t->name, t->job_seq, ts_to_ns(&t->job_release),
        ts_to_ns(&t->job_start), ts_to_ns(&body_end), 0,
        ts_to_ns(&cpu_end) - ts_to_ns(&t->job_cpu_start), t->job_simstep_roundtrip_ns,
        0, t->job_snapshot_age_ns);
    gl_logbuf_activation(record,t->job_sleep_enter_ns,t->job_previous_end_ns,
                         (uint64_t)t->period_ns,(uint64_t)t->deadline_ns);
    struct timespec completed;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &cpu_end);
    clock_gettime(CLOCK_MONOTONIC, &completed);
    uint64_t end = ts_to_ns(&completed);
    t->last_job_end_ns = end;
    bool miss = end > ts_to_ns(&t->job_release) + (uint64_t)t->deadline_ns;
    uint64_t skipped = 0, cancelled = 0;
    bool notify = false;
    if (miss && t->enforce_deadline) {
        atomic_store(&g_failed,true);
        notify = !atomic_exchange(&G_contract_failed,true);
    }
    if (end >= ts_to_ns(&t->next_release) &&
        (!t->enforce_deadline || atomic_load(&G_contract_failed))) {
        uint64_t elapsed = (end-ts_to_ns(&t->next_release))/(uint64_t)t->period_ns+1;
        if (t->enforce_deadline) cancelled=elapsed;
        else skipped=elapsed;
        gl_ts_add_ns(&t->next_release,(long)(elapsed*(uint64_t)t->period_ns));
    }
    gl_logbuf_complete(record,end,miss,ts_to_ns(&cpu_end)-ts_to_ns(&t->job_cpu_start),
                       skipped,t->job_sample_age_ns,cancelled);
    if (notify && G_fault_handler) G_fault_handler("critical job deadline missed");
    if (miss) { ++t->deadline_misses; gl_telemetry_bump_deadline_miss(t->telemetry_slot); }
    ++t->job_seq;
    atomic_fetch_add(&t->heartbeat, 1);
    t->job_open = false;
}

void gl_rt_task_sleep_until_next_period(gl_rt_task_t *t)
{
    gl_rt_task_finish(t);
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);

    /* Hook di test/demo del watchdog (M3, disattivo di default): se
     * configurato per questo task e il tempo e' scaduto, si blocca qui
     * per sempre (heartbeat congelato) invece di continuare il ciclo
     * periodico normale. Resta comunque reattivo allo shutdown globale. */
    if (G_freeze_after_s >= 0.0 && strcmp(t->name, G_freeze_name) == 0) {
        double elapsed_s = (double)(ts_to_ns(&now) - ts_to_ns(&t->debug_start)) / 1e9;
        if (elapsed_s >= G_freeze_after_s) {
            fprintf(stderr, "[rt_task] DEBUG: task '%s' si blocca deliberatamente "
                            "(test watchdog, t=%.1fs)\n", t->name, elapsed_s);
            gl_telemetry_set_state(t->telemetry_slot, GL_TASK_STATE_STOPPED);
            struct timespec nap = { .tv_sec = 0, .tv_nsec = 100000000L };
            while (!gl_rt_should_stop())
                nanosleep(&nap, NULL);
            return;
        }
    }

    gl_telemetry_set_state(t->telemetry_slot, GL_TASK_STATE_SLEEPING);
    struct timespec sleep_enter;
    clock_gettime(CLOCK_MONOTONIC, &sleep_enter);
    if (sleep_until_abs(&t->next_release) != 0) {
        gl_rt_request_failure();
        if (G_fault_handler) G_fault_handler("periodic sleep failed");
        return;
    }

    struct timespec wake;
    clock_gettime(CLOCK_MONOTONIC, &wake);
    gl_telemetry_set_state(t->telemetry_slot, GL_TASK_STATE_RUNNING);

    if (gl_rt_should_stop()) return;
    t->job_open = true;

    /* release/start del PROSSIMO job (quello che il chiamante sta per
     * eseguire): loggati al giro successivo di questa stessa funzione. */
    t->job_release = t->next_release;
    t->job_start   = wake;
    t->job_sleep_enter_ns = ts_to_ns(&sleep_enter);
    t->job_previous_end_ns = t->last_job_end_ns;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t->job_cpu_start);
    t->job_simstep_roundtrip_ns = 0;
    t->job_snapshot_age_ns = UINT64_MAX;
    t->job_sample_age_ns = UINT64_MAX;

    gl_ts_add_ns(&t->next_release, t->period_ns);
}
