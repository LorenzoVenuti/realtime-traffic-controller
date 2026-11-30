/*
 * telemetry_shm.h — layout condiviso della shared memory di telemetria RT.
 *
 * Unico contratto tra due binari indipendenti:
 *   - greenlight_rt (controller/): PRODUTTORE, unico scrittore per slot,
 *     store atomici, nessun lock (ARCHITETTURA.md par. 11).
 *   - dashboard (tools/): CONSUMER a sola lettura, non linkato al
 *     controllore, campiona lo stato periodicamente per il proprio
 *     rendering.
 *
 * Non contiene funzioni: solo la struttura dati. La logica di
 * produzione sta in controller/src/telemetry.c, quella di consumo in
 * tools/src/dashboard.c.
 */

#ifndef GREENLIGHT_TELEMETRY_SHM_H
#define GREENLIGHT_TELEMETRY_SHM_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#define GL_TELEMETRY_SHM_NAME   "/greenlight_telemetry"
#define GL_TELEMETRY_MAX_TASKS  8
#define GL_TELEMETRY_NAME_LEN   24

/* Stati generici (gestiti automaticamente da rt_task.c per ogni task) +
 * due sottostati specifici del solo gateway, che rendono visibile il
 * pattern "resource server" di ARCHITETTURA.md par. 4: in ogni istante
 * il gateway sta o attuando comandi altrui (GW_CMDQ) o facendo I/O TraCI
 * per conto di tutti (GW_SIMSTEP) — mai altro, essendo l'unico task che
 * tocca il socket. */
typedef enum {
    GL_TASK_STATE_INIT = 0,     /* slot registrato, thread non ancora avviato */
    GL_TASK_STATE_RUNNING,      /* dentro il corpo periodico */
    GL_TASK_STATE_SLEEPING,     /* in attesa del prossimo periodo */
    GL_TASK_STATE_GW_CMDQ,      /* solo gateway: sta drenando la coda comandi */
    GL_TASK_STATE_GW_SIMSTEP,   /* solo gateway: sta facendo SIMSTEP + sensing */
    GL_TASK_STATE_STOPPED,
} gl_task_state_t;

typedef struct {
    char              name[GL_TELEMETRY_NAME_LEN];
    int               prio;
    long              period_ns;
    _Atomic uint32_t  state;           /* valore di gl_task_state_t */
    _Atomic uint64_t  state_since_ns;  /* CLOCK_MONOTONIC dell'ultima transizione */
    _Atomic uint64_t  activations;     /* job completati */
    _Atomic uint64_t  deadline_misses;
    _Atomic bool      valid;           /* slot registrato e in uso */
} gl_telemetry_slot_t;

typedef struct {
    _Atomic uint32_t    n_tasks;
    gl_telemetry_slot_t tasks[GL_TELEMETRY_MAX_TASKS];
} gl_telemetry_t;

#endif /* GREENLIGHT_TELEMETRY_SHM_H */
