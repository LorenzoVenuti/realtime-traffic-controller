/* Single TraCI socket owner, below watchdog/emergency and above the planner.
 * Every 50 ms: service urgent requests/active transitions and ordinary commands.
 * Every second activation: SIMSTEP by 0.1 s, parse subscriptions, discover
 * vehicles and publish a conservative snapshot. Urgent checkpoints run between
 * complete sensing exchanges; no parser/socket re-entry is allowed.
 * Clearance timers are simulation-state waits, not blocking thread sleeps.
 * Nominal cadence, timeout and priority do not prove successful I/O bounds.
 */

#ifndef GREENLIGHT_GATEWAY_H
#define GREENLIGHT_GATEWAY_H

#include "traci.h"

/* Prende in carico la connessione TraCI e prepara lo stato del gateway.
 * Attiva GL_PROG_STATIC su tutti i TL: negli additional SUMO "vince
 * l'ultimo programma caricato", quindi senza questo passo potrebbe
 * partire emergency_we. sim_end_s <= 0 = nessun limite.
 * Ritorna 0 su successo. */
int gl_gateway_init(gl_traci_t *traci, double sim_end_s);
/* Configure before thread creation; optional socket timing diagnostics. */
void gl_gateway_diagnose_io(bool enabled);

/* Corpo del task (arg = gl_rt_task_t* di se stesso). */
void *gl_gateway_task(void *arg);

#endif /* GREENLIGHT_GATEWAY_H */
