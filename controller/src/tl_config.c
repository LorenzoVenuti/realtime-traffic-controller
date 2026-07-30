/*
 * tl_config.c — compiled-in topology of the four-intersection scenario.
 *
 * Every value here mirrors something in scenarios/test1_4: the phase structure
 * comes from tllogic_static.add.xml, the directions from detectors.add.xml, the
 * edge names from the network files. Change one side and this must follow.
 */

#include "tl_config.h"

#include <stddef.h>
#include <string.h>

const char *const GL_TL_IDS[GL_NUM_INTERSECTIONS] = {
    "incrocio1", "incrocio2", "incrocio3", "incrocio4"
};

const char *const GL_DIR_NAMES[GL_DIR_COUNT] = { "W", "E", "N", "S" };

static const gl_tl_config_t G_tl_cfg[GL_NUM_INTERSECTIONS] = {
    /* incrocio1: three approaches W, E, S
     *   phase 0 "GGggrrrrGGGg" -> W + S green
     *   phase 2 "rrrrGGGgGrrr" -> E green */
    [0] = {
        .dir_present  = { [GL_DIR_W]=true, [GL_DIR_E]=true, [GL_DIR_S]=true },
        .dirs_phase0  = { GL_DIR_W, GL_DIR_S }, .n_dirs_phase0 = 2,
        .dirs_phase2  = { GL_DIR_E },           .n_dirs_phase2 = 1,
    },
    /* incrocio2: three approaches W, E, N */
    [1] = {
        .dir_present  = { [GL_DIR_W]=true, [GL_DIR_E]=true, [GL_DIR_N]=true },
        .dirs_phase0  = { GL_DIR_W, GL_DIR_E }, .n_dirs_phase0 = 2,
        .dirs_phase2  = { GL_DIR_N },           .n_dirs_phase2 = 1,
    },
    /* incrocio3: three approaches W, E, S, mirroring incrocio1 */
    [2] = {
        .dir_present  = { [GL_DIR_W]=true, [GL_DIR_E]=true, [GL_DIR_S]=true },
        .dirs_phase0  = { GL_DIR_W, GL_DIR_S }, .n_dirs_phase0 = 2,
        .dirs_phase2  = { GL_DIR_E },           .n_dirs_phase2 = 1,
    },
    /* incrocio4: four approaches N, E, W, S */
    [3] = {
        .dir_present  = { [GL_DIR_W]=true, [GL_DIR_E]=true, [GL_DIR_N]=true, [GL_DIR_S]=true },
        .dirs_phase0  = { GL_DIR_N, GL_DIR_S }, .n_dirs_phase0 = 2,
        .dirs_phase2  = { GL_DIR_E, GL_DIR_W }, .n_dirs_phase2 = 2,
    },
};

const gl_tl_config_t *gl_tl_cfg(int tl_idx)
{
    if (tl_idx < 0 || tl_idx >= GL_NUM_INTERSECTIONS) return NULL;
    return &G_tl_cfg[tl_idx];
}

/* Links per intersection (characters in the state string), from
 * tllogic_static.add.xml: 12 for the first three, 20 for the fourth. */
static const int G_tl_num_links[GL_NUM_INTERSECTIONS] = { 12, 12, 12, 20 };

int gl_tl_num_links(int tl_idx)
{
    if (tl_idx < 0 || tl_idx >= GL_NUM_INTERSECTIONS) return 0;
    return G_tl_num_links[tl_idx];
}

typedef struct {
    const char *edge;
    int         tl_idx;
} edge_to_tl_t;

/* The west-east emergency route. Edge lengths are deliberately NOT here: the
 * real lane length is read from the simulator at runtime, because the 80 m
 * node-to-node distance overestimates the drivable lane, which netconvert
 * shortens to make room for the intersection geometry. Hard-coding 80 m would
 * make every remaining-distance calculation optimistic by a few metres — in the
 * direction that delays a preemption. See gateway.c and snapshot.lane_len. */
static const edge_to_tl_t G_emergency_route[] = {
    { "entry_west_1_to_incrocio1", 0  },
    { "incrocio1_to_incrocio2",    1  },
    { "incrocio2_to_incrocio3",    2  },
    { "incrocio3_to_entry_east_3", -1 },
    { NULL, -1 }
};

int gl_edge_to_tl_idx(const char *edge)
{
    if (!edge || !edge[0]) return -1;
    for (int i = 0; G_emergency_route[i].edge != NULL; ++i) {
        if (strcmp(G_emergency_route[i].edge, edge) == 0)
            return G_emergency_route[i].tl_idx;
    }
    return -1;
}
