/*
 * traci.h — minimal TraCI client (TCP) for the real-time controller.
 *
 * TraCI is SUMO's binary protocol. Specification:
 *   https://sumo.dlr.de/docs/TraCI/Protocol.html
 *
 * Message layout:
 *   [int32 total_len][uint8 cmd_len][uint8 cmd_id][payload...]
 * all big-endian.
 *
 * Written by hand rather than bound to SUMO's Python client, because the whole
 * point of the project is a C process with predictable timing: crossing into a
 * Python runtime on the real-time path would put a garbage collector inside the
 * response time being measured.
 *
 * Commands implemented — only what the controller needs:
 *
 *   simulation:
 *     SIMSTEP                          0x02
 *     CLOSE                            0x7F
 *
 *   trafficlight:
 *     GET_TL_VARIABLE                  0xa2
 *       VAR_TL_REDYELLOWGREEN (0x20)   -> string
 *     SET_TL_STATE                     0xc2
 *       VAR_TL_REDYELLOWGREEN (0x20)   <- string
 *
 *   lanearea (E2 detector):
 *     GET_LANEAREA_VARIABLE            0xad
 *       VAR_LANEAREA_JAM_VEH  (0x10)   -> integer
 *
 *   vehicle:
 *     GET_VEHICLE_VARIABLE             0xa4
 *       VAR_ID_LIST           (0x00)   -> stringList
 *       VAR_TYPE              (0x4f)   -> string
 *       VAR_ROAD_ID           (0x50)   -> string
 *       VAR_LANE_ID           (0x51)   -> string
 *       VAR_SPEED             (0x40)   -> double
 *       VAR_LANEPOSITION      (0x56)   -> double
 *
 *   vehicletype:
 *     GET_VEHICLETYPE_VARIABLE         0xa5
 *       VAR_VCLASS            (0x49)   -> string
 *
 *   subscription (values attached to the SIMSTEP response, see below):
 *     SUBSCRIBE_LANEAREA_VARIABLE      0xd1  -> notification 0xe1
 *     SUBSCRIBE_TL_VARIABLE            0xd2  -> notification 0xe2
 *
 * Every function returns 0 on success and -1 on error.
 */

#ifndef GREENLIGHT_TRACI_H
#define GREENLIGHT_TRACI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Opaque handle onto the TraCI socket. */
typedef struct gl_traci gl_traci_t;

/* Limits of the list APIs: maximum elements and maximum id length. */
#define TRACI_MAX_IDS         128
#define TRACI_MAX_ID_LEN       64

/* ============================================================
 *   Connection, shutdown, stepping
 * ============================================================ */

/* Open the TCP connection to the SUMO server. */
gl_traci_t *traci_connect(const char *host, int port);

/* As traci_connect, but retries every 200 ms for up to timeout_s seconds. This
 * removes the race between SUMO starting up and the controller starting up,
 * without a fixed sleep that would be either too short on a loaded machine or
 * wasted time on an idle one. */
gl_traci_t *traci_connect_retry(const char *host, int port, double timeout_s);

/* Close the connection, sending CLOSE (0x7f) first. */
void traci_close(gl_traci_t *t);

/* Advance the simulation to the target time, in seconds. SUMO runs however many
 * internal steps that takes. */
int traci_simulation_step(gl_traci_t *t, double target_time_s);

/* ============================================================
 *   Traffic light
 * ============================================================ */

/* Read the light's state string, e.g. "GGggrrrrGGGg". */
int traci_get_tl_state(gl_traci_t *t, const char *tl_id,
                       char *buf, size_t buf_size);

/* Set the state string directly, overriding the current program. */
int traci_set_tl_state(gl_traci_t *t, const char *tl_id, const char *state);

/* Switch the active program. The programID must exist in the network — see
 * scenarios/test1_4/tllogic_static.add.xml. */
int traci_set_tl_program(gl_traci_t *t, const char *tl_id, const char *program_id);

/* Read the current phase index of the active program. */
int traci_get_tl_phase(gl_traci_t *t, const char *tl_id, int *out);

/* Force the phase index of the active program. SUMO then keeps advancing the
 * following phases according to that program. */
int traci_set_tl_phase(gl_traci_t *t, const char *tl_id, int phase_idx);

/* ============================================================
 *   Lane area detector (E2)
 * ============================================================ */

/* Estimated number of queued vehicles on a lane area detector. */
int traci_get_jam_vehicles(gl_traci_t *t, const char *det_id, int *out);

/* Real length (m) of a lane. Needed because the drivable length of a lane is
 * shorter than the node-to-node distance: netconvert shortens it to make room
 * for the intersection geometry. Use this, not the distance between nodes, for
 * any remaining-distance calculation. */
int traci_get_lane_length(gl_traci_t *t, const char *lane_id, double *out);

/* ============================================================
 *   Vehicle / VehicleType
 * ============================================================ */

/* Ids of every active vehicle. 'ids' must be an array of
 * TRACI_MAX_IDS x TRACI_MAX_ID_LEN. '*count' receives how many were copied. */
int traci_get_vehicle_ids(gl_traci_t *t,
                          char ids[][TRACI_MAX_ID_LEN], int *count);

/* The vehicle's type id, e.g. "emergency". */
int traci_get_vehicle_type(gl_traci_t *t, const char *veh_id,
                           char *buf, size_t buf_size);

/* The vehicle's current edge, e.g. "incrocio1_to_incrocio2". */
int traci_get_vehicle_road(gl_traci_t *t, const char *veh_id,
                           char *buf, size_t buf_size);

/* The vehicle's current lane, e.g. "incrocio1_to_incrocio2_0". */
int traci_get_vehicle_lane(gl_traci_t *t, const char *veh_id,
                           char *buf, size_t buf_size);

/* Instantaneous speed (m/s). */
int traci_get_vehicle_speed(gl_traci_t *t, const char *veh_id, double *out);

/* Position along the current lane, in metres from its start. Used to compute
 * the estimated arrival at the next intersection. */
int traci_get_vehicle_lanepos(gl_traci_t *t, const char *veh_id, double *out);

/* The vClass of a vehicle type, e.g. "emergency" or "passenger". */
int traci_get_vtype_class(gl_traci_t *t, const char *vtype_id,
                          char *buf, size_t buf_size);

/* ============================================================
 *   Subscriptions (values attached to the SIMSTEP response)
 *
 *   Reading each detector and light with its own GET means one TCP roundtrip
 *   per variable — about thirty per sensing cycle in this scenario. With
 *   subscriptions, SUMO attaches the current value of every subscribed
 *   variable to the SIMSTEP response itself: one roundtrip for the entire
 *   sensing cycle.
 *
 *   Since TraCI is strictly sequential and single-client, those roundtrips are
 *   not parallelisable and land directly in the gateway's response time. This
 *   is the single largest saving in the system. See docs/architecture.md.
 *
 *   Subscribe once during init; every later traci_simulation_step_ex() returns
 *   all of them together.
 * ============================================================ */

#define TRACI_DOMAIN_TL         1
#define TRACI_DOMAIN_LANEAREA   2

#define TRACI_MAX_SUB_RESULTS  48

typedef struct {
    int  domain;                        /* TRACI_DOMAIN_* */
    char object_id[TRACI_MAX_ID_LEN];
    int  value;
} traci_sub_int_t;

/* Subscribe to an integer variable for the rest of the simulation. Call once
 * per object, during init. */
int traci_subscribe_tl_phase(gl_traci_t *t, const char *tl_id);
int traci_subscribe_lanearea_jam(gl_traci_t *t, const char *det_id);

/* As traci_simulation_step, but collects into 'out' (capacity max_out,
 * *out_count actually written) the values of every active subscription
 * delivered with this response. Subscriptions that came back with an error
 * status are dropped: the caller sees them missing from 'out' and treats that
 * data as not refreshed, which is the safe reading. */
int traci_simulation_step_ex(gl_traci_t *t, double target_time_s,
                             traci_sub_int_t *out, int max_out, int *out_count);

#endif /* GREENLIGHT_TRACI_H */
