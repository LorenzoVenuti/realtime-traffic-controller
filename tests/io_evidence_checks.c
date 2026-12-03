/* Disabled measurements leave no data row; failed exchanges retain evidence. */
#include "measurement.h"
#include <assert.h>

int main(int argc, char **argv)
{
    assert(argc == 2);
    traci_io_measure_t disabled = {0};
    gl_measure_simstep_io(.1,100,200,0,&disabled);
    traci_io_measure_t failed = {.enabled=true,.wait_ns=60,.send_ns=5,
                                .bytes_sent=14,.wait_calls=2,.send_calls=1};
    gl_measure_simstep_io(.2,200,300,-1,&failed);
    assert(gl_measure_flush_csv(argv[1]) == 0);
    return 0;
}
