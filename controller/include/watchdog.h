/*
 * watchdog.h — supervision: heartbeats and the failsafe.
 *
 * Watches the heartbeat every task already advances in rt_task.c. If one stops
 * advancing for longer than its threshold, the watchdog forces every traffic
 * light to red and latches: from that point the gateway rejects any subsequent
 * phase or program command, permanently, until the process is restarted.
 *
 * The latch is the important part. A stuck controller that recovers halfway —
 * some lights driven, some frozen — is more dangerous than one that stops in a
 * state everybody understands. All red is not a working traffic system, but it
 * is a safe one.
 *
 * Known and deliberate limit: if the *gateway* is what stalls, the failsafe
 * cannot execute, because nobody is draining the command queue any more — the
 * gateway is the sole owner of the socket. The watchdog still detects and logs
 * the stall. Recovery in that case belongs to the process level (external
 * supervision, automatic restart), not to the thread level. Pretending
 * otherwise would mean giving a second task access to the socket, reintroducing
 * exactly the concurrent access this architecture exists to prevent. See
 * docs/architecture.md.
 *
 * The watchdog also does not watch itself: a stalled watchdog cannot detect its
 * own stall. That is inherent to single-watchdog designs, and it is stated here
 * rather than left for someone to discover.
 */

#ifndef GREENLIGHT_WATCHDOG_H
#define GREENLIGHT_WATCHDOG_H

#include "rt_task.h"

#include <stdbool.h>

/* Register a task to supervise. Called from main() with a pointer that stays
 * valid for the whole run. Up to four slots; returns 0 on success, -1 when they
 * are exhausted. */
int gl_watchdog_register(gl_rt_task_t *t);

/* True once the failsafe has fired. It latches: it stays true until the process
 * restarts. Consulted by the gateway to reject non-failsafe commands. */
bool gl_watchdog_failsafe_active(void);

/* Task body; arg is the task's own gl_rt_task_t*. */
void *gl_watchdog_task(void *arg);

#endif /* GREENLIGHT_WATCHDOG_H */
