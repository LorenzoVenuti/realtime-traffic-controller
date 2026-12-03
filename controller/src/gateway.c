/*
 * gateway.c — implementazione del task gateway TraCI.
 */

#include "gateway.h"
#include "emergency.h"
#include "cmdq.h"
#include "common.h"
#include "rt_task.h"
#include "measurement.h"
#include "snapshot.h"
#include "signal_transition.h"
#include "telemetry.h"
#include "tl_config.h"
#include "watchdog.h"

#include <stdio.h>
#include <math.h>
#include <string.h>

static gl_traci_t *G_traci    = NULL;
static double      G_sim_end  = 0.0;
static double      G_next_sim = 0.0;
static bool G_diagnose_io;
void gl_gateway_diagnose_io(bool enabled) { G_diagnose_io = enabled; }
static bool G_emergency_program[GL_NUM_INTERSECTIONS];
static int G_phase[GL_NUM_INTERSECTIONS];
static uint64_t G_control_generation[GL_NUM_INTERSECTIONS];
typedef struct {
    bool active;
    bool first_state;
    gl_cmd_t command;
    gl_signal_transition_t signal;
} active_transition_t;
static active_transition_t G_transitions[GL_NUM_INTERSECTIONS];
static bool G_in_checkpoint;
static void gateway_checkpoint(void);

/* ============================================================
 *   Metadati dei detector sottoscritti (per rimappare le notifiche
 *   di subscription su (tl_idx, direzione))
 * ============================================================ */

#define MAX_DETECTORS  64

typedef struct {
    char           id[TRACI_MAX_ID_LEN];
    int            tl_idx;
    gl_direction_t dir;
} det_meta_t;

static det_meta_t G_det_meta[MAX_DETECTORS];
static int        G_det_count = 0;
static int        G_det_expected[GL_NUM_INTERSECTIONS];  /* detector attesi per TL */

/* ============================================================
 *   Cache lane_id -> lunghezza reale (m)
 *
 *   La lunghezza drivabile di una corsia e' piu' corta della distanza
 *   nodo-nodo (netconvert accorcia per la geometria dell'incrocio),
 *   quindi va letta da SUMO, non dedotta dai nodi. Le lane sono poche e
 *   fisse: cache statica, query TraCI una sola volta per lane. Serve
 *   all'ETA dell'emergenza v2 (emergency.c). */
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
    /* miss: interroga SUMO una volta e memorizza */
    double len = 0.0;
    if (traci_get_lane_length(G_traci, lane_id, &len) != 0 || len <= 0.0)
        return 0.0;   /* Unknown lane length is a fault, not an ETA fallback. */
    if (free_slot >= 0) {
        snprintf(G_lane_cache[free_slot].lane_id, sizeof G_lane_cache[free_slot].lane_id,
                 "%s", lane_id);
        G_lane_cache[free_slot].length = len;
        G_lane_cache[free_slot].used   = true;
    }
    return len;
}

/* ============================================================
 *   Cache veh_id -> vClass con eviction mark & sweep
 * ============================================================ */

#define VCLASS_CACHE_CAP     256
#define VCLASS_SWEEP_PERIOD  100   /* sweep ogni N step di simulazione */

typedef struct {
    char veh_id[TRACI_MAX_ID_LEN];
    char vclass[TRACI_MAX_ID_LEN];
    bool used;
    bool seen;   /* marcato a ogni ciclo in cui il veicolo e' in rete */
} vclass_entry_t;

static vclass_entry_t G_cache[VCLASS_CACHE_CAP];
static int            G_sweep_countdown = VCLASS_SWEEP_PERIOD;

#define VTYPE_CACHE_CAP 32
typedef struct {
    char vtype[TRACI_MAX_ID_LEN];
    char vclass[TRACI_MAX_ID_LEN];
    bool used;
} vtype_entry_t;
static vtype_entry_t G_vtype_cache[VTYPE_CACHE_CAP];

static int vtype_lookup(const char *vtype, char *out, size_t out_size)
{
    for (int i = 0; i < VTYPE_CACHE_CAP; ++i) {
        if (G_vtype_cache[i].used && strcmp(G_vtype_cache[i].vtype, vtype) == 0) {
            snprintf(out, out_size, "%s", G_vtype_cache[i].vclass);
            return 1;
        }
    }
    return 0;
}

static void vtype_store(const char *vtype, const char *vclass)
{
    for (int i = 0; i < VTYPE_CACHE_CAP; ++i) {
        if (!G_vtype_cache[i].used) {
            snprintf(G_vtype_cache[i].vtype, sizeof G_vtype_cache[i].vtype,
                     "%s", vtype);
            snprintf(G_vtype_cache[i].vclass, sizeof G_vtype_cache[i].vclass,
                     "%s", vclass);
            G_vtype_cache[i].used = true;
            return;
        }
    }
}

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
    if (slot < 0) return;   /* piena: il veicolo verra' riclassificato dopo lo sweep */
    /* Precisione esplicita (non solo sizeof come destinazione): senza,
     * gcc -Wformat-truncation non riesce a dimostrare staticamente che
     * "veh_id" sia gia' limitato a TRACI_MAX_ID_LEN (lo e' sempre a
     * runtime, arriva da un array ids[][TRACI_MAX_ID_LEN], ma il tipo
     * del parametro e' un plain "const char *" che perde l'informazione
     * di bound) — solo un warning del toolchain Linux, non un bug, ma
     * va zittito correttamente invece che ignorato. */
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
            G_cache[i].used = false;         /* veicolo uscito dalla rete */
        G_cache[i].seen = false;
    }
}

/* ============================================================
 *   Esecuzione comandi
 * ============================================================ */

static void command_failed(const gl_cmd_t *command, uint64_t ack, const char *status)
{
    gl_measure_command_finished(command->id, ack, 0, G_next_sim, status);
    gl_watchdog_trigger_failsafe(status);
    if (!traci_connected(G_traci)) gl_rt_request_failure();
}

static void end_transition(active_transition_t *transition,const char *reason,bool fault)
{
    gl_cmd_t command=transition->command;
    transition->active=false;
    gl_measure_command_finished(command.id,0,0,G_next_sim,reason);
    gl_cmdq_complete(command.id);
    if(fault) {
        gl_watchdog_trigger_failsafe(reason);
        if(!traci_connected(G_traci)) gl_rt_request_failure();
    }
}

static bool transition_allowed(active_transition_t *transition)
{
    if(gl_watchdog_failsafe_active()) {
        end_transition(transition,"cancelled_by_failsafe",false); return false;
    }
    uint64_t now=gl_measure_now_ns();
    if(!transition->first_state && transition->command.start_deadline_ns &&
       now>transition->command.start_deadline_ns) {
        end_transition(transition,"first_state_deadline_missed",true); return false;
    }
    if(gl_signal_next(&transition->signal,G_next_sim,now)==GL_SIGNAL_EXPIRED) {
        end_transition(transition,"transition_deadline_missed",true); return false;
    }
    return true;
}

static void service_transition(active_transition_t *transition)
{
    if(!transition->active || !transition_allowed(transition)) return;
    gl_signal_step_t step=gl_signal_next(&transition->signal,G_next_sim,gl_measure_now_ns());
    if(step==GL_SIGNAL_EXPIRED) {
        end_transition(transition,"transition_deadline_missed",true); return;
    }
    if(step==GL_SIGNAL_WAIT || step==GL_SIGNAL_DONE) return;
    const gl_cmd_t *command=&transition->command;
    int index=command->tl_idx;
    const char *tl=GL_TL_IDS[index];
    const char *expected=step==GL_SIGNAL_YELLOW ? transition->signal.yellow :
                         step==GL_SIGNAL_RED ? transition->signal.red : transition->signal.target;
    int rc;
    if(step==GL_SIGNAL_FINAL) {
        rc=traci_set_tl_program(G_traci,tl,command->program);
        if(rc>=0 && transition_allowed(transition)) {
            /* SUMO retains the phase index on program switches. No SIMSTEP may
             * intervene before phase zero is explicitly selected. */
            rc=traci_set_tl_phase(G_traci,tl,0);
        }
    } else rc=traci_set_tl_state(G_traci,tl,expected);
    if(!transition->active) return;
    if(rc<0) { end_transition(transition,"transition_write_failed",true); return; }
    ++G_control_generation[index];
    G_phase[index]=-1;
    if(!transition_allowed(transition)) return;
    uint64_t ack=gl_measure_now_ns();
    char actual[GL_SIGNAL_STATE_LEN];
    rc=traci_get_tl_state(G_traci,tl,actual,sizeof actual);
    if(!transition_allowed(transition)) return;
    if(rc<0 || strcmp(actual,expected)) {
        end_transition(transition,"transition_state_not_confirmed",true); return;
    }
    uint64_t observed=gl_measure_now_ns();
    gl_measure_signal_stage(command->id,step==GL_SIGNAL_YELLOW ? "yellow" :
        step==GL_SIGNAL_RED ? "all_red" : "final",ack,observed,G_next_sim,actual);
    if(!transition->first_state) {
        transition->first_state=true;
        if(command->start_deadline_ns && observed>command->start_deadline_ns) {
            end_transition(transition,"first_state_deadline_missed",true); return;
        }
    }
    gl_signal_confirm(&transition->signal,step,G_next_sim);
    if(step!=GL_SIGNAL_FINAL) return;
    if(!transition_allowed(transition)) return;
    char program[GL_CMD_PROGRAM_LEN];
    if(traci_get_tl_program(G_traci,tl,program,sizeof program)<0 || strcmp(program,command->program)) {
        end_transition(transition,"transition_program_not_confirmed",true); return;
    }
    if(!transition_allowed(transition)) return;
    G_emergency_program[index]=strcmp(command->program,GL_PROG_EMERGENCY)==0;
    gl_measure_command_finished(command->id,observed,gl_measure_now_ns(),G_next_sim,
        G_emergency_program[index] ? "state_confirmed" : "program_confirmed");
    transition->active=false;
    gl_cmdq_complete(command->id);
    if(gl_measure_command_result(command->id)!=GL_COMMAND_CONFIRMED)
        gl_watchdog_trigger_failsafe("late final transition confirmation");
}

static void start_transition(const gl_cmd_t *command)
{
    int index=command->tl_idx;
    active_transition_t *transition=&G_transitions[index];
    if(transition->active) { command_failed(command,0,"overlapping_transition"); gl_cmdq_complete(command->id); return; }
    transition->first_state=false;
    transition->command=*command;
    transition->active=true;
    const char *target=strcmp(command->program,GL_PROG_EMERGENCY)==0 ? gl_tl_emergency_state(index) :
        strcmp(command->program,GL_PROG_STATIC)==0 ? gl_tl_static_state(index) : NULL;
    char current[GL_SIGNAL_STATE_LEN];
    if(!target || traci_get_tl_state(G_traci,GL_TL_IDS[index],current,sizeof current)<0 ||
       gl_signal_begin(&transition->signal,current,target,G_next_sim,
                       command->deadline_ns,command->deadline_sim)<0) {
        end_transition(transition,"transition_initial_state_invalid",true); return;
    }
    service_transition(transition);
}

static void exec_command(const gl_cmd_t *command)
{
    int index=command->tl_idx;
    if(index<0 || index>=GL_NUM_INTERSECTIONS) {
        command_failed(command,0,"invalid_target"); gl_cmdq_complete(command->id); return;
    }
    if(command->type!=GL_CMD_FAILSAFE && gl_watchdog_failsafe_active()) {
        gl_measure_command_finished(command->id,0,0,G_next_sim,"blocked_by_failsafe");
        gl_cmdq_complete(command->id); return;
    }
    if(command->type==GL_CMD_SET_PROGRAM) {
        if(command->prio<GL_CMDPRIO_EMERGENCY || !command->deadline_ns || !command->deadline_sim) {
            command_failed(command,0,"uncontracted_program_request"); gl_cmdq_complete(command->id); return;
        }
        if(command->start_deadline_ns && gl_measure_now_ns()>command->start_deadline_ns) {
            command_failed(command,0,"expired_before_dispatch"); gl_cmdq_complete(command->id); return;
        }
        start_transition(command); return;
    }
    const char *tl=GL_TL_IDS[index];
    int rc;
    char expected[GL_SIGNAL_STATE_LEN]={0};
    if(command->type==GL_CMD_SET_PHASE) {
        if(G_emergency_program[index] || gl_emergency_controls_tl(index) ||
           G_phase[index]!=command->expected_phase) {
            gl_measure_command_finished(command->id,0,0,G_next_sim,"stale_phase");
            gl_cmdq_complete(command->id); return;
        }
        rc=traci_set_tl_phase(G_traci,tl,command->phase);
    } else {
        int links=gl_tl_num_links(index);
        if(links<=0 || links>=(int)sizeof expected) { command_failed(command,0,"invalid_state_length"); return; }
        memset(expected,'r',(size_t)links);
        rc=traci_set_tl_state(G_traci,tl,expected);
    }
    if(rc<0) { command_failed(command,0,"traci_error"); gl_cmdq_complete(command->id); return; }
    ++G_control_generation[index];
    uint64_t ack=gl_measure_now_ns();
    if(command->type==GL_CMD_SET_PHASE) {
        G_phase[index]=command->phase;
        gl_measure_command_finished(command->id,ack,0,G_next_sim,"acked_unverified");
    } else {
        char actual[GL_SIGNAL_STATE_LEN];
        if(traci_get_tl_state(G_traci,tl,actual,sizeof actual)<0 || strcmp(actual,expected))
            command_failed(command,ack,"state_not_confirmed");
        else {
            G_emergency_program[index]=false; G_phase[index]=-1;
            gl_measure_command_finished(command->id,ack,gl_measure_now_ns(),G_next_sim,"state_confirmed");
        }
    }
    gl_cmdq_complete(command->id);
}

/* A checkpoint runs only after a complete TraCI response has been parsed.
 * It is gateway-thread-only, bounded and cannot recursively enter the socket. */
static void gateway_checkpoint(void)
{
    if(G_in_checkpoint || !traci_connected(G_traci)) return;
    G_in_checkpoint=true;
    for(int i=0;i<GL_NUM_INTERSECTIONS;++i)
        if(G_transitions[i].active && gl_watchdog_failsafe_active())
            end_transition(&G_transitions[i],"cancelled_by_failsafe",false);
    gl_cmd_t command;
    for(unsigned count=0;count<GL_CMD_MAX_PENDING &&
        gl_cmdq_pop_urgent(&command)==0;++count) exec_command(&command);
    for(int i=0;i<GL_NUM_INTERSECTIONS;++i) service_transition(&G_transitions[i]);
    /* A transition may latch failure during an exchange: service red next. */
    if(gl_watchdog_failsafe_active()) {
        for(int i=0;i<GL_NUM_INTERSECTIONS;++i)
            if(G_transitions[i].active) end_transition(&G_transitions[i],"cancelled_by_failsafe",false);
        for(unsigned count=0;count<GL_NUM_INTERSECTIONS &&
            traci_connected(G_traci) && gl_cmdq_pop_urgent(&command)==0;++count) exec_command(&command);
    }
    G_in_checkpoint=false;
}

/* ============================================================
 *   Step + sensing
 * ============================================================ */

static int step_and_sense(gl_snapshot_t *snap, gl_rt_task_t *self)
{
    gl_step_measure_t measure = { 0 };
    uint64_t generations[GL_NUM_INTERSECTIONS];
    memcpy(generations,G_control_generation,sizeof generations);
    uint64_t step_start_ns = gl_measure_now_ns();
    snap->sample_wall_ns = step_start_ns;
    G_next_sim += GL_SIM_STEP_LENGTH_S;

    static traci_sub_int_t subs[TRACI_MAX_SUB_RESULTS];
    int n_subs = 0;
    struct timespec io_start, io_end;
    if (G_diagnose_io) traci_begin_io_measurement(G_traci);
    clock_gettime(CLOCK_MONOTONIC, &io_start);
    int step_rc = traci_simulation_step_ex(G_traci, G_next_sim, subs,
                                           TRACI_MAX_SUB_RESULTS, &n_subs);
    clock_gettime(CLOCK_MONOTONIC, &io_end);
    int64_t roundtrip_ns =
        (int64_t)(io_end.tv_sec - io_start.tv_sec) * 1000000000LL
        + (int64_t)(io_end.tv_nsec - io_start.tv_nsec);
    self->job_simstep_roundtrip_ns = (uint64_t)roundtrip_ns;
    measure.simstep_ns = (uint64_t)roundtrip_ns;
    measure.sim_time_s = G_next_sim;
    if (G_diagnose_io) {
        traci_io_measure_t io = traci_end_io_measurement(G_traci);
        gl_measure_simstep_io(G_next_sim,
            (uint64_t)io_start.tv_sec * 1000000000ULL + (uint64_t)io_start.tv_nsec,
            (uint64_t)io_end.tv_sec * 1000000000ULL + (uint64_t)io_end.tv_nsec, step_rc, &io);
    }
    if (step_rc < 0) {
        fprintf(stderr, "[gateway] SIMSTEP fallito (t=%.1f)\n", G_next_sim);
        return -1;
    }
    snap->sim_time = G_next_sim;
    snap->valid = false;

    /* --- dispacciamento delle notifiche di subscription (fase TL +
     * code detector) raccolte in UN SOLO round-trip con lo step --- */
    bool tl_seen[GL_NUM_INTERSECTIONS] = { 0 };
    int  det_got[GL_NUM_INTERSECTIONS] = { 0 };
    for (int i = 0; i < GL_NUM_INTERSECTIONS; ++i)
        for (int d = 0; d < GL_DIR_COUNT; ++d)
            snap->queue_len[i][d] = 0;

    for (int k = 0; k < n_subs; ++k) {
        const traci_sub_int_t *s = &subs[k];
        if (s->value < 0 || s->value > 1000000) return -1;
        if (s->domain == TRACI_DOMAIN_TL) {
            for (int i = 0; i < GL_NUM_INTERSECTIONS; ++i) {
                if (strcmp(GL_TL_IDS[i], s->object_id) == 0) {
                    if (s->value > 3) return -1;
                    snap->tl_phase[i] = s->value;
                    G_phase[i] = s->value;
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
    for (int i = 0; i < GL_NUM_INTERSECTIONS; ++i) {
        snap->tl_stale[i] = !tl_seen[i] || (det_got[i] != G_det_expected[i]);
        if (snap->tl_stale[i]) {
            gl_watchdog_trigger_failsafe("incomplete detector or traffic-light subscriptions");
            return 0;
        }
    }

    gateway_checkpoint();

    /* --- veicoli di emergenza --- */
    static char ids[TRACI_MAX_IDS][TRACI_MAX_ID_LEN];
    int n = 0;
    snap->n_emerg = 0;
    uint64_t call_start_ns = gl_measure_now_ns();
    int ids_rc = traci_get_vehicle_ids(G_traci, ids, &n);
    measure.vehicle_ids_ns = gl_measure_now_ns() - call_start_ns;
    gateway_checkpoint();
    if (ids_rc != 0) {
        gl_watchdog_trigger_failsafe("vehicle discovery failed or exceeded capacity");
        return traci_connected(G_traci) ? 0 : -1;
    }
    if (ids_rc == 0) {
        measure.vehicle_count = (unsigned)n;
        for (int i = 0; i < n; ++i) {
            char vclass[TRACI_MAX_ID_LEN];
            if (!cache_lookup(ids[i], vclass, sizeof vclass)) {
                char vtype[TRACI_MAX_ID_LEN];
                call_start_ns = gl_measure_now_ns();
                int type_rc = traci_get_vehicle_type(G_traci, ids[i], vtype, sizeof vtype);
                measure.vehicle_type_ns += gl_measure_now_ns() - call_start_ns;
                measure.vehicle_type_calls++;
                gateway_checkpoint();
                if (type_rc != 0) goto invalid_vehicles;
                if (!vtype_lookup(vtype, vclass, sizeof vclass)) {
                    call_start_ns = gl_measure_now_ns();
                    int class_rc = traci_get_vtype_class(G_traci, vtype, vclass,
                                                         sizeof vclass);
                    measure.vclass_ns += gl_measure_now_ns() - call_start_ns;
                    measure.vclass_calls++;
                    gateway_checkpoint();
                    if (class_rc != 0) goto invalid_vehicles;
                    vtype_store(vtype, vclass);
                }
                cache_store(ids[i], vclass);
            }
            if (strcmp(vclass, "emergency") != 0) continue;

            if (snap->n_emerg >= GL_MAX_EMERG) goto invalid_vehicles;
            gl_emerg_info_t *e = &snap->emerg[snap->n_emerg];
            snprintf(e->id, sizeof e->id, "%.*s", (int)sizeof e->id - 1, ids[i]);
            e->road[0]  = '\0';
            e->speed    = 0.0;
            e->lane_pos = 0.0;
            e->lane_len = 0.0;
            char lane[TRACI_MAX_ID_LEN];
            int attr_rc;
#define READ_ATTRIBUTE(expression) do { \
    call_start_ns=gl_measure_now_ns(); \
    attr_rc=(expression); \
    measure.emergency_attrs_ns+=gl_measure_now_ns()-call_start_ns; \
    gateway_checkpoint(); \
    if(attr_rc<0) goto invalid_vehicles; \
} while(0)
            READ_ATTRIBUTE(traci_get_vehicle_road(G_traci,ids[i],e->road,sizeof e->road));
            READ_ATTRIBUTE(traci_get_vehicle_speed(G_traci,ids[i],&e->speed));
            READ_ATTRIBUTE(traci_get_vehicle_lanepos(G_traci,ids[i],&e->lane_pos));
            READ_ATTRIBUTE(traci_get_vehicle_lane(G_traci,ids[i],lane,sizeof lane));
#undef READ_ATTRIBUTE
            call_start_ns=gl_measure_now_ns();
            e->lane_len=lane_length_cached(lane);
            measure.emergency_attrs_ns+=gl_measure_now_ns()-call_start_ns;
            gateway_checkpoint();
            if (!isfinite(e->speed) || !isfinite(e->lane_pos) || e->speed<0 ||
                e->lane_pos<0 || !isfinite(e->lane_len) || e->lane_len<=0)
                goto invalid_vehicles;
            measure.emergency_attr_calls++;
            snap->n_emerg++;
        }
    }
    cache_sweep_tick();
    measure.step_ns = gl_measure_now_ns() - step_start_ns;
    gl_measure_step(&measure);
    /* A command applied after SIMSTEP invalidates only that old phase. */
    for(int i=0;i<GL_NUM_INTERSECTIONS;++i)
        if(generations[i]!=G_control_generation[i]) snap->tl_phase[i]=-1;
    snap->valid = true;
    return 0;
invalid_vehicles:
    gl_watchdog_trigger_failsafe("incomplete or invalid vehicle attributes");
    return traci_connected(G_traci) ? 0 : -1;
}

/* ============================================================
 *   API
 * ============================================================ */

int gl_gateway_init(gl_traci_t *traci, double sim_end_s)
{
    G_traci   = traci;
    G_sim_end = sim_end_s;
    G_next_sim = 0.0;
    memset(G_emergency_program, 0, sizeof G_emergency_program);
    memset(G_control_generation,0,sizeof G_control_generation);
    G_in_checkpoint=false;
    memset(G_transitions,0,sizeof G_transitions);
    for (int i = 0; i < GL_NUM_INTERSECTIONS; ++i) G_phase[i] = -1;
    memset(G_cache, 0, sizeof G_cache);
    memset(G_vtype_cache, 0, sizeof G_vtype_cache);
    memset(G_det_expected, 0, sizeof G_det_expected);
    G_det_count = 0;

    /* Attiva il programma neutro su tutti i TL (vedi gateway.h) e
     * sottoscrive fase + detector: da qui in poi arrivano agganciati
     * alla risposta di ogni SIMSTEP, zero round-trip aggiuntivi. */
    for (int i = 0; i < GL_NUM_INTERSECTIONS; ++i) {
        if (traci_set_tl_program(G_traci, GL_TL_IDS[i], GL_PROG_STATIC) < 0) {
            fprintf(stderr, "[gateway] init: SET_PROGRAM %s->%s fallito\n",
                    GL_TL_IDS[i], GL_PROG_STATIC);
            return -1;
        }
        if (traci_subscribe_tl_phase(G_traci, GL_TL_IDS[i]) < 0) {
            fprintf(stderr, "[gateway] init: subscribe fase %s fallita\n", GL_TL_IDS[i]);
            return -1;
        }

        const gl_tl_config_t *cfg = gl_tl_cfg(i);
        for (int d = 0; d < GL_DIR_COUNT; ++d) {
            if (!cfg->dir_present[d]) continue;
            for (int lane = 0; lane < 2; ++lane) {
                if (G_det_count >= MAX_DETECTORS) {
                    fprintf(stderr, "[gateway] init: MAX_DETECTORS superato\n");
                    return -1;
                }
                det_meta_t *m = &G_det_meta[G_det_count];
                snprintf(m->id, sizeof m->id, "det_%s_%s_%d",
                         GL_TL_IDS[i], GL_DIR_NAMES[d], lane);
                m->tl_idx = i;
                m->dir    = (gl_direction_t)d;
                if (traci_subscribe_lanearea_jam(G_traci, m->id) < 0) {
                    fprintf(stderr, "[gateway] init: subscribe detector %s fallita\n", m->id);
                    return -1;
                }
                G_det_count++;
                G_det_expected[i]++;
            }
        }
    }
    fprintf(stderr, "[gateway] init: programma %s attivo su %d incroci; "
                    "sottoscritte %d fasi TL + %d detector\n",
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
        traci_set_cycle_deadline(G_traci, gl_measure_now_ns() + GL_GATEWAY_IO_BUDGET_NS);

        gateway_checkpoint();

        /* 1) attuazione: drena la coda comandi in ordine di priorita'.
         * Stato telemetria: da qui in poi il gateway sta "attuando", non
         * facendo I/O (ARCHITETTURA.md par. 11) — visibile in dashboard. */
        gl_telemetry_set_state(self->telemetry_slot, GL_TASK_STATE_GW_CMDQ);
        gl_cmd_t cmd;
        /* At most the ordinary capacity plus reserved all-red commands per job. */
        for (unsigned count = 0; count < GL_CMD_MAX_PENDING && !gl_rt_should_stop() && gl_cmdq_pop(&cmd) == 0; ++count)
        { exec_command(&cmd); gateway_checkpoint(); }
        if (gl_rt_should_stop()) break;

        /* 2) avanzamento + sensing ogni 2 attivazioni (100 ms nominali) */
        if (++tick % 2 == 0) {
            gl_telemetry_set_state(self->telemetry_slot, GL_TASK_STATE_GW_SIMSTEP);
            if (step_and_sense(&snap, self) < 0) {
                gl_watchdog_trigger_failsafe("SIMSTEP failed");
                for (unsigned count = 0; count < GL_NUM_INTERSECTIONS && traci_connected(G_traci)
                     && gl_cmdq_pop(&cmd) == 0; ++count) exec_command(&cmd);
                gl_rt_request_failure();
                break;
            }
            gl_snapshot_publish(&snap);

            if (G_sim_end > 0.0 && snap.sim_time + 1e-9 >= G_sim_end) {
                fprintf(stderr, "[gateway] raggiunto sim-end (%.1fs), stop.\n",
                        G_sim_end);
                gl_rt_request_stop();
                break;
            }
        }

        gl_rt_task_sleep_until_next_period(self);
    }
    for(int i=0;i<GL_NUM_INTERSECTIONS;++i)
        if(G_transitions[i].active) {
            end_transition(&G_transitions[i],"cancelled_on_shutdown",false);
            gl_rt_request_failure();
        }
    if(gl_cmdq_shutdown()>0) gl_rt_request_failure();
    gl_rt_task_finish(self);
    return NULL;
}
