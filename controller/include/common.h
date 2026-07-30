/*
 * common.h — types and constants shared across the controller.
 */

#ifndef GREENLIGHT_COMMON_H
#define GREENLIGHT_COMMON_H

#include <stdint.h>
#include <stdbool.h>
#include <time.h>

#define GL_TRACI_HOST            "127.0.0.1"
#define GL_TRACI_PORT            8813
#define GL_SIM_STEP_LENGTH_S     0.1     /* must match the .sumocfg */

#define GL_NUM_INTERSECTIONS     4
#define GL_MAX_EMERG             4       /* emergency vehicles tracked at once */

/* Logical directions of an intersection. Not every intersection has all four
 * (incrocio1 has no northern approach). */
typedef enum {
    GL_DIR_W = 0,
    GL_DIR_E,
    GL_DIR_N,
    GL_DIR_S,
    GL_DIR_COUNT
} gl_direction_t;

/* Planner policy (simulated seconds) */
#define GL_MIN_GREEN_S           10.0
#define GL_MAX_GREEN_S           45.0
/* Queue difference (vehicles) above which the imbalance between the two green
 * phases counts as significant. */
#define GL_QUEUE_BIAS            2

/* Nominal task periods (nanoseconds, before --time-scale is applied) */
#define GL_PERIOD_GATEWAY_NS     (  50L * 1000L * 1000L)   /*  50 ms */
#define GL_PERIOD_EMERGENCY_NS   (  50L * 1000L * 1000L)   /*  50 ms */
#define GL_PERIOD_WATCHDOG_NS    ( 200L * 1000L * 1000L)   /* 200 ms */
#define GL_PERIOD_PLANNER_NS     ( 500L * 1000L * 1000L)   /* 500 ms */

/* The gateway's real deadline. It activates every GL_PERIOD_GATEWAY_NS (50 ms)
 * to drain the command queue — light work, sub-millisecond — but performs the
 * actual simulation step towards SUMO only every second activation. The timing
 * constraint that matters is that the simulation step keeps up with
 * GL_SIM_STEP_LENGTH_S, not with the activation period.
 *
 * Getting this wrong is not cosmetic: with D = T = 50 ms, half the jobs (the
 * heavy ones) are counted as deadline misses by construction, and the resulting
 * report describes an artefact of the model rather than the system. Found on
 * Linux; on macOS the roundtrip stayed under 50 ms and the mismatch between
 * model and behaviour never surfaced. See docs/notable-bugs.md. */
#define GL_DEADLINE_GATEWAY_NS   ( 100L * 1000L * 1000L)   /* 100 ms, = GL_SIM_STEP_LENGTH_S */

/* SCHED_FIFO priorities (1 = low, 99 = high).
 * The gateway runs at the ceiling priority: it performs I/O on everyone's
 * behalf (resource server pattern, docs/architecture.md). The watchdog sits
 * just below — it must be able to force the failsafe before a stuck task can
 * do more damage, but must not preempt the gateway itself, which would delay
 * I/O for every task. */
#define GL_PRIO_GATEWAY          90
#define GL_PRIO_WATCHDOG         85
#define GL_PRIO_EMERGENCY        80
#define GL_PRIO_PLANNER          50

/* Preemption of the target intersection starts when the emergency vehicle
 * enters the "approach zone", defined as the larger of:
 *   - the distance covered in GL_EMERG_ETA_THRESHOLD_S seconds at the current
 *     speed (time criterion, dominant while the vehicle is moving);
 *   - GL_EMERG_MIN_DIST_M metres (distance criterion, dominant when the vehicle
 *     is stopped or crawling near the stop line, e.g. stuck in a queue).
 *
 * Either criterion alone fails in a way the other covers: a stopped vehicle has
 * infinite ETA yet still needs serving if it is close, and a vehicle that just
 * entered at near-zero speed is far away and must not trigger a preemption.
 *
 * The remaining distance uses the real lane length read from the simulator, not
 * the node-to-node distance. */
#define GL_EMERG_ETA_THRESHOLD_S  3.0
#define GL_EMERG_MIN_DIST_M       25.0

/* Safety ceiling (simulated seconds) on how long a single intersection may stay
 * preempted. A normal crossing holds it for a few seconds; past this ceiling the
 * vehicle is stuck, and a fixed preemption is starving every other approach —
 * which risks a permanent jam, with the emergency vehicle trapped inside it.
 *
 * Past the ceiling the intersection is RELEASED back to normal control, which
 * serves all approaches and drains the vehicles blocking it, and it is not
 * preempted again until the vehicle leaves its current edge. 30 s is far beyond
 * a typical crossing (under 10 s), so this never interferes with the normal
 * case — it only fires in deadlock. */
#define GL_EMERG_MAX_PREEMPT_S    30.0

/* A task counts as stalled if its heartbeat stops advancing for this many of
 * its own periods... */
#define GL_WATCHDOG_STALL_PERIODS  3
/* ...but the resulting threshold may never fall below this absolute minimum.
 * With --time-scale below 1 every period shrinks proportionally (at 0.1 the
 * gateway goes from 50 ms to 5 ms), so "three periods" becomes a few
 * milliseconds — below the operating system's own scheduling noise, and the
 * watchdog starts reporting healthy tasks as stuck.
 *
 * Raised from 150 ms to 1 s after measuring on Linux: even with real SCHED_FIFO
 * and a startup grace period, a gateway job on a virtualised guest was observed
 * exceeding 150 ms mid-run, during an emergency braking event in the simulator.
 * The gateway's response time depends partly on how long SUMO takes to answer,
 * which varies with the physics being computed in that step — not only on our
 * own scheduling. 150 ms was calibrated on the faster behaviour of native
 * macOS. One second gives realistic margin without giving up detection: a
 * genuinely stuck task stays stuck forever, so it exceeds any finite
 * threshold. */
#define GL_WATCHDOG_MIN_THRESHOLD_NS  (1000L * 1000L * 1000L)   /* 1 s */

/* Grace period (ns, real wall-clock) after a task registers, during which the
 * watchdog does not evaluate it for stalling at all.
 *
 * The gateway's first real step attaches thirty subscriptions for the first
 * time, and that can cost far more than the steady-state threshold on a slow or
 * virtualised host — observed above 150 ms on a VM against tens of microseconds
 * on native macOS. It is a one-off startup cost, not a symptom of a stuck task.
 * The absolute minimum above does not cover it, because that value is calibrated
 * for steady state. A startup grace period is standard practice in real
 * watchdogs for exactly this reason. See docs/notable-bugs.md. */
#define GL_WATCHDOG_GRACE_NS          (2000L * 1000L * 1000L) /* 2 s */

/* The single core every real-time task is pinned to (Linux only, see rt_task.c).
 * This is what makes uniprocessor response-time analysis applicable to the thing
 * being measured, and what makes measurements repeatable between runs. */
#define GL_RT_AFFINITY_CPU       0

/* timespec arithmetic helper */
static inline void gl_ts_add_ns(struct timespec *t, long ns)
{
    t->tv_nsec += ns;
    while (t->tv_nsec >= 1000000000L) {
        t->tv_nsec -= 1000000000L;
        t->tv_sec  += 1;
    }
}

#endif /* GREENLIGHT_COMMON_H */
