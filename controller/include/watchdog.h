/*
 * watchdog.h — Task di sorveglianza (M3): heartbeat + failsafe.
 *
 * Sorveglia l'avanzamento (heartbeat, gia' aggiornato da ogni task in
 * rt_task.c) dei task registrati. Se uno smette di avanzare per piu' di
 * GL_WATCHDOG_STALL_PERIODS periodi propri, attiva il failsafe: tutti i
 * TL a rosso (GL_CMD_FAILSAFE) e blocco permanente (latch, non si
 * resetta da solo) di qualunque comando SET_PHASE/SET_PROGRAM successivo
 * — vedi il controllo in gateway.c.
 *
 * Limite noto e deliberato: se e' il *gateway* a bloccarsi, il failsafe
 * non puo' eseguirsi, perche' nessuno drena piu' la coda comandi (il
 * gateway e' l'unico proprietario del socket, ARCHITETTURA.md par. 4).
 * Il watchdog rileva comunque il blocco e lo logga: la correzione in
 * quel caso appartiene al livello di processo (supervisione esterna,
 * es. restart automatico), non al livello di thread — discusso in
 * ARCHITETTURA.md par. 8.
 *
 * Il watchdog non sorveglia se stesso: e' un limite noto dei design a
 * singolo watchdog (un watchdog bloccato non può rilevare se stesso).
 */

#ifndef GREENLIGHT_WATCHDOG_H
#define GREENLIGHT_WATCHDOG_H

#include "rt_task.h"

#include <stdbool.h>

/* Registra un task da sorvegliare. Va chiamata da main() con un
 * puntatore che resta valido per tutta la run (le gl_rt_task_t sono
 * variabili locali di main(), unite con join prima del return: va bene).
 * Max 4 slot. Ritorna 0 su successo, -1 se gli slot sono esauriti. */
int gl_watchdog_register(gl_rt_task_t *t);

/* true se il failsafe e' stato attivato (latch: resta true fino a
 * riavvio del processo). Consultata da gateway.c per rifiutare i
 * comandi SET_PHASE/SET_PROGRAM non-failsafe. */
bool gl_watchdog_failsafe_active(void);

/* Latch all-red for a detected control fault, using reserved queue admission. */
void gl_watchdog_trigger_failsafe(const char *reason);

/* Corpo del task (arg = gl_rt_task_t* di se stesso). */
void *gl_watchdog_task(void *arg);

#endif /* GREENLIGHT_WATCHDOG_H */
