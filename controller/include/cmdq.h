/* Priority command queue: 32 ordinary, four active critical and four red slots.
 * Producers are planner/emergency/watchdog; only the gateway consumes.
 * Mutex acquisition can block. Full ordinary capacity rejects an entire batch.
 * Failsafe latches admission, cancels ordinary work and inserts all red atomically.
 */

#ifndef GREENLIGHT_CMDQ_H
#define GREENLIGHT_CMDQ_H

#include <stdint.h>
#include <stddef.h>

typedef enum {
    GL_CMD_SET_PHASE,      /* forza l'indice di fase del programma attivo */
    GL_CMD_SET_PROGRAM,    /* cambia programma (static_rt / emergency_we) */
    GL_CMD_FAILSAFE,       /* forza lo stato RYG a tutto rosso (watchdog, M3) */
} gl_cmd_type_t;

#define GL_CMDPRIO_PLANNER     10
#define GL_CMDPRIO_EMERGENCY  100
#define GL_CMDPRIO_FAILSAFE   200   /* riservato al watchdog (M3) */

#define GL_CMD_PROGRAM_LEN     24

typedef struct {
    uint64_t      id;
    uint64_t      enqueue_ns;
    gl_cmd_type_t type;
    int           prio;
    int           tl_idx;
    int           expected_phase; /* Snapshot phase when planner requested the change. */
    int           phase;                        /* per SET_PHASE */
    char          program[GL_CMD_PROGRAM_LEN];  /* per SET_PROGRAM */
    uint64_t      origin_wall_ns;                /* first observed approach-zone entry */
    double        origin_sim_time_s;
    uint64_t      decision_deadline_ns;
    uint64_t      start_deadline_ns;
    uint64_t      deadline_ns;
    double        deadline_sim;
    char          origin_vehicle[128];
} gl_cmd_t;

/* Inizializza la coda (mutex PI). 0 su successo. */
int gl_cmdq_init(void);

/* Accoda un comando. 0 su successo, -1 se la coda e' piena. */
int gl_cmdq_push(const gl_cmd_t *c);

/* Enqueue all commands as one transition, or reject all if capacity is insufficient.
 * On success, ids receives the assigned command IDs in input order. */
int gl_cmdq_push_batch(const gl_cmd_t *commands, size_t count, uint64_t *ids);

/* Pop red first, then critical FIFO, then ordinary priority/FIFO.
 * Return 0 on success, -1 when no eligible queued request exists. */
int gl_cmdq_pop(gl_cmd_t *out);
/* Gateway checkpoint: never consume ordinary planner work. */
int gl_cmdq_pop_urgent(gl_cmd_t *out);
/* Critical capacity stays reserved while a popped transition is active. */
void gl_cmdq_complete(uint64_t id);
/* Stop admission and close queued outcomes. Return cancelled critical count;
 * the gateway must close active transitions first. */
int gl_cmdq_shutdown(void);
#define GL_CMD_MAX_PENDING 40

/* Latch admission, cancel ordinary work and enqueue all four all-red commands
 * atomically in reserved slots. Repeated calls are idempotent. */
void gl_cmdq_activate_failsafe(void);

#endif /* GREENLIGHT_CMDQ_H */
