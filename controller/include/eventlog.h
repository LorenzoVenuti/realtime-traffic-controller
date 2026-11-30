/*
 * eventlog.h — buffer RAM per eventi discreti (rilevazione/preemption
 * emergenza, failsafe...), flush su CSV a fine run (ROADMAP_DEV.md S3.2).
 *
 * Stesso principio di logbuf.h: nessun I/O nel path RT, solo a fine run.
 */

#ifndef GREENLIGHT_EVENTLOG_H
#define GREENLIGHT_EVENTLOG_H

/* Accoda un evento con tempo simulato e wall-clock (CLOCK_MONOTONIC,
 * catturato internamente). 'fmt' e' uno printf-style, troncato se supera
 * la lunghezza del record. */
void gl_eventlog_push(double sim_time_s, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));

int gl_eventlog_flush_csv(const char *path);

typedef enum { GL_EV_DETECT, GL_EV_CLEAR, GL_EV_ZONE, GL_EV_PREEMPT,
               GL_EV_RESTORE } gl_emergency_event_t;
void gl_eventlog_emergency(double sim_time, gl_emergency_event_t kind,
                          int target, unsigned long long command,
                          const char *vehicle, const char *road, double distance);

#endif /* GREENLIGHT_EVENTLOG_H */
