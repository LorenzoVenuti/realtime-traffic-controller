/*
 * telemetry.h — lato produttore della telemetria RT (vedi telemetry_shm.h
 * per il layout condiviso e ARCHITETTURA.md par. 11 per il design).
 *
 * Principio: e' osservabilita' pura, mai un requisito funzionale. Se la
 * shared memory non e' disponibile per qualunque motivo, tutte le
 * funzioni diventano no-op sicuri (ritornano slot -1, gli scrittori con
 * slot < 0 non fanno nulla): il controllore deve continuare a funzionare
 * esattamente come se la telemetria non esistesse.
 */

#ifndef GREENLIGHT_TELEMETRY_H
#define GREENLIGHT_TELEMETRY_H

#include "telemetry_shm.h"

/* Crea (o riusa) il segmento condiviso. Va chiamata una sola volta in
 * main(), prima di creare i task. Ritorna 0 su successo, -1 se la
 * telemetria resta disattivata (solo un warning su stderr: non e' un
 * errore fatale per il controllore). */
int gl_telemetry_init(void);

/* Registra un nuovo task e ritorna il suo indice di slot (>=0), oppure
 * -1 se la telemetria e' disattivata o gli slot sono esauriti. */
int gl_telemetry_register(const char *name, int prio, long period_ns);

/* Store atomico dello stato corrente. slot < 0 e' un no-op. */
void gl_telemetry_set_state(int slot, gl_task_state_t state);

void gl_telemetry_bump_activation(int slot);
void gl_telemetry_bump_deadline_miss(int slot);

/* Segna tutti gli slot STOPPED e rimuove il segmento (shm_unlink). I
 * consumer gia' collegati (mmap esistente) continuano a leggere l'ultimo
 * stato finche' non escono: shm_unlink toglie solo il nome, non la
 * mappatura di chi e' gia' agganciato (semantica POSIX standard). */
void gl_telemetry_close(void);

#endif /* GREENLIGHT_TELEMETRY_H */
