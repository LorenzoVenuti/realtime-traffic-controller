#include "emergency_core.h"
#include <assert.h>
#include <string.h>

static bool completed[GL_NUM_INTERSECTIONS],failed[GL_NUM_INTERSECTIONS];
static gl_snapshot_t input;
static gl_emergency_core_t state;
static gl_emergency_action_t action;
static void vehicle(int slot,const char *id,const char *road,double position)
{
    gl_emerg_info_t *v=&input.emerg[slot];
    memset(v,0,sizeof *v);
    strcpy(v->id,id); strcpy(v->road,road);
    v->speed=10; v->lane_len=100; v->lane_pos=position;
}
static void step(bool confirm)
{
    for(int tl=0;tl<GL_NUM_INTERSECTIONS;++tl) completed[tl]=confirm && state.pending[tl];
    input.publish_wall_ns+=50000000;
    input.sim_time+=0.1;
    gl_emergency_core_step(&state,&input,input.publish_wall_ns+100,completed,failed,&action);
}
static bool request(int tl,bool emergency)
{
    for(size_t i=0;i<action.count;++i)
        if(action.requests[i].tl_idx==tl && action.requests[i].emergency==emergency) return true;
    return false;
}
static void admit(void) { assert(!action.fault); gl_emergency_core_admitted(&state,&action); }

int main(int argc,char **argv)
{
    const char *mode=argc>1 ? argv[1] : "single";
    gl_emergency_core_init(&state);
    input.valid=true; input.sim_time=1; input.publish_wall_ns=1000000000; input.n_emerg=1;
    vehicle(0,"ambulance","entry_west_1_to_incrocio1",80);
    if(strcmp(mode,"scope")==0) {
        input.n_emerg=3; step(false); assert(action.fault); input.n_emerg=2;
        vehicle(1,"ambulance","entry_west_1_to_incrocio1",40);
        step(false); assert(action.fault);
        input.n_emerg=1; strcpy(input.emerg[0].road,"arbitrary_road");
        step(false); assert(action.fault);
        vehicle(0,"ambulance","entry_west_1_to_incrocio1",80); input.emerg[0].lane_len=0;
        step(false); assert(action.fault);
        return 0;
    }
    if(strcmp(mode,"single")==0) {
        step(false); assert(action.count==1 && request(0,true) && action.reserved==1); admit();
        step(false); assert(action.count==0 && state.pending[0] && !state.confirmed[0]);
        step(true); assert(action.count==0 && state.confirmed[0]);
        vehicle(0,"ambulance","incrocio1_to_incrocio2",80);
        step(false); assert(action.count==2 && request(0,false) && request(1,true)); admit();
        failed[1]=true; step(false); assert(action.fault);
        gl_emergency_core_init(&state); memset(failed,0,sizeof failed);
        gl_emergency_core_step(&state,&input,input.publish_wall_ns+100000001,completed,failed,&action);
        assert(action.fault && action.count==0);
        return 0;
    }
    input.n_emerg=2;
    vehicle(1,"police","entry_west_1_to_incrocio1",20);
    step(false); assert(action.count==1 && request(0,true)); admit(); step(true);
    if(strcmp(mode,"hold")==0) {
        input.sim_time+=GL_EMERG_MAX_PREEMPT_S+0.1;
        step(false); assert(action.fault && !request(0,false)); return 0;
    }
    vehicle(0,"ambulance","incrocio1_to_incrocio2",80);
    if(strcmp(mode,"internal")==0) {
        vehicle(0,"ambulance",":incrocio1_0",10);
        step(false); assert(!action.fault && !request(0,false) && state.vehicles[0].next_tl==0);
        vehicle(0,"ambulance","incrocio1_to_incrocio2",80);
    }
    step(false);
    assert(!action.fault && action.count==1 && request(1,true) && !request(0,false));
    assert(action.reserved==3); admit(); step(true);
    gl_emerg_info_t saved=input.emerg[0]; input.emerg[0]=input.emerg[1]; input.emerg[1]=saved;
    step(false); assert(!action.fault && action.count==0 && action.notice_count==0);
    vehicle(0,"police","incrocio1_to_incrocio2",80);
    vehicle(1,"ambulance","incrocio2_to_incrocio3",80);
    step(false); assert(!action.fault && request(0,false) && request(2,true) && action.count==2);
    assert(action.reserved==7); admit(); step(true);
    assert(!state.confirmed[0] && state.confirmed[1] && state.confirmed[2]);
    /* The leading vehicle disappears; the follower still needs junction 2. */
    input.n_emerg=1; step(false);
    assert(!action.fault && !request(1,false) && !request(2,false) && action.notice_count==1);
    vehicle(0,"police","incrocio2_to_incrocio3",80);
    step(false); assert(request(1,false) && !request(2,false)); admit(); step(true);
    input.n_emerg=0; step(false); assert(action.count==1 && request(2,false)); admit(); step(true);
    assert(!action.fault && action.reserved==0 && action.count==0);
    for(int tl=0;tl<GL_NUM_INTERSECTIONS;++tl) assert(!state.confirmed[tl] && !state.pending[tl]);
    return 0;
}
