/*
 * tl_config.c — Topologia hardcoded di Test_1 (4 incroci).
 *
 * Coerente con tllogic_static.add.xml, detectors.add.xml e
 * incrocio_test1.nod.xml/.edg.xml dello scenario test1_4.
 */

#include "tl_config.h"

#include <stddef.h>
#include <string.h>

const char *const GL_TL_IDS[GL_NUM_INTERSECTIONS] = {
    "incrocio1", "incrocio2", "incrocio3", "incrocio4"
};

const char *const GL_DIR_NAMES[GL_DIR_COUNT] = { "W", "E", "N", "S" };

static const gl_tl_config_t G_tl_cfg[GL_NUM_INTERSECTIONS] = {
    /* Junction 1: phase 0 serves west/east; phase 2 serves south.
     * An always-green right turn does not define the main queue group. */
    [0] = {
        .dir_present  = { [GL_DIR_W]=true, [GL_DIR_E]=true, [GL_DIR_S]=true },
        .dirs_phase0  = { GL_DIR_W, GL_DIR_E }, .n_dirs_phase0 = 2,
        .dirs_phase2  = { GL_DIR_S },           .n_dirs_phase2 = 1,
    },
    /* incrocio2: 3 bracci W, E, N */
    [1] = {
        .dir_present  = { [GL_DIR_W]=true, [GL_DIR_E]=true, [GL_DIR_N]=true },
        .dirs_phase0  = { GL_DIR_W, GL_DIR_E }, .n_dirs_phase0 = 2,
        .dirs_phase2  = { GL_DIR_N },           .n_dirs_phase2 = 1,
    },
    /* Junction 3 uses the same main service groups as junction 1. */
    [2] = {
        .dir_present  = { [GL_DIR_W]=true, [GL_DIR_E]=true, [GL_DIR_S]=true },
        .dirs_phase0  = { GL_DIR_W, GL_DIR_E }, .n_dirs_phase0 = 2,
        .dirs_phase2  = { GL_DIR_S },           .n_dirs_phase2 = 1,
    },
    /* incrocio4: 4 bracci N, E, W, S */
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

/* Numero di link (caratteri di stato RYG) per TL, da tllogic_static.add.xml
 * (vedi commento in testa a quel file: incrocio1/2/3=12, incrocio4=20). */
static const int G_tl_num_links[GL_NUM_INTERSECTIONS] = { 12, 12, 12, 20 };

int gl_tl_num_links(int tl_idx)
{
    if (tl_idx < 0 || tl_idx >= GL_NUM_INTERSECTIONS) return 0;
    return G_tl_num_links[tl_idx];
}

const char *gl_tl_emergency_state(int tl_idx)
{
    static const char *const states[GL_NUM_INTERSECTIONS] = {
        "GGggrrrrGGGg", "rrrrrrrrGGGG", "GGggrrrrGGGg",
        "rrrrrGGGggrrrrrGGGgg"
    };
    return tl_idx >= 0 && tl_idx < GL_NUM_INTERSECTIONS ? states[tl_idx] : NULL;
}

typedef struct {
    const char *edge;
    int         tl_idx;
} edge_to_tl_t;

/* Rotta del veicolo di emergenza W->E. La lunghezza degli edge NON e' qui:
 * la lunghezza reale della corsia va letta da SUMO a runtime (la distanza
 * nodo-nodo di 80m sovrastima la corsia drivabile, che netconvert accorcia
 * per la geometria dell'incrocio). Vedi gateway.c / snapshot.lane_len. */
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

const char *gl_tl_static_state(int tl_idx)
{
    static const char *const states[GL_NUM_INTERSECTIONS]={
        "GGggrrrrGGGg", "rrrrGGGgGGgg", "GGggrrrrGGGg", "GGGggrrrrrGGGggrrrrr"
    };
    return tl_idx>=0 && tl_idx<GL_NUM_INTERSECTIONS ? states[tl_idx] : NULL;
}
bool gl_emergency_edge_supported(const char *edge)
{
    if(!edge || !edge[0]) return false;
    if(edge[0]==':') return true;
    for(size_t i=0;G_emergency_route[i].edge;++i)
        if(strcmp(edge,G_emergency_route[i].edge)==0) return true;
    return false;
}
