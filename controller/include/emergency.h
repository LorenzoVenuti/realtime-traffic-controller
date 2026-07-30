/*
 * emergency.h — emergency vehicle handling.
 *
 * No I/O: it reads emergency vehicles from the snapshot, maps the vehicle's
 * current edge to the intersection that must be preempted, and queues
 * SET_PROGRAM commands at emergency priority, which overtake the planner in the
 * queue.
 *
 * Preemption starts when the vehicle enters the approach zone — computed from
 * its position and speed — not the moment it is seen on the edge. The
 * difference matters: preempting on sight holds a green for the whole length of
 * an edge, starving every other approach for no benefit, while the guarantee
 * that actually matters is green at the moment of arrival. Releasing the
 * previous intersection stays immediate on an edge change.
 *
 * One robustness case worth naming: while a vehicle is physically inside an
 * intersection, SUMO reports an internal edge (":incrocioN_..."). The
 * preemption state is then left untouched, which prevents a restore/preempt
 * flip-flop in the middle of a crossing.
 */

#ifndef GREENLIGHT_EMERGENCY_H
#define GREENLIGHT_EMERGENCY_H

/* Task body; arg is the task's own gl_rt_task_t*. */
void *gl_emergency_task(void *arg);

/* Index of the intersection currently preempted, -1 if none. Lock-free atomic
 * read, used by the planner to skip that intersection. */
int gl_emergency_preempted_tl(void);

#endif /* GREENLIGHT_EMERGENCY_H */
