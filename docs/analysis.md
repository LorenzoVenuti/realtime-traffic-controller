# Timing model and proof boundary

Updated: 30 November 2026 for version 0.2.0. Ordinary traffic optimization uses best-effort service. Emergency response has explicit monitored deadlines; native hard-real-time schedulability remains conditional.

## Tasks and dependencies

| Task | Period / deadline | Priority | Behavior |
| --- | --- | ---: | --- |
| Watchdog | 200 / 200 ms | 95 | Periodic heartbeat monitoring |
| Emergency handler | 50 / 100 ms | 94 | Bounded CPU-only decision and admission for two priority vehicles |
| Gateway | 50 / 100 ms | 93 | Single socket owner; self-suspending simulation, sensing and actuation |
| Planner | 500 / 500 ms | 90 | Best-effort ordinary traffic optimization |

Priorities follow roles. Snapshot/queue PI mutexes cover bounded memory operations, with no socket call, sleep, join or signal-clearance wait under a shared mutex. The decision core has fixed arrays for two vehicles and four intersections. Four critical slots admit at most one queued/active transition per intersection, separate from 32 ordinary slots and four reserved red slots.

Each known priority vehicle has an identity and monotonically advancing route position. An active reservation is shared until all known vehicles are beyond the junction, including internal-edge occupancy. A follower does not require another SET_PROGRAM when the active green already serves it. A third simultaneous priority vehicle, unsupported/backward route, duplicate identity, expired request or excessive hold faults explicitly. Restoration uses the same clearance/readback path as activation.

At nominal speed, handler/watchdog preserve their original releases while their deadlines hold. After a critical miss, failure is latched and subsequent abandoned activations are counted as cancellations. Gateway/planner resynchronization remains visible as skipped releases. Preserving or cancelling releases does not remove a timing violation or establish schedulability.

## Request timing

Decision/admission is limited to 100 ms from the triggering snapshot, first confirmed actuation to 500 ms after admission, and final confirmation to 5 simulated seconds plus an origin-relative wall limit of `5 * time_scale + 1` seconds. Compatible states can be retained; other changes confirm at least 3 simulated seconds of yellow and 1 of all red. SUMO progress continues while the state machine waits. A matching late readback cannot become timely success.

TraCI's 250 ms transaction and 500 ms cycle failure caps are not successful-service bounds within the gateway's 100 ms job deadline. A socket failure can prevent red delivery. Snapshot publication is the decision origin rather than physical dispatch or arrival, and no camera/dispatch-center input is implemented.

## Missing bounds

A complete proof requires target-specific CPU WCET C, PI blocking B, release/dispatch jitter J, memory/cache/page-fault behavior, instrumentation/fault-reporting tail and external SUMO/TraCI progress. None is supplied by a finite observed maximum. D>T for handler/gateway and the gateway's self-suspensions require an applicable analysis; a simple utilization test is insufficient.

Job response includes original-release lateness and wall waits. `cpu_ns` measures thread CPU, while `simstep_roundtrip_ns` includes external waits. Record preparation is included; the final instrumentation/reporting tail remains outside a justified bound. `resynced_releases` and `cancelled_releases` have separate meanings. Stage traces and immutable command results permit checks beyond exit status.

## Observation scope

[Convoy validation](CONVOY_VALIDATION.md) records the current 37 tests, three pair/long scenarios, original fault regressions and nominal VM experiment. The default functional observation window is 600 simulated seconds; task/request deadlines remain unchanged. SUMO may delay insertion, so scheduled and actual pair gaps are recorded separately.

The published July/August and local 27 November single-vehicle datasets remain historical evidence for their original source, not measurements of version 0.2.0. Matched traffic-performance comparisons, native timing/progress bounds and physical road-clearance certification remain open. The dashboard samples application states rather than a kernel scheduling trace.
