/* Pure signal-clearance state machine. Waiting never sleeps or holds a lock. */
#ifndef GREENLIGHT_SIGNAL_TRANSITION_H
#define GREENLIGHT_SIGNAL_TRANSITION_H
#include <stdbool.h>
#include <stdint.h>
#define GL_SIGNAL_STATE_LEN 32
typedef enum { GL_SIGNAL_WAIT, GL_SIGNAL_YELLOW, GL_SIGNAL_RED,
               GL_SIGNAL_FINAL, GL_SIGNAL_DONE, GL_SIGNAL_EXPIRED } gl_signal_step_t;
typedef struct {
    gl_signal_step_t next;
    double due_sim;
    double deadline_sim;
    uint64_t deadline_ns;
    char yellow[GL_SIGNAL_STATE_LEN];
    char red[GL_SIGNAL_STATE_LEN];
    char target[GL_SIGNAL_STATE_LEN];
} gl_signal_transition_t;
int gl_signal_begin(gl_signal_transition_t *state,const char *current,const char *target,
                    double sim,uint64_t deadline_ns,double deadline_sim);
gl_signal_step_t gl_signal_next(const gl_signal_transition_t *state,double sim,uint64_t now);
void gl_signal_confirm(gl_signal_transition_t *state,gl_signal_step_t step,double sim);
#endif
