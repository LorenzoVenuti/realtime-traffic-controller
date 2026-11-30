#include "signal_transition.h"
#include "common.h"
#include <math.h>
#include <string.h>

int gl_signal_begin(gl_signal_transition_t *state,const char *current,const char *target,
                    double sim,uint64_t deadline_ns,double deadline_sim)
{
    if(!state || !current || !target || !isfinite(sim) || !isfinite(deadline_sim)) return -1;
    size_t count=strnlen(current,GL_SIGNAL_STATE_LEN);
    if(count==0 || count>=GL_SIGNAL_STATE_LEN || strnlen(target,GL_SIGNAL_STATE_LEN)!=count) return -1;
    memset(state,0,sizeof *state);
    bool needs_yellow=false;
    for(size_t i=0;i<count;++i) {
        if(!strchr("rGgy",current[i]) || !strchr("rGg",target[i])) return -1;
        state->yellow[i]=current[i]=='G' || current[i]=='g' ? 'y' : current[i];
        state->red[i]='r';
        needs_yellow |= current[i]!='r';
    }
    memcpy(state->target,target,count+1);
    state->next=strcmp(current,target)==0 ? GL_SIGNAL_FINAL :
                needs_yellow ? GL_SIGNAL_YELLOW : GL_SIGNAL_RED;
    state->due_sim=sim;
    state->deadline_ns=deadline_ns;
    state->deadline_sim=deadline_sim;
    return 0;
}
gl_signal_step_t gl_signal_next(const gl_signal_transition_t *state,double sim,uint64_t now)
{
    if((state->deadline_ns && now>state->deadline_ns) ||
       (state->deadline_sim>0 && sim>state->deadline_sim+1e-9)) return GL_SIGNAL_EXPIRED;
    if(sim+1e-9<state->due_sim) return GL_SIGNAL_WAIT;
    return state->next;
}
void gl_signal_confirm(gl_signal_transition_t *state,gl_signal_step_t step,double sim)
{
    if(step==GL_SIGNAL_YELLOW) {
        state->next=GL_SIGNAL_RED;
        state->due_sim=sim+GL_EMERGENCY_YELLOW_S;
    } else if(step==GL_SIGNAL_RED) {
        state->next=GL_SIGNAL_FINAL;
        state->due_sim=sim+GL_EMERGENCY_CLEARANCE_S;
    } else if(step==GL_SIGNAL_FINAL) state->next=GL_SIGNAL_DONE;
}
