/*
 * planner.h — ordinary traffic light phase planning.
 *
 * No I/O: it reads the snapshot, decides, and queues SET_PHASE commands. That
 * is what lets it run at the lowest priority without holding anything anyone
 * else needs.
 *
 * Policy: bring the yellow forward when the waiting green phase has a longer
 * queue than the one being served, by more than a small margin, while
 * respecting a minimum and a maximum green time. Intersections under emergency
 * preemption are skipped, and so are those whose data failed to refresh this
 * cycle.
 */

#ifndef GREENLIGHT_PLANNER_H
#define GREENLIGHT_PLANNER_H

/* Task body; arg is the task's own gl_rt_task_t*. */
void *gl_planner_task(void *arg);

#endif /* GREENLIGHT_PLANNER_H */
