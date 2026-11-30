/*
 * planner.h — Task di pianificazione delle fasi semaforiche.
 *
 * Nessun I/O: legge lo snapshot, decide, accoda comandi SET_PHASE.
 * Logica v1: anticipa il giallo quando la fase green "in attesa" ha una
 * coda maggiore di quella servita (oltre GL_QUEUE_BIAS), rispettando
 * GL_MIN_GREEN_S / GL_MAX_GREEN_S. Salta gli incroci in preemption
 * emergenza e quelli con dati stale.
 */

#ifndef GREENLIGHT_PLANNER_H
#define GREENLIGHT_PLANNER_H

/* Corpo del task (arg = gl_rt_task_t* di se stesso). */
void *gl_planner_task(void *arg);

#endif /* GREENLIGHT_PLANNER_H */
