/*
 * tl_config.h — scenario topology: intersections, phases, emergency route.
 *
 * The configuration is compiled in for the test1_4 scenario. Reading it from a
 * scenario file would be the next step, and this API is shaped so that change
 * stays behind it: nothing outside this module knows how many intersections
 * there are or which directions each one serves.
 */

#ifndef GREENLIGHT_TL_CONFIG_H
#define GREENLIGHT_TL_CONFIG_H

#include "common.h"

/* Traffic light programs defined in tllogic_static.add.xml */
#define GL_PROG_STATIC     "static_rt"
#define GL_PROG_EMERGENCY  "emergency_we"

/* Phases of the static_rt program:
 *   0 = first green, 1 = its yellow, 2 = second green, 3 = its yellow.
 * For each intersection: which directions the two green phases serve, and which
 * directions have detectors at all. */
typedef struct {
    bool           dir_present[GL_DIR_COUNT];
    gl_direction_t dirs_phase0[GL_DIR_COUNT];
    int            n_dirs_phase0;
    gl_direction_t dirs_phase2[GL_DIR_COUNT];
    int            n_dirs_phase2;
} gl_tl_config_t;

extern const char *const GL_TL_IDS[GL_NUM_INTERSECTIONS];
extern const char *const GL_DIR_NAMES[GL_DIR_COUNT];

const gl_tl_config_t *gl_tl_cfg(int tl_idx);

/* Number of links (characters in the state string) of that intersection's
 * program — see tllogic_static.add.xml. Needed to build an all-red string of the
 * correct length for the failsafe. 0 if tl_idx is invalid. */
int gl_tl_num_links(int tl_idx);

/* Maps an edge to the index of the intersection to preempt while the emergency
 * vehicle is on it; -1 if none. */
int gl_edge_to_tl_idx(const char *edge);

#endif /* GREENLIGHT_TL_CONFIG_H */
