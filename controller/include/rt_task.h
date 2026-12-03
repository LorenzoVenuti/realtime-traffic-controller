/* Periodic POSIX task helpers and observed timing; no schedulability guarantee.
 * Linux uses absolute clock_nanosleep; Darwin emulates it with relative sleep.
 * Critical releases are retained while within deadline; overload is explicit.
 */

#ifndef GREENLIGHT_RT_TASK_H
#define GREENLIGHT_RT_TASK_H

#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <time.h>

typedef struct {
    const char     *name;
    int             prio;          /* priorita' SCHED_FIFO; <=0 => SCHED_OTHER */
    long            period_ns;     /* periodo di attivazione (gia' scalato da --time-scale) */
    /* Relative response deadline from the original release. It controls miss
     * accounting and, when enforce_deadline is true, latched failure/cancellation.
     * Releases still follow period_ns. Nonpositive D defaults to T at creation.
     * Handler/gateway have T=50 ms and D=100 ms at nominal speed. */
    long            deadline_ns;
    bool            enforce_deadline;
    void          *(*entry)(void *);
    void           *arg;

    pthread_t       tid;
    struct timespec next_release;
    unsigned long   deadline_misses;

    /* incrementato a ogni job completato: il watchdog (M3) verifichera'
     * che avanzi. atomic: letto da un altro thread senza lock. */
    _Atomic unsigned long heartbeat;

    /* slot nella shm di telemetria (ARCHITETTURA.md par. 11), assegnato
     * da gl_rt_task_create(); -1 se la telemetria e' disattivata. Gli
     * stati generici (RUNNING/SLEEPING) sono gestiti automaticamente da
     * gl_rt_task_start/sleep_until_next_period; il gateway sovrascrive i
     * propri sottostati (GW_CMDQ/GW_SIMSTEP) direttamente. */
    int             telemetry_slot;

    /* logging per job (PLANNING.md M2): release e start del job
     * CORRENTE, catturati alla fine della sleep precedente; il record
     * completo (con end = ingresso della prossima sleep) viene accodato
     * in logbuf da gl_rt_task_sleep_until_next_period. */
    struct timespec job_release;
    struct timespec job_start;
    /* Per-thread CPU clock at job start; independent of wall-clock waits. */
    struct timespec job_cpu_start;
    /* Elapsed time inside the SIMSTEP TraCI call; zero for other jobs. */
    uint64_t        job_simstep_roundtrip_ns;
    /* Age of the copied snapshot when a decision job reads it. */
    uint64_t        job_snapshot_age_ns;
    uint64_t        job_sample_age_ns;
    /* Userspace timestamp immediately before the absolute sleep call. This is
     * not the kernel timer-arm timestamp. Zero for bootstrap.
     * previous_end includes the previous record preparation, but precedes its
     * counter/commit tail. Their gap exposes that previously unmeasured tail. */
    uint64_t        job_sleep_enter_ns;
    uint64_t        job_previous_end_ns;
    uint64_t        last_job_end_ns;
    unsigned long   job_seq;
    bool job_open;

    /* wall-clock di avvio del task, per l'hook di test gl_rt_debug_freeze. */
    struct timespec debug_start;
} gl_rt_task_t;

/* Crea il thread con SCHED_FIFO se possibile, altrimenti SCHED_OTHER. */
int  gl_rt_task_create(gl_rt_task_t *t);

/* Aspetta la terminazione del thread. */
int  gl_rt_task_join(gl_rt_task_t *t);

/* Da chiamare dal corpo del thread, all'inizio della funzione entry. */
void gl_rt_task_start(gl_rt_task_t *t);

/* Complete the current job against its original release + deadline, then use
 * the next absolute release. Critical jobs retain overdue releases while the
 * contract holds; after a miss, latch failure and explicitly count cancellations.
 * Best-effort jobs resynchronize and count skipped releases. No unlimited backlog.
 */
void gl_rt_task_sleep_until_next_period(gl_rt_task_t *t);
void gl_rt_task_finish(gl_rt_task_t *t);
void gl_rt_require_fifo(bool required);
/* Configure the common worker CPU before creating any thread. Linux only;
 * unavailable CPUs fail explicitly instead of silently changing the model. */
int gl_rt_set_cpu(int cpu);
/* Registered before thread creation; called outside all metadata mutexes. */
void gl_rt_set_fault_handler(void (*handler)(const char *));

/* Segnali di shutdown globali. */
void gl_rt_request_stop(void);
void gl_rt_request_failure(void);
bool gl_rt_failed(void);
bool gl_rt_should_stop(void);

/* Inizializza un mutex con protocollo PTHREAD_PRIO_INHERIT (PIP).
 * Se il protocollo non e' disponibile, fallback a mutex standard con
 * warning. Ritorna 0 su successo. */
int gl_mutex_init_pi(pthread_mutex_t *m);

/* Solo per test/demo del watchdog (M3): fa "bloccare" deliberatamente
 * (smette di avanzare l'heartbeat, resta comunque reattivo a
 * gl_rt_request_stop per uno shutdown pulito) il task di nome
 * 'task_name' dopo 'after_s' secondi wall-clock dal proprio avvio.
 * Nessun effetto se non chiamata. Va chiamata da main() prima di
 * creare i task. Vedi anche l'opzione --freeze-task. */
void gl_rt_debug_freeze(const char *task_name, double after_s);

#endif /* GREENLIGHT_RT_TASK_H */
