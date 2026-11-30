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

**Nominal Linux VM acceptance failed:** three handler misses and eight cancelled releases caused failsafe. The three accelerated convoy cases, eight original fault/normal cases and 37 focused tests pass. See [the recorded failure and timestamps](results/convoy_validation/README.md).

37 focused tests cover protocol, bounded admission, release accounting, shared convoy ownership and clearance. New convoy scenarios complement the original normal/fault suite. Recorded job misses, skips and command failures remain visible. Successful finite runs do not supply WCET, blocking, jitter, memory-residency, instrumentation-tail or external-progress bounds.

Previously published measurement datasets and comparative figures remain historical results of their original source. They are not relabelled as evidence for this version. Adding convoy priority changes ordinary traffic timing; no new matched traffic-performance comparison is claimed.
