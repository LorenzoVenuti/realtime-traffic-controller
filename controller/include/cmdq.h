/*
 * cmdq.h — actuation command queue towards the TraCI gateway.
 *
 * Producers: the planner and the emergency handler. Consumer: the gateway
 * alone, which drains it on every activation BEFORE the simulation step, in
 * priority order and FIFO within a priority.
 *
 * Push never blocks. A blocking push would let a low-priority task hold up a
 * high-priority one — the priority inversion this whole architecture exists to
 * avoid, reintroduced through the back door. If the queue is full the caller
 * logs it and retries next period.
 *
 * The command priorities encode the decision hierarchy: failsafe outranks
 * emergency, which outranks ordinary planning.
 */

#ifndef GREENLIGHT_CMDQ_H
#define GREENLIGHT_CMDQ_H

typedef enum {
    GL_CMD_SET_PHASE,      /* force a phase index in the active program */
    GL_CMD_SET_PROGRAM,    /* switch program (static_rt / emergency_we) */
    GL_CMD_FAILSAFE,       /* force all-red, from the watchdog */
} gl_cmd_type_t;

#define GL_CMDPRIO_PLANNER     10
#define GL_CMDPRIO_EMERGENCY  100
#define GL_CMDPRIO_FAILSAFE   200   /* reserved for the watchdog */

#define GL_CMD_PROGRAM_LEN     24

typedef struct {
    gl_cmd_type_t type;
    int           prio;
    int           tl_idx;
    int           phase;                        /* for SET_PHASE */
    char          program[GL_CMD_PROGRAM_LEN];  /* for SET_PROGRAM */
} gl_cmd_t;

/* Initialise the queue, with a priority-inheritance mutex. 0 on success. */
int gl_cmdq_init(void);

/* Enqueue a command. 0 on success, -1 if the queue is full. */
int gl_cmdq_push(const gl_cmd_t *c);

/* Remove the highest-priority command, FIFO among equals.
 * 0 on success, -1 if the queue is empty. */
int gl_cmdq_pop(gl_cmd_t *out);

#endif /* GREENLIGHT_CMDQ_H */
