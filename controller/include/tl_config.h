/* Fixed four-intersection Test_1 topology and one west-to-east emergency route.
 * States must match the packaged signal-program XML. No scenario parser or
 * eight-intersection expansion is implemented by this module.
 */

#ifndef GREENLIGHT_TL_CONFIG_H
#define GREENLIGHT_TL_CONFIG_H

#include "common.h"

/* Programmi semaforici definiti in tllogic_static.add.xml */
#define GL_PROG_STATIC     "static_rt"
#define GL_PROG_EMERGENCY  "emergency_we"

/* Fasi del programma static_rt:
 *   0 = green "alfa", 1 = yellow alfa, 2 = green "beta", 3 = yellow beta.
 * Per ogni TL: quali direzioni sono servite dalle due fasi green e quali
 * direzioni hanno detector. */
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

/* Numero di link (caratteri dello stato RYG) del programma del TL, vedi
 * tllogic_static.add.xml. Serve per costruire una stringa "tutto rosso"
 * di lunghezza corretta (watchdog/failsafe, M3). 0 se tl_idx invalido. */
int gl_tl_num_links(int tl_idx);

/* Expected RYG state after selecting the emergency program. */
const char *gl_tl_emergency_state(int tl_idx);
/* Phase zero of the configured static program, used for safe restoration. */
const char *gl_tl_static_state(int tl_idx);
bool gl_emergency_edge_supported(const char *edge);

/* Mappa edge -> indice del TL da prelazionare quando il veicolo di
 * emergenza si trova su quell'edge; -1 se nessuno. */
int gl_edge_to_tl_idx(const char *edge);

#endif /* GREENLIGHT_TL_CONFIG_H */
