/* Fixed-size, CPU-only arbitration for two priority vehicles on one route. */
#ifndef GREENLIGHT_EMERGENCY_CORE_H
#define GREENLIGHT_EMERGENCY_CORE_H
#include "snapshot.h"
#include <stddef.h>

typedef struct {
    bool used;
    char id[TRACI_MAX_ID_LEN];
    int next_tl;
    unsigned zones_seen;
} gl_emergency_vehicle_t;

typedef struct {
    gl_emergency_vehicle_t vehicles[GL_MAX_ACTIVE_EMERGENCIES];
    bool confirmed[GL_NUM_INTERSECTIONS];
    bool pending[GL_NUM_INTERSECTIONS];
    bool pending_emergency[GL_NUM_INTERSECTIONS];
    double preempt_since[GL_NUM_INTERSECTIONS];
    uint64_t origin_ns[GL_NUM_INTERSECTIONS];
    double origin_sim[GL_NUM_INTERSECTIONS];
} gl_emergency_core_t;

typedef enum { GL_NOTICE_DETECT, GL_NOTICE_CLEAR, GL_NOTICE_ZONE } gl_emergency_notice_kind_t;
typedef struct {
    gl_emergency_notice_kind_t kind;
    int tl_idx;
    char vehicle[TRACI_MAX_ID_LEN];
    char road[TRACI_MAX_ID_LEN];
    double distance;
} gl_emergency_notice_t;

typedef struct {
    int tl_idx;
    bool emergency;
    uint64_t origin_ns;
    double origin_sim;
    char vehicle[TRACI_MAX_ID_LEN];
    double distance;
} gl_emergency_request_t;

typedef struct {
    const char *fault;
    unsigned reserved;
    size_t count;
    gl_emergency_request_t requests[GL_NUM_INTERSECTIONS];
    size_t notice_count;
    gl_emergency_notice_t notices[3 * GL_MAX_ACTIVE_EMERGENCIES];
} gl_emergency_action_t;

void gl_emergency_core_init(gl_emergency_core_t *state);
void gl_emergency_core_step(gl_emergency_core_t *state,const gl_snapshot_t *snapshot,
                           uint64_t now_ns,const bool completed[GL_NUM_INTERSECTIONS],
                           const bool failed[GL_NUM_INTERSECTIONS],gl_emergency_action_t *action);
void gl_emergency_core_admitted(gl_emergency_core_t *state,const gl_emergency_action_t *action);
#endif
