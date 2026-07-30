/*
 * gateway.c — implementation of the TraCI gateway task.
 */

#include "gateway.h"
#include "cmdq.h"
#include "common.h"
#include "rt_task.h"
#include "snapshot.h"
#include "telemetry.h"
#include "tl_config.h"
#include "watchdog.h"

#include <stdio.h>
#include <string.h>

static gl_traci_t *G_traci    = NULL;
static double      G_sim_end  = 0.0;
static double      G_next_sim = 0.0;

/* ============================================================
 *   Metadata of the subscribed detectors, used to map an incoming
 *   subscription notification back to (intersection, direction)
 * ============================================================ */

#define MAX_DETECTORS  64

typedef struct {
    char           id[TRACI_MAX_ID_LEN];
    int            tl_idx;
    gl_direction_t dir;
} det_meta_t;

static det_meta_t G_det_meta[MAX_DETECTORS];
static int        G_det_count = 0;
static int        G_det_expected[GL_NUM_INTERSECTIONS];  /* detectors expected per intersection */

/* ============================================================
 *   Cache of lane_id -> real length (m)
 *
 *   The drivable length of a lane is shorter than the node-to-node distance,
 *   because netconvert shortens it for the intersection geometry, so it has to
 *   be read from the simulator rather than derived from the network layout.
 *   The lanes are few and fixed, so one query each, cached forever. Used by the
 *   emergency handler's arrival estimate. */
#define MAX_LANE_CACHE  32

typedef struct {
    char   lane_id[TRACI_MAX_ID_LEN];
    double length;
    bool   used;
} lane_len_entry_t;

static lane_len_entry_t G_lane_cache[MAX_LANE_CACHE];

static double lane_length_cached(const char *lane_id)
{
    if (!lane_id || !lane_id[0]) return 0.0;
    int free_slot = -1;
    for (int i = 0; i < MAX_LANE_CACHE; ++i) {
        if (G_lane_cache[i].used) {
            if (strcmp(G_lane_cache[i].lane_id, lane_id) == 0)
                return G_lane_cache[i].length;
        } else if (free_slot < 0) {
            free_slot = i;
        }
    }
    /* miss: ask the simulator once and remember the answer */
    double len = 0.0;
    if (traci_get_lane_length(G_traci, lane_id, &len) != 0 || len <= 0.0)
        return 0.0;   /* 0 means "unknown"; the emergency handler falls back */
    if (free_slot >= 0) {
        snprintf(G_lane_cache[free_slot].lane_id, sizeof G_lane_cache[free_slot].lane_id,
                 "%s", lane_id);
        G_lane_cache[free_slot].length = len;
        G_lane_cache[free_slot].used   = true;
    }
    return len;
}

/* ============================================================
 *   Cache of veh_id -> vehicle class, with mark-and-sweep eviction
 * ============================================================ */

#define VCLASS_CACHE_CAP     256
#define VCLASS_SWEEP_PERIOD  100   /* sweep every N simulation steps */

typedef struct {
    char veh_id[TRACI_MAX_ID_LEN];
    char vclass[TRACI_MAX_ID_LEN];
    bool used;
    bool seen;   /* set on every cycle in which the vehicle is still present */
} vclass_entry_t;

static vclass_entry_t G_cache[VCLASS_CACHE_CAP];
static int            G_sweep_countdown = VCLASS_SWEEP_PERIOD;

static int cache_lookup(const char *veh_id, char *out, size_t out_size)
{
    for (int i = 0; i < VCLASS_CACHE_CAP; ++i) {
        if (G_cache[i].used && strcmp(G_cache[i].veh_id, veh_id) == 0) {
            G_cache[i].seen = true;
            snprintf(out, out_size, "%s", G_cache[i].vclass);
            return 1;
        }
    }
    return 0;
}

static void cache_store(const char *veh_id, const char *vclass)
{
    int slot = -1;
    for (int i = 0; i < VCLASS_CACHE_CAP; ++i) {
        if (!G_cache[i].used) { slot = i; break; }
    }
    if (slot < 0) return;   /* full: this vehicle gets reclassified after the sweep */
    /* The explicit precision is not redundant. Without it gcc's
     * -Wformat-truncation cannot statically prove that veh_id is already bounded
     * by TRACI_MAX_ID_LEN — it always is at runtime, coming from an
     * ids[][TRACI_MAX_ID_LEN] array, but the parameter is a plain const char *
     * and loses that information. A toolchain warning rather than a bug, worth
     * silencing correctly instead of ignoring. */
    snprintf(G_cache[slot].veh_id, sizeof G_cache[slot].veh_id, "%.*s",
             (int)sizeof G_cache[slot].veh_id - 1, veh_id);
    snprintf(G_cache[slot].vclass, sizeof G_cache[slot].vclass, "%s", vclass);
    G_cache[slot].used = true;
    G_cache[slot].seen = true;
}

static void cache_sweep_tick(void)
{
    if (--G_sweep_countdown > 0) return;
    G_sweep_countdown = VCLASS_SWEEP_PERIOD;
    for (int i = 0; i < VCLASS_CACHE_CAP; ++i) {
        if (G_cache[i].used && !G_cache[i].seen)
            G_cache[i].used = false;         /* vehicle has left the network */
        G_cache[i].seen = false;
    }
}

/* ============================================================
 *   Command execution
 * ============================================================ */

static void exec_command(const gl_cmd_t *c)
{
    if (c->tl_idx < 0 || c->tl_idx >= GL_NUM_INTERSECTIONS) return;
    const char *tl = GL_TL_IDS[c->tl_idx];

    /* Failsafe latch. Once it is set the gateway refuses every command that is
     * not itself a failsafe, no matter who queued it. Without this, a command
     * pushed just before the latch — already in the queue, entirely legitimate
     * when it was created — would overwrite the all-red state a moment after
     * the system decided it was unsafe to run. See watchdog.h. */
    if (c->type != GL_CMD_FAILSAFE && gl_watchdog_failsafe_active())
        return;

    switch (c->type) {
    case GL_CMD_SET_PHASE:
        if (traci_set_tl_phase(G_traci, tl, c->phase) < 0)
            fprintf(stderr, "[gateway] WARN: SET_PHASE %s->%d failed\n",
                    tl, c->phase);
        break;
    case GL_CMD_SET_PROGRAM:
        if (traci_set_tl_program(G_traci, tl, c->program) < 0)
            fprintf(stderr, "[gateway] WARN: SET_PROGRAM %s->%s failed\n",
                    tl, c->program);
        break;
    case GL_CMD_FAILSAFE: {
        /* All red, written as an explicit state string rather than by
         * switching to a dedicated program: it keeps the failsafe working on any
         * scenario, including one that never defined such a program. Length must
         * match that intersection's link count — 12 or 20 here. */
        char red[32];
        int  n = gl_tl_num_links(c->tl_idx);
        if (n <= 0 || n >= (int)sizeof red) break;
        memset(red, 'r', (size_t)n);
        red[n] = '\0';
        if (traci_set_tl_state(G_traci, tl, red) < 0)
            fprintf(stderr, "[gateway] WARN: FAILSAFE %s failed\n", tl);
        break;
    }
    }
}

/* ============================================================
 *   Step + sensing
 * ============================================================ */

static int step_and_sense(gl_snapshot_t *snap)
{
    G_next_sim += GL_SIM_STEP_LENGTH_S;

    static traci_sub_int_t subs[TRACI_MAX_SUB_RESULTS];
    int n_subs = 0;
    if (traci_simulation_step_ex(G_traci, G_next_sim, subs, TRACI_MAX_SUB_RESULTS,
                                 &n_subs) < 0) {
        fprintf(stderr, "[gateway] SIMSTEP failed (t=%.1f)\n", G_next_sim);
        return -1;
    }
    snap->sim_time = G_next_sim;

    /* --- dispatch the subscription notifications (light phases and detector
     * queues) that arrived in the SAME roundtrip as the step --- */
    bool tl_seen[GL_NUM_INTERSECTIONS] = { 0 };
    int  det_got[GL_NUM_INTERSECTIONS] = { 0 };
    for (int i = 0; i < GL_NUM_INTERSECTIONS; ++i)
        for (int d = 0; d < GL_DIR_COUNT; ++d)
            snap->queue_len[i][d] = 0;

    for (int k = 0; k < n_subs; ++k) {
        const traci_sub_int_t *s = &subs[k];
        if (s->domain == TRACI_DOMAIN_TL) {
            for (int i = 0; i < GL_NUM_INTERSECTIONS; ++i) {
                if (strcmp(GL_TL_IDS[i], s->object_id) == 0) {
                    snap->tl_phase[i] = s->value;
                    tl_seen[i] = true;
                    break;
                }
            }
        } else if (s->domain == TRACI_DOMAIN_LANEAREA) {
            for (int m = 0; m < G_det_count; ++m) {
                if (strcmp(G_det_meta[m].id, s->object_id) == 0) {
                    snap->queue_len[G_det_meta[m].tl_idx][G_det_meta[m].dir] += s->value;
                    det_got[G_det_meta[m].tl_idx]++;
                    break;
                }
            }
        }
    }
    for (int i = 0; i < GL_NUM_INTERSECTIONS; ++i)
        snap->tl_stale[i] = !tl_seen[i] || (det_got[i] < G_det_expected[i]);

    /* --- emergency vehicles --- */
    static char ids[TRACI_MAX_IDS][TRACI_MAX_ID_LEN];
    int n = 0;
    snap->n_emerg = 0;
    if (traci_get_vehicle_ids(G_traci, ids, &n) == 0) {
        for (int i = 0; i < n && snap->n_emerg < GL_MAX_EMERG; ++i) {
            char vclass[TRACI_MAX_ID_LEN];
            if (!cache_lookup(ids[i], vclass, sizeof vclass)) {
                char vtype[TRACI_MAX_ID_LEN];
                if (traci_get_vehicle_type(G_traci, ids[i], vtype, sizeof vtype) != 0)
                    continue;
                if (traci_get_vtype_class(G_traci, vtype, vclass, sizeof vclass) != 0)
                    continue;
                cache_store(ids[i], vclass);
            }
            if (strcmp(vclass, "emergency") != 0) continue;

            gl_emerg_info_t *e = &snap->emerg[snap->n_emerg];
            snprintf(e->id, sizeof e->id, "%.*s", (int)sizeof e->id - 1, ids[i]);
            e->road[0]  = '\0';
            e->speed    = 0.0;
            e->lane_pos = 0.0;
            e->lane_len = 0.0;
            (void)traci_get_vehicle_road   (G_traci, ids[i], e->road, sizeof e->road);
            (void)traci_get_vehicle_speed  (G_traci, ids[i], &e->speed);
            (void)traci_get_vehicle_lanepos(G_traci, ids[i], &e->lane_pos);
            char lane[TRACI_MAX_ID_LEN];
            if (traci_get_vehicle_lane(G_traci, ids[i], lane, sizeof lane) == 0)
                e->lane_len = lane_length_cached(lane);
            snap->n_emerg++;
        }
    }
    cache_sweep_tick();
    return 0;
}

/* ============================================================
 *   API
 * ============================================================ */

int gl_gateway_init(gl_traci_t *traci, double sim_end_s)
{
    G_traci   = traci;
    G_sim_end = sim_end_s;
    G_next_sim = 0.0;
    memset(G_cache, 0, sizeof G_cache);
    memset(G_det_expected, 0, sizeof G_det_expected);
    G_det_count = 0;

    /* Activate the neutral program on every light (see gateway.h) and subscribe
     * to phases and detectors: from here on their values ride along with each
     * step response, at no additional roundtrip. */
    for (int i = 0; i < GL_NUM_INTERSECTIONS; ++i) {
        if (traci_set_tl_program(G_traci, GL_TL_IDS[i], GL_PROG_STATIC) < 0) {
            fprintf(stderr, "[gateway] init: SET_PROGRAM %s->%s failed\n",
                    GL_TL_IDS[i], GL_PROG_STATIC);
            return -1;
        }
        if (traci_subscribe_tl_phase(G_traci, GL_TL_IDS[i]) < 0) {
            fprintf(stderr, "[gateway] init: phase subscribe failed for %s\n", GL_TL_IDS[i]);
            return -1;
        }

        const gl_tl_config_t *cfg = gl_tl_cfg(i);
        for (int d = 0; d < GL_DIR_COUNT; ++d) {
            if (!cfg->dir_present[d]) continue;
            for (int lane = 0; lane < 2; ++lane) {
                if (G_det_count >= MAX_DETECTORS) {
                    fprintf(stderr, "[gateway] init: MAX_DETECTORS exceeded\n");
                    return -1;
                }
                det_meta_t *m = &G_det_meta[G_det_count];
                snprintf(m->id, sizeof m->id, "det_%s_%s_%d",
                         GL_TL_IDS[i], GL_DIR_NAMES[d], lane);
                m->tl_idx = i;
                m->dir    = (gl_direction_t)d;
                if (traci_subscribe_lanearea_jam(G_traci, m->id) < 0) {
                    fprintf(stderr, "[gateway] init: detector subscribe failed for %s\n", m->id);
                    return -1;
                }
                G_det_count++;
                G_det_expected[i]++;
            }
        }
    }
    fprintf(stderr, "[gateway] init: program %s active on %d intersections; "
                    "subscribed %d phases + %d detectors\n",
            GL_PROG_STATIC, GL_NUM_INTERSECTIONS, GL_NUM_INTERSECTIONS, G_det_count);
    return 0;
}

void *gl_gateway_task(void *arg)
{
    gl_rt_task_t *self = arg;
    gl_rt_task_start(self);

    gl_snapshot_t snap;
    memset(&snap, 0, sizeof snap);
    unsigned tick = 0;

    while (!gl_rt_should_stop()) {

        /* 1) actuation: drain the command queue in priority order. The
         * telemetry state changes here so the dashboard shows which of its two
         * jobs the gateway is doing at any instant. */
        gl_telemetry_set_state(self->telemetry_slot, GL_TASK_STATE_GW_CMDQ);
        gl_cmd_t cmd;
        while (gl_cmdq_pop(&cmd) == 0)
            exec_command(&cmd);

        /* 2) step and sense every second activation (100 ms nominal) */
        if (++tick % 2 == 0) {
            gl_telemetry_set_state(self->telemetry_slot, GL_TASK_STATE_GW_SIMSTEP);
            if (step_and_sense(&snap) < 0) {
                gl_rt_request_stop();
                break;
            }
            gl_snapshot_publish(&snap);

            if (G_sim_end > 0.0 && snap.sim_time >= G_sim_end) {
                fprintf(stderr, "[gateway] reached sim-end (%.1fs), stopping.\n",
                        G_sim_end);
                gl_rt_request_stop();
                break;
            }
        }

        gl_rt_task_sleep_until_next_period(self);
    }
    return NULL;
}
