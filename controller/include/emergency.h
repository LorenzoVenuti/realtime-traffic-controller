/* Periodic emergency handler for the configured west-to-east route.
 * Requests are distinct from confirmed state. Affected intersections are reserved
 * while a transition awaits gateway readback. Up to two priority vehicles
 * on the configured route share reservations; excess demand fails explicitly.
 */

#ifndef GREENLIGHT_EMERGENCY_H
#define GREENLIGHT_EMERGENCY_H

#include <stdbool.h>

/* Corpo del task (arg = gl_rt_task_t* di se stesso). */
void *gl_emergency_task(void *arg);

/* Reserve every affected intersection against planner interference. */
bool gl_emergency_controls_tl(int tl_idx);

#endif /* GREENLIGHT_EMERGENCY_H */
