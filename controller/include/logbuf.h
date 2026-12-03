/* Fixed-memory job evidence, flushed after thread joins. Record completion is
 * sampled after record preparation; the final commit/counter tail is excluded.
 * Exhaustion makes the final evidence flush fail instead of reporting success.
 */

#ifndef GREENLIGHT_LOGBUF_H
#define GREENLIGHT_LOGBUF_H

#include <stdint.h>
#include <stddef.h>

/* Reserve a record; return SIZE_MAX when full. */
size_t gl_logbuf_push(const char *task_name, unsigned long job_seq,
                    uint64_t release_ns, uint64_t start_ns, uint64_t end_ns,
                    int miss, uint64_t cpu_ns, uint64_t simstep_roundtrip_ns,
                    uint64_t resynced_releases, uint64_t snapshot_age_ns);

/* Flush after joins. Creates the immediate parent; return nonzero on loss/I/O error. */
int gl_logbuf_flush_csv(const char *path);

/* Commit completion after preparing the record; SIZE_MAX denotes overflow. */
void gl_logbuf_complete(size_t index, uint64_t end_ns, int miss, uint64_t cpu_ns,
                        uint64_t resynced_releases, uint64_t sample_age_ns, uint64_t cancelled_releases);

/* Store activation evidence before sampling job completion. Old CSV columns
 * remain in their original order; new fields are appended for compatibility. */
void gl_logbuf_activation(size_t index, uint64_t sleep_enter_ns,
                          uint64_t previous_end_ns, uint64_t period_ns,
                          uint64_t deadline_ns);

#endif /* GREENLIGHT_LOGBUF_H */
