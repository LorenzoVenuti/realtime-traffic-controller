/* Gateway-owned sensor state, copied under a mutex requesting PI.
 * Publication age and conservative sample age have distinct timestamps.
 * PI does not itself establish a blocking or worst-case response-time bound.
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
    double lane_pos;   /* m dall'inizio della corsia corrente (per l'ETA, M3) */
    double lane_len;   /* lunghezza reale della corsia corrente (m); 0 se ignota */
} gl_emerg_info_t;

typedef struct {
    bool     valid;        /* false finche' il gateway non pubblica il primo */
    uint64_t seq;          /* contatore di pubblicazioni */
    double   sim_time;     /* tempo simulato (s) */
    uint64_t sample_wall_ns; /* Conservative start of the SIMSTEP/sensing cycle. */
    uint64_t publish_wall_ns; /* CLOCK_MONOTONIC at publication */

    /* code (veicoli in jam) per (TL, direzione); direzioni assenti = 0 */
    int      queue_len[GL_NUM_INTERSECTIONS][GL_DIR_COUNT];

    /* fase corrente del programma attivo per ogni TL; -1 se non letta */
    int      tl_phase[GL_NUM_INTERSECTIONS];

    /* true se l'ultima lettura di quel TL/detector e' fallita: i
     * consumatori devono ignorare i dati di quell'incrocio */
    bool     tl_stale[GL_NUM_INTERSECTIONS];

    /* veicoli di emergenza attivi nella rete */
    int             n_emerg;
    gl_emerg_info_t emerg[GL_MAX_EMERG];
} gl_snapshot_t;

/* Inizializza il modulo (mutex PI). 0 su successo. */
int  gl_snapshot_init(void);

/* Pubblica un nuovo snapshot (solo gateway). */
void gl_snapshot_publish(const gl_snapshot_t *s);

/* Copia l'ultimo snapshot pubblicato in *out. */
void gl_snapshot_read(gl_snapshot_t *out);

/* Return the wall-clock age of a valid snapshot, or UINT64_MAX if none. */
uint64_t gl_snapshot_age_ns(const gl_snapshot_t *s);
uint64_t gl_snapshot_sample_age_ns(const gl_snapshot_t *s);

#endif /* GREENLIGHT_SNAPSHOT_H */
