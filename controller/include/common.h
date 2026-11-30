/*
 * common.h — Tipi e costanti condivise tra i moduli di greenlight_rt.
 */

#ifndef GREENLIGHT_COMMON_H
#define GREENLIGHT_COMMON_H

#include <stdint.h>
#include <stdbool.h>
#include <time.h>

#define GL_TRACI_HOST            "127.0.0.1"
#define GL_TRACI_PORT            8813
/* Failure-detection and data-freshness budgets; not hard timing proofs. */
#define GL_TRACI_REQUEST_TIMEOUT_NS (250ULL * 1000ULL * 1000ULL)
#define GL_GATEWAY_IO_BUDGET_NS     (500ULL * 1000ULL * 1000ULL)
#define GL_SNAPSHOT_MAX_AGE_NS      (500ULL * 1000ULL * 1000ULL)
/* Scenario requirements; successful-service/platform bounds remain conditional. */
#define GL_EMERGENCY_DECISION_NS    (100ULL * 1000ULL * 1000ULL)
#define GL_EMERGENCY_START_NS       (500ULL * 1000ULL * 1000ULL)
#define GL_EMERGENCY_YELLOW_S       3.0
#define GL_EMERGENCY_CLEARANCE_S    1.0
#define GL_EMERGENCY_COMPLETE_S     5.0

#define GL_SIM_STEP_LENGTH_S     0.1     /* deve coincidere con .sumocfg */

#define GL_NUM_INTERSECTIONS     4
#define GL_MAX_EMERG             4       /* Bounded discovery capacity, including explicit scope faults. */
#define GL_MAX_ACTIVE_EMERGENCIES 2

/* Direzioni "logiche" di un incrocio. Non tutti gli incroci hanno tutte
 * e 4 le direzioni (es. incrocio1 non ha N). */
typedef enum {
    GL_DIR_W = 0,
    GL_DIR_E,
    GL_DIR_N,
    GL_DIR_S,
    GL_DIR_COUNT
} gl_direction_t;

/* Policy del planner (secondi simulati) */
#define GL_MIN_GREEN_S           10.0
#define GL_MAX_GREEN_S           45.0
/* differenziale di coda (veicoli) sopra cui lo squilibrio fra le due fasi
 * green e' considerato significativo */
#define GL_QUEUE_BIAS            2

/* Periodi nominali dei task RT (nanosecondi, prima della time-scale) */
#define GL_PERIOD_GATEWAY_NS     (  50L * 1000L * 1000L)   /*  50 ms */
#define GL_PERIOD_EMERGENCY_NS   (  50L * 1000L * 1000L)   /*  50 ms */
#define GL_PERIOD_WATCHDOG_NS    ( 200L * 1000L * 1000L)   /* 200 ms */
#define GL_PERIOD_PLANNER_NS     ( 500L * 1000L * 1000L)   /* 500 ms */

/* Project-chosen accounting deadline; the simulation step is 100 ms.
 * A response beyond 50 ms is not automatically a modelling error. Neither this
 * deadline nor the failure budgets establish a physical safety requirement. */
#define GL_DEADLINE_GATEWAY_NS   ( 100L * 1000L * 1000L)   /* 100 ms, = GL_SIM_STEP_LENGTH_S */

/* The handler polls every 50 ms, while its configured job deadline is
 * 100 ms. This changes deadline accounting, not the polling cadence or
 * the approach-zone-to-green requirement. */
#define GL_DEADLINE_EMERGENCY_NS ( 100L * 1000L * 1000L)

/* Watchdog/emergency precede the I/O gateway; planner runs below it.
 * A CPU timing proof still needs execution, blocking and release-jitter bounds. */
#define GL_PRIO_WATCHDOG         95
#define GL_PRIO_EMERGENCY        94
#define GL_PRIO_PLANNER          90
#define GL_PRIO_GATEWAY          93

/* Emergenza v2 (M3): la preemption dell'incrocio target scatta quando il
 * veicolo entra nella "approach zone", definita come la maggiore fra:
 *   - distanza percorsa in GL_EMERG_ETA_THRESHOLD_S secondi alla velocita'
 *     attuale (criterio temporale, dominante quando il veicolo viaggia);
 *   - GL_EMERG_MIN_DIST_M metri (criterio di distanza, dominante quando il
 *     veicolo e' fermo/lento vicino allo stop, es. in coda).
 * Il doppio criterio evita sia il mancato preempt (un veicolo fermo ha
 * ETA infinito ma va servito se e' vicino) sia il preempt spurio (un
 * veicolo appena entrato con velocita' ~0 e' lontano: niente preempt).
 * La distanza residua usa la lunghezza REALE della corsia letta da SUMO
 * (snapshot.lane_len), non la distanza nodo-nodo. */
#define GL_EMERG_ETA_THRESHOLD_S  3.0
#define GL_EMERG_MIN_DIST_M       25.0

/* Maximum confirmed reservation duration, in simulation seconds. Exceeding
 * this bound while a known priority vehicle still needs the junction latches
 * failure. Never restore normal traffic underneath a waiting convoy follower. */
#define GL_EMERG_MAX_PREEMPT_S    30.0

/* Watchdog (M3): un task e' considerato bloccato se il suo heartbeat non
 * avanza per questo multiplo del proprio periodo... */
#define GL_WATCHDOG_STALL_PERIODS  3
/* ...MA la soglia risultante non puo' scendere sotto questo minimo
 * assoluto (ns). BUG TROVATO E CORRETTO IN M5 (docs/CODE_REVIEW.md):
 * con --time-scale < 1 tutti i periodi si riducono proporzionalmente
 * (es. a 0.1 il gateway passa da 50ms a 5ms), quindi la soglia
 * "3 periodi" scende a pochi millisecondi — sotto il rumore di
 * scheduling reale del sistema operativo.
 *
 * Valore alzato da 150ms a 1s dopo la verifica su Linux (S2.16,
 * ROADMAP_DEV.md): anche con SCHED_FIFO reale attivo e un periodo di
 * grazia di avvio (GL_WATCHDOG_GRACE_NS), su una VM virtualizzata e'
 * stato osservato un job del gateway superare 150ms a run gia' avviata,
 * in concomitanza con un evento di frenata di emergenza in SUMO — il
 * tempo di risposta del gateway dipende anche da quanto SUMO impiega a
 * rispondere al SIMSTEP, che varia con la complessita' del calcolo
 * fisico in corso in quel passo, non solo dal nostro scheduling. 150ms
 * era tarato sull'osservazione (piu' rapida) di macOS nativo; 1s da
 * margine realistico contro questa variabilita' senza rinunciare a
 * rilevare un blocco vero (che resta bloccato per sempre, quindi supera
 * comunque qualunque soglia finita). */
#define GL_WATCHDOG_MIN_THRESHOLD_NS  (1000L * 1000L * 1000L)   /* 1 s */

/* Periodo di grazia (ns, wall-clock reale) dopo la registrazione di un
 * task durante il quale il watchdog non lo valuta affatto per stallo.
 * BUG TROVATO E CORRETTO SU LINUX (docs/CODE_REVIEW.md CORREZIONE 4):
 * il primo step reale del gateway (che aggancia le 30 subscription per
 * la prima volta) puo' costare sensibilmente di piu' della soglia fissa
 * su un host lento o virtualizzato (osservato: >150ms su una VM UTM/
 * Apple Virtualization, contro poche decine di microsecondi su macOS
 * nativo) — un costo "una tantum" di avvio, non un sintomo di blocco.
 * Il minimo assoluto sopra non basta a coprirlo perche' e' pensato per
 * la fase di regime, non per il transitorio di avvio. La grazia e'
 * un pattern standard nei watchdog reali proprio per questo motivo. */
#define GL_WATCHDOG_GRACE_NS          (2000L * 1000L * 1000L) /* 2 s */

/* Linux worker affinity: one logical CPU/vCPU. This does not supply native
 * isolation, interference/jitter bounds or a schedulability proof. */
#define GL_RT_AFFINITY_CPU       0

/* Helper per aritmetica timespec */
static inline void gl_ts_add_ns(struct timespec *t, long ns)
{
    t->tv_sec += ns / 1000000000L;
    t->tv_nsec += ns % 1000000000L;
    if (t->tv_nsec >= 1000000000L) { t->tv_nsec -= 1000000000L; ++t->tv_sec; }
}

#endif /* GREENLIGHT_COMMON_H */
