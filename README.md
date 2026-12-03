# Real-Time Traffic Light Controller

A C11/POSIX controller for a four-intersection SUMO simulation. It adjusts ordinary traffic from detector data and gives priority to up to **two emergency vehicles on the same west-to-east route**, including ambulances and police vehicles.

Ordinary traffic optimization uses best-effort service. Emergency decisions and actuation use explicit monitored deadlines and readback-confirmed transitions. **A native hard-real-time or physical road-safety guarantee has not been established.**

## What version 0.2 adds

- Ambulance/police pairs and two-ambulance pairs with scheduled departure offsets of 5 or 10 seconds.
- Shared per-intersection ownership: the first vehicle leaving a junction does not restore normal service while another known priority vehicle still needs it.
- Identity-based tracking, including reordered sensor lists and internal junction edges.
- At most one critical transition per intersection, four reserved critical slots and four separate all-red slots. No unbounded queue or one-thread-per-vehicle expansion.
- A 600-second scenario with 120 ordinary vehicles and four priority vehicles in two nonoverlapping pairs.
- Independent trajectory checks for both vehicles crossing each junction before restoration.

Police uses SUMO `vClass="emergency"` and `guiShape="police"`, as described in the [official SUMO documentation](https://sumo.dlr.de/docs/Simulation/Emergency.html). Only the configured same-direction route is supported; a third simultaneous priority vehicle causes an explicit fault. The controller reacts to observed approaches, not a dispatch-center message. Cameras and arbitrary emergency routing are not implemented.

## Build and run

Requirements: a C compiler, POSIX pthreads, SUMO and Python 3 for the standard-library tests. The controller itself is entirely C.

```bash
make -C controller
make -C tools
make -C controller test
python3 tests/run_convoy_checks.py --output /tmp/greenlight-convoys-new
```

The output directory must be fresh. For the longer interactive scenario:

```bash
CFG_OVERRIDE=incrocio_test1.convoy.sumocfg scripts/run_demo.sh test1_4 --sim-end 600
```

Set `GUI=0` for a headless run. `--time-scale 0.03` accelerates functional demonstrations; use time scale 1 for nominal timing observations. Linux FIFO requires separately authorized privileges and verification of actual policy/affinity. macOS, accelerated runs and finite VM samples do not establish hard-real-time bounds.

## Architecture and timing

The gateway is the only TraCI socket owner. Other tasks copy a snapshot and submit commands through PI-mutex metadata operations. No shared mutex crosses socket I/O or a signal-clearance wait.

| Task | Period / deadline | Priority |
| --- | --- | ---: |
| Watchdog | 200 / 200 ms | 95 |
| Emergency handler | 50 / 100 ms | 94 |
| Gateway | 50 / 100 ms | 93 |
| Planner | 500 / 500 ms | 90 |

A deterministic CPU-only core arbitrates priority demands. Compatible current states can be retained; other emergency/restoration changes confirm at least 3 simulated seconds of yellow and 1 of all red. The gateway continues simulation progress while the state machine waits. Late readback, rejected admission and interrupted critical shutdown are explicit failures.

The current experimental contract is 100 ms for decision/admission from the triggering snapshot, 500 ms from admission to the first confirmed state, and 5 simulated seconds plus an origin-relative wall limit of `5 * time_scale + 1` seconds for complete transition confirmation. These do not promise green before physical arrival. TraCI transaction/cycle failure caps of 250/500 ms do not constitute successful-service bounds within the gateway job deadline.

[Convoy validation](docs/CONVOY_VALIDATION.md) records current checks, actual versus scheduled departures, traffic-window limitations and the Linux observation. [Timing analysis](docs/analysis.md) explains the remaining proof obligations. The dashboard samples application states rather than kernel CPU ownership.

## Evidence boundaries

**November 30 baseline:** nominal Linux VM acceptance failed with three handler misses and eight cancelled releases causing failsafe. Its three accelerated convoy cases, eight original fault/normal cases and 37 focused tests passed. See [the preserved failure and timestamps](results/convoy_validation/README.md).

**December 1 diagnostics:** the first current nominal run passed, while the second recorded one gateway miss and five skipped releases. A separate empty-runtime experiment still missed deadlines in temporary generic `full` preemption mode; `voluntary` was restored. The one-hour campaign was gated off after the nominal failure. See [the current results and remaining attribution gaps](docs/analysis.md).

The current 69 focused tests pass on both Linux and macOS. On December 3, Linux verified the perf enable/ack barrier and all eight accelerated functional checks. The long convoy failed its first TraCI initialization and passed a preserved targeted repeat; that startup failure remains unresolved.

December 3 timing observations pass all three 600-second nominal runs; the one-hour case records zero deadline misses but two gateway skips and 1,110/1,224 total arrivals, so overall endurance acceptance fails. All 24 priority vehicles arrive and all 72 critical transitions meet their checked deadlines.

The December 3 planner correction aligns the west/east and south queue groups at intersections 1 and 3 with the actual SUMO controlled links. A compiled-configuration regression checks all four intersections against the network and signal-program XML. A matched accelerated Linux replay improves arrivals from 1,119/1,224 to 1,224/1,224, with zero vehicles running or waiting at the end; all original functional/fault and convoy cases pass. Earlier nominal measurements predate this correction; nominal timing of the corrected controller remains pending.

Coverage includes signal-group consistency, protocol, bounded admission, release accounting, shared convoy ownership, clearance, sleep failures, activation timestamps, diagnostic cleanup and truthful evidence presentation. Recorded job misses, skips and command failures remain visible. Successful finite runs do not supply WCET, blocking, jitter, memory-residency, instrumentation-tail or external-progress bounds.

Previously published measurement datasets and comparative figures remain historical results of their original source. They are not relabelled as evidence for this version. Adding convoy priority changes ordinary traffic timing; no new matched traffic-performance comparison is claimed.

## Saved December 3 checkpoint

The [source and result checkpoint](results/checkpoint_2026_12_03/README.md) includes complete compressed nominal job/I/O records, the two skipped-release breakdowns and the matched accelerated traffic replay. It distinguishes the original nominal failure from the corrected functional result and records both runtime source identities. Full host diagnostics and kernel captures stay local.

## Read test results offline

Generate a standalone report and open the resulting HTML file in a browser:

```bash
python3 scripts/timing_report.py \
  --run "Published failed baseline=results/convoy_validation/nominal" \
  --output artifacts/timing-report.html
```

Add more `--run "Label=/path/to/run"` arguments to compare measurements. The Italian interface shows per-task misses, skipped/cancelled releases, peak-preserving charts and individual job breakdowns. No server, network connection or additional package is required. Missing evidence stays incomplete; a probe is never labelled controller acceptance. See [verification](tests/README.md) for diagnostic and nominal-run commands.

Optional `--diagnose-io` on the controller and validation runners records the SIMSTEP readiness/send/receive breakdown in `gateway_io.csv`, including failed exchanges. The report matches these components to the containing job without adding them again to response time. Traced experiments wait for an explicit perf enable acknowledgement before launching measured jobs; trace coverage gaps remain visible.
