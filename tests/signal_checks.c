#include "signal_transition.h"
#include "tl_config.h"
#include <assert.h>
#include <string.h>
int main(void)
{
    gl_signal_transition_t state;
    assert(gl_signal_begin(&state,"GGrr","rrGG",10,1000,15)==0);
    assert(!strcmp(state.yellow,"yyrr") && !strcmp(state.red,"rrrr"));
    assert(gl_signal_next(&state,10,1)==GL_SIGNAL_YELLOW);
    gl_signal_confirm(&state,GL_SIGNAL_YELLOW,10);
    assert(gl_signal_next(&state,12.999,2)==GL_SIGNAL_WAIT);
    assert(gl_signal_next(&state,13,3)==GL_SIGNAL_RED);
    gl_signal_confirm(&state,GL_SIGNAL_RED,13);
    assert(gl_signal_next(&state,13.999,4)==GL_SIGNAL_WAIT);
    assert(gl_signal_next(&state,14,5)==GL_SIGNAL_FINAL);
    gl_signal_confirm(&state,GL_SIGNAL_FINAL,14);
    assert(gl_signal_next(&state,14,6)==GL_SIGNAL_DONE);
    assert(gl_signal_next(&state,14,1001)==GL_SIGNAL_EXPIRED);
    assert(gl_signal_begin(&state,"rrGG","rrGG",10,1000,15)==0);
    assert(gl_signal_next(&state,10,1)==GL_SIGNAL_FINAL);
    assert(gl_signal_begin(&state,"rrrr","GGrr",10,1000,15)==0);
    assert(gl_signal_next(&state,10,1)==GL_SIGNAL_RED);
    gl_signal_confirm(&state,GL_SIGNAL_RED,10);
    assert(gl_signal_next(&state,10.999,1)==GL_SIGNAL_WAIT);
    assert(gl_signal_next(&state,11,1)==GL_SIGNAL_FINAL);
    assert(gl_signal_next(&state,15.001,1)==GL_SIGNAL_EXPIRED);
    assert(gl_signal_begin(&state,"yyyy","rrGG",10,1000,15)==0);
    assert(gl_signal_next(&state,10,1)==GL_SIGNAL_YELLOW);
    assert(gl_signal_begin(&state,"oorr","rrGG",10,1000,15)<0);
    assert(gl_signal_begin(&state,"GG","rrGG",10,1000,15)<0);
    for(int i=0;i<GL_NUM_INTERSECTIONS;++i) {
        assert(strlen(gl_tl_static_state(i))==(size_t)gl_tl_num_links(i));
        assert(strlen(gl_tl_emergency_state(i))==(size_t)gl_tl_num_links(i));
        assert(gl_signal_begin(&state,gl_tl_emergency_state(i),gl_tl_static_state(i),0,1000,5)==0);
    }
    assert(gl_emergency_edge_supported("incrocio3_to_entry_east_3"));
    assert(!gl_emergency_edge_supported("arbitrary_road"));
    return 0;
}
