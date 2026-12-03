#ifndef GREENLIGHT_MEASUREMENT_H
#define GREENLIGHT_MEASUREMENT_H

#include "cmdq.h"
#include "traci.h"
#include <stdint.h>

typedef struct {
    double sim_time_s;
    uint64_t step_ns;
    uint64_t simstep_ns;
    uint64_t vehicle_ids_ns;
    uint64_t vehicle_type_ns;
    uint64_t vclass_ns;
    uint64_t emergency_attrs_ns;
    unsigned vehicle_count;
    unsigned vehicle_type_calls;
    unsigned vclass_calls;
    unsigned emergency_attr_calls;
} gl_step_measure_t;

typedef enum { GL_COMMAND_PENDING, GL_COMMAND_CONFIRMED, GL_COMMAND_FAILED } gl_command_result_t;
gl_command_result_t gl_measure_command_result(uint64_t id);

uint64_t gl_measure_now_ns(void);
void gl_measure_step(const gl_step_measure_t *record);
/* Gateway-only opt-in record; output is flushed after thread joins. */
void gl_measure_simstep_io(double sim_time_s, uint64_t start_ns, uint64_t end_ns,
                           int result, const traci_io_measure_t *io);
void gl_measure_command_enqueued(const gl_cmd_t *cmd);
void gl_measure_command_dequeued(uint64_t id, uint64_t at_ns);
void gl_measure_command_finished(uint64_t id, uint64_t ack_ns,
                                 uint64_t observed_ns, double observed_sim_time_s,
                                 const char *status);
/* Gateway-only progress: result remains pending until terminal readback. */
void gl_measure_signal_stage(uint64_t id,const char *stage,uint64_t ack_ns,uint64_t at_ns,double sim,
                             const char *state);
int gl_measure_flush_csv(const char *directory);

#endif
