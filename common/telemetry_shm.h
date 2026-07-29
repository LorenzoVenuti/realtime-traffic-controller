/*
 * telemetry_shm.h — shared memory layout for real-time telemetry.
 *
 * The only contract between two independent binaries:
 *
 *   greenlight_rt (controller/) — PRODUCER. One writer per slot, atomic stores,
 *                                 no locks. A lock here would let an observer
 *                                 block a real-time task, which is the one thing
 *                                 an observer must never be able to do.
 *   dashboard (tools/)          — read-only CONSUMER, not linked against the
 *                                 controller, sampling the state at its own pace.
 *
 * No functions live here, only the data layout: production is in
 * controller/src/telemetry.c, consumption in tools/src/dashboard.c. Keeping the
 * two apart is what makes the dashboard safe to start, stop or crash at any time
 * without touching the controller's timing.
 *
 * See docs/architecture.md, "Observability".
 */

#ifndef GREENLIGHT_TELEMETRY_SHM_H
#define GREENLIGHT_TELEMETRY_SHM_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#define GL_TELEMETRY_SHM_NAME   "/greenlight_telemetry"
#define GL_TELEMETRY_MAX_TASKS  8
#define GL_TELEMETRY_NAME_LEN   24

/* Generic states, maintained automatically for every periodic task, plus two
 * gateway-only substates. Those two exist so the resource-server pattern is
 * visible while it happens: at any instant the gateway is either applying other
 * tasks' commands or doing TraCI I/O on their behalf — never anything else,
 * being the only task allowed to touch the socket. */
typedef enum {
    GL_TASK_STATE_INIT = 0,     /* slot registered, thread not started yet */
    GL_TASK_STATE_RUNNING,      /* inside the periodic body */
    GL_TASK_STATE_SLEEPING,     /* waiting for the next period */
    GL_TASK_STATE_GW_CMDQ,      /* gateway only: draining the command queue */
    GL_TASK_STATE_GW_SIMSTEP,   /* gateway only: simulation step and sensing */
    GL_TASK_STATE_STOPPED,
} gl_task_state_t;

typedef struct {
    char              name[GL_TELEMETRY_NAME_LEN];
    int               prio;
    long              period_ns;
    _Atomic uint32_t  state;           /* a gl_task_state_t value */
    _Atomic uint64_t  state_since_ns;  /* CLOCK_MONOTONIC at the last transition */
    _Atomic uint64_t  activations;     /* completed jobs */
    _Atomic uint64_t  deadline_misses;
    _Atomic bool      valid;           /* slot registered and in use */
} gl_telemetry_slot_t;

typedef struct {
    _Atomic uint32_t    n_tasks;
    gl_telemetry_slot_t tasks[GL_TELEMETRY_MAX_TASKS];
} gl_telemetry_t;

#endif /* GREENLIGHT_TELEMETRY_SHM_H */
