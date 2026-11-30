#include "emergency_core.h"
#include "tl_config.h"
#include <math.h>
#include <string.h>

static void copy_id(char out[TRACI_MAX_ID_LEN],const char *text)
{
    size_t length=strnlen(text,TRACI_MAX_ID_LEN-1);
    memcpy(out,text,length);
    out[length]='\0';
}

static void notice(gl_emergency_action_t *action,gl_emergency_notice_kind_t kind,
                   const char *vehicle,const char *road,int tl,double distance)
{
    gl_emergency_notice_t *record=&action->notices[action->notice_count++];
    record->kind=kind;
    record->tl_idx=tl;
    record->distance=distance;
    copy_id(record->vehicle,vehicle);
    copy_id(record->road,road);
}

void gl_emergency_core_init(gl_emergency_core_t *state)
{
    memset(state,0,sizeof *state);
}

void gl_emergency_core_admitted(gl_emergency_core_t *state,const gl_emergency_action_t *action)
{
    for(size_t i=0;i<action->count;++i) {
        const gl_emergency_request_t *request=&action->requests[i];
        state->pending[request->tl_idx]=true;
        state->pending_emergency[request->tl_idx]=request->emergency;
    }
}

void gl_emergency_core_step(gl_emergency_core_t *state,const gl_snapshot_t *snapshot,
                           uint64_t now_ns,const bool completed[GL_NUM_INTERSECTIONS],
                           const bool failed[GL_NUM_INTERSECTIONS],gl_emergency_action_t *action)
{
    memset(action,0,sizeof *action);
    for(int tl=0;tl<GL_NUM_INTERSECTIONS;++tl)
        if(state->confirmed[tl] || state->pending[tl]) action->reserved|=1U<<tl;
    if(!snapshot->valid) return;
    if(snapshot->n_emerg<0 || snapshot->n_emerg>GL_MAX_ACTIVE_EMERGENCIES) {
        action->fault="priority vehicle count exceeds two-vehicle scope";
        return;
    }
    for(int tl=0;tl<GL_NUM_INTERSECTIONS;++tl) {
        if(!state->pending[tl]) continue;
        if(failed[tl]) { action->fault="emergency transition not confirmed"; return; }
        if(completed[tl]) {
            state->confirmed[tl]=state->pending_emergency[tl];
            state->pending[tl]=false;
            state->preempt_since[tl]=snapshot->sim_time;
        }
    }
    for(int i=0;i<snapshot->n_emerg;++i) {
        if(!snapshot->emerg[i].id[0]) { action->fault="empty priority vehicle identity"; return; }
        for(int j=0;j<i;++j)
            if(strcmp(snapshot->emerg[i].id,snapshot->emerg[j].id)==0) {
                action->fault="duplicate priority vehicle identity"; return;
            }
    }
    /* Remove departed IDs before admitting new ones: input ordering is irrelevant. */
    for(size_t slot=0;slot<GL_MAX_ACTIVE_EMERGENCIES;++slot) {
        gl_emergency_vehicle_t *vehicle=&state->vehicles[slot];
        if(!vehicle->used) continue;
        bool present=false;
        for(int i=0;i<snapshot->n_emerg;++i)
            present|=strcmp(vehicle->id,snapshot->emerg[i].id)==0;
        if(!present) {
            notice(action,GL_NOTICE_CLEAR,vehicle->id,"",-1,0);
            memset(vehicle,0,sizeof *vehicle);
        }
    }
    bool approach[GL_NUM_INTERSECTIONS]={false};
    const gl_emerg_info_t *trigger[GL_NUM_INTERSECTIONS]={0};
    double distance[GL_NUM_INTERSECTIONS]={0};
    for(int i=0;i<snapshot->n_emerg;++i) {
        const gl_emerg_info_t *input=&snapshot->emerg[i];
        if(!gl_emergency_edge_supported(input->road)) {
            action->fault="emergency route is outside configured scope"; return;
        }
        gl_emergency_vehicle_t *vehicle=NULL;
        for(size_t slot=0;slot<GL_MAX_ACTIVE_EMERGENCIES;++slot)
            if(state->vehicles[slot].used && strcmp(state->vehicles[slot].id,input->id)==0)
                vehicle=&state->vehicles[slot];
        if(!vehicle) {
            if(input->road[0]==':') { action->fault="priority route progress not initialized"; return; }
            for(size_t slot=0;slot<GL_MAX_ACTIVE_EMERGENCIES;++slot)
                if(!state->vehicles[slot].used) { vehicle=&state->vehicles[slot]; break; }
            if(!vehicle) { action->fault="priority tracking capacity exhausted"; return; }
            vehicle->used=true;
            vehicle->next_tl=0;
            copy_id(vehicle->id,input->id);
            notice(action,GL_NOTICE_DETECT,input->id,input->road,-1,0);
        }
        /* An internal edge still occupies its previous junction. */
        if(input->road[0]==':') continue;
        int target=gl_edge_to_tl_idx(input->road);
        int progress=target>=0 ? target : GL_NUM_INTERSECTIONS;
        if(progress<vehicle->next_tl) { action->fault="priority route moved backwards"; return; }
        vehicle->next_tl=progress;
        if(target<0) continue;
        if(!isfinite(input->lane_len) || !isfinite(input->lane_pos) || !isfinite(input->speed) ||
           input->lane_len<=0 || input->speed<0 || input->lane_pos<0 ||
           input->lane_pos>input->lane_len+0.1) {
            action->fault="invalid emergency geometry"; return;
        }
        double remaining=input->lane_len>input->lane_pos ? input->lane_len-input->lane_pos : 0;
        double zone=GL_EMERG_ETA_THRESHOLD_S*input->speed;
        if(zone<GL_EMERG_MIN_DIST_M) zone=GL_EMERG_MIN_DIST_M;
        if(remaining>zone) continue;
        approach[target]=true;
        if(!trigger[target]) { trigger[target]=input; distance[target]=remaining; }
        if(!(vehicle->zones_seen & (1U<<target))) {
            vehicle->zones_seen|=1U<<target;
            notice(action,GL_NOTICE_ZONE,input->id,input->road,target,remaining);
        }
    }
    action->reserved=0;
    for(int tl=0;tl<GL_NUM_INTERSECTIONS;++tl) {
        bool held=state->confirmed[tl] || state->pending[tl];
        bool waiting=false;
        for(size_t slot=0;slot<GL_MAX_ACTIVE_EMERGENCIES;++slot)
            waiting|=state->vehicles[slot].used && state->vehicles[slot].next_tl<=tl;
        bool desired=approach[tl] || (held && waiting);
        if(held || desired) action->reserved|=1U<<tl;
        if(state->confirmed[tl] && desired &&
           snapshot->sim_time-state->preempt_since[tl]>GL_EMERG_MAX_PREEMPT_S) {
            action->fault="emergency reservation hold limit exceeded"; return;
        }
        if(state->pending[tl]) {
            /* Restoration waits for the admitted activation. A new priority
             * demand during restoration keeps its original decision origin. */
            if(state->pending_emergency[tl] || !desired) { state->origin_ns[tl]=0; continue; }
        } else if(desired==state->confirmed[tl]) { state->origin_ns[tl]=0; continue; }
        if(!state->origin_ns[tl]) {
            state->origin_ns[tl]=snapshot->publish_wall_ns;
            state->origin_sim[tl]=snapshot->sim_time;
        }
        if(!state->origin_ns[tl] || now_ns<state->origin_ns[tl] ||
           now_ns-state->origin_ns[tl]>GL_EMERGENCY_DECISION_NS) {
            action->fault="emergency decision deadline missed"; return;
        }
        if(state->pending[tl]) continue;
        gl_emergency_request_t *request=&action->requests[action->count++];
        request->tl_idx=tl;
        request->emergency=desired;
        request->origin_ns=state->origin_ns[tl];
        request->origin_sim=state->origin_sim[tl];
        request->distance=distance[tl];
        if(trigger[tl]) copy_id(request->vehicle,trigger[tl]->id);
    }
}
