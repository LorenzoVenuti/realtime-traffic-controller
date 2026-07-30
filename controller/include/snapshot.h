/*
 * snapshot.h — the world state published by the TraCI gateway.
 *
 * One writer: the gateway task. The consumers — planner, emergency handler,
 * watchdog — read BY COPY, so the critical section is a memcpy of a fixed-size
 * struct. That is the whole point: the blocking term in the response-time
 * analysis stays small, constant and measurable, instead of depending on how
 * long some task holds the data while it thinks.
 *
 * The internal mutex uses priority inheritance, bounding the inversion that
 * remains.
 */

#ifndef GREENLIGHT_SNAPSHOT_H
#define GREENLIGHT_SNAPSHOT_H

#include "common.h"
#include "traci.h"

#include <stdint.h>

typedef struct {
    char   id[TRACI_MAX_ID_LEN];
    char   road[TRACI_MAX_ID_LEN];
    double speed;
    double lane_pos;   /* metres from the start of the current lane, for the ETA */
    double lane_len;   /* real length of the current lane (m); 0 if unknown */
} gl_emerg_info_t;

typedef struct {
    bool     valid;        /* false until the gateway publishes the first one */
    uint64_t seq;          /* publication counter */
    double   sim_time;     /* simulated time (s) */

    /* Queue length (jammed vehicles) per intersection and direction; absent
     * directions stay 0. */
    int      queue_len[GL_NUM_INTERSECTIONS][GL_DIR_COUNT];

    /* Current phase of the active program per intersection; -1 if not read. */
    int      tl_phase[GL_NUM_INTERSECTIONS];

    /* True if the last read for that intersection failed. Consumers must ignore
     * its data rather than act on values they know are stale — a controller
     * confidently acting on a reading it failed to take is worse than one that
     * does nothing this cycle. */
    bool     tl_stale[GL_NUM_INTERSECTIONS];

    /* Emergency vehicles currently in the network */
    int             n_emerg;
    gl_emerg_info_t emerg[GL_MAX_EMERG];
} gl_snapshot_t;

/* Initialise the module, with a priority-inheritance mutex. 0 on success. */
int  gl_snapshot_init(void);

/* Publish a new snapshot. Gateway only. */
void gl_snapshot_publish(const gl_snapshot_t *s);

/* Copy the most recently published snapshot into *out. */
void gl_snapshot_read(gl_snapshot_t *out);

#endif /* GREENLIGHT_SNAPSHOT_H */
