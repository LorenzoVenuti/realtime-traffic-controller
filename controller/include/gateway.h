/*
 * gateway.h — the TraCI gateway task: sole owner of the socket.
 *
 * Resource server pattern (docs/architecture.md). The TraCI channel is a
 * sequential, non-preemptable resource, so exactly one task serves it, at the
 * ceiling priority. No other task performs I/O.
 *
 * This replaced an earlier design where three tasks shared the socket under a
 * global mutex with no priority inheritance: it worked, and it had unbounded
 * priority inversion and a blocking term nobody could compute — which means no
 * honest schedulability analysis was possible.
 *
 * Cycle (T = 50 ms):
 *   1. drain the command queue in priority order and execute it;
 *   2. every second activation: one 0.1 s simulation step. Traffic light phases
 *      and detector queues are subscribed once during init and arrive attached
 *      to THAT SAME response, at no extra roundtrip. Emergency vehicles are
 *      still polled explicitly — a context subscription filtered by vehicle
 *      class would remove that too. Then publish the snapshot.
 *
 * Commands are executed BEFORE the step, so actuation requested by the
 * consumers becomes visible in the world on the next step, with a worst case of
 * one activation (50 ms) of latency.
 */

#ifndef GREENLIGHT_GATEWAY_H
#define GREENLIGHT_GATEWAY_H

#include "traci.h"

/* Take ownership of the TraCI connection and prepare the gateway state.
 *
 * Activates the neutral program on every traffic light: with additional files,
 * SUMO makes the last loaded program the active one, so without this step the
 * simulation could start in the emergency program. sim_end_s <= 0 means no
 * limit. Returns 0 on success. */
int gl_gateway_init(gl_traci_t *traci, double sim_end_s);

/* Task body; arg is the task's own gl_rt_task_t*. */
void *gl_gateway_task(void *arg);

#endif /* GREENLIGHT_GATEWAY_H */
