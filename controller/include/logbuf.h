/*
 * logbuf.h — in-RAM buffer of per-job records (release, start, end, miss),
 * flushed to CSV at the end of a run.
 *
 * Design: a static array, with each writer claiming an index through
 * atomic_fetch_add and writing only into the slot it won. No lock, no critical
 * section, O(1) and non-blocking on the real-time path.
 *
 * Nothing is written to disk while the run is in progress. Disk I/O inside a
 * periodic task would put an unbounded, unmodellable delay in the path being
 * measured — the instrument would be producing the numbers it reports.
 */

#ifndef GREENLIGHT_LOGBUF_H
#define GREENLIGHT_LOGBUF_H

#include <stdint.h>

/* Append a completed job record. Silently dropped, with a single warning, once
 * the buffer is exhausted: it must never block or slow down the caller. */
void gl_logbuf_push(const char *task_name, unsigned long job_seq,
                    uint64_t release_ns, uint64_t start_ns, uint64_t end_ns,
                    int miss);

/* Write every accumulated record to a CSV, header included, creating the parent
 * directory if needed. Returns 0 on success. */
int gl_logbuf_flush_csv(const char *path);

#endif /* GREENLIGHT_LOGBUF_H */
