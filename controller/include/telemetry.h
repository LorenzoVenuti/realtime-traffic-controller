/*
 * telemetry.h — producer side of the real-time telemetry. See
 * common/telemetry_shm.h for the shared layout and docs/architecture.md for the
 * design.
 *
 * Principle: this is observation, never a functional requirement. If the shared
 * memory is unavailable for any reason, every function degrades to a safe no-op
 * — registration returns slot -1, and writers with slot < 0 do nothing — and the
 * controller runs exactly as if telemetry did not exist. Anything else would
 * mean a debugging aid could take down the system it observes.
 */

#ifndef GREENLIGHT_TELEMETRY_H
#define GREENLIGHT_TELEMETRY_H

#include "telemetry_shm.h"

/* Create (or reuse) the shared segment. Call once from main(), before creating
 * the tasks. Returns 0 on success, -1 if telemetry stays disabled — a warning on
 * stderr, not a fatal error. */
int gl_telemetry_init(void);

/* Register a task and return its slot index (>=0), or -1 if telemetry is
 * disabled or the slots are exhausted. */
int gl_telemetry_register(const char *name, int prio, long period_ns);

/* Atomic store of the current state. slot < 0 is a no-op. */
void gl_telemetry_set_state(int slot, gl_task_state_t state);

void gl_telemetry_bump_activation(int slot);
void gl_telemetry_bump_deadline_miss(int slot);

/* Mark every slot stopped and unlink the segment. Consumers already attached
 * keep reading the final state until they exit: unlinking removes the name, not
 * the mapping of a process that already holds one. */
void gl_telemetry_close(void);

#endif /* GREENLIGHT_TELEMETRY_H */
