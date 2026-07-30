/*
 * eventlog.h — in-RAM buffer of discrete events (emergency detection and
 * preemption, failsafe activations), flushed to CSV at the end of a run.
 *
 * Same principle as logbuf.h: no I/O on the real-time path, ever.
 *
 * Two clocks per event, on purpose. Simulated time is what the traffic
 * behaviour means something in; wall-clock time is what the timing behaviour
 * means something in. Keeping only one makes half the questions unanswerable
 * after the run.
 */

#ifndef GREENLIGHT_EVENTLOG_H
#define GREENLIGHT_EVENTLOG_H

/* Append an event with the simulated time and the wall clock, the latter
 * captured internally from CLOCK_MONOTONIC. 'fmt' is printf-style, truncated if
 * it exceeds the record length. */
void gl_eventlog_push(double sim_time_s, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));

int gl_eventlog_flush_csv(const char *path);

#endif /* GREENLIGHT_EVENTLOG_H */
