# Real-Time Traffic Light Controller

A hard real-time traffic light controller written in C11, driving a multi-intersection
SUMO simulation over TraCI. Four periodic POSIX threads under `SCHED_FIFO`, Rate Monotonic
priorities, and a measured response to an approaching emergency vehicle.

The point of this project is not the traffic light. It is showing that the timing behaviour
of a concurrent system can be **designed, measured and defended** — including the parts
where the numbers do not say what you hoped.

> **Status:** the system is complete and runnable — controller, scenario and tooling.
> Still to come: the measurement data behind the analysis, and the scripts that turn it
> into figures. See [Roadmap](#roadmap).

## The problem

A traffic controller reacting to an emergency vehicle has a deadline: green in the right
direction *before* the vehicle arrives, or the reaction is worthless. That makes it a real
real-time problem — one where being correct late is the same as being wrong.

Simulating it against SUMO adds a constraint that shapes the whole design: **TraCI is a
single-client, strictly sequential protocol**. Every task that talks to the simulator
serialises against every other one.

## Design in one page

The first version had three tasks doing TraCI I/O inside a global mutex with no priority
inheritance. It worked, and it was wrong: unbounded priority inversion, and a blocking term
that could not be computed — which means no honest schedulability analysis.

The rebuild introduced a **gateway task** as the single owner of the socket, a software
analogue of the Priority Ceiling Protocol:

```
   emergency_handler ─┐
   phase_planner ─────┼──▶ [ command queue ]──▶ traci_gateway ──▶ SUMO
   watchdog ──────────┘         (priority)          │
                                                    ▼
                                            [ world snapshot ]
                                            (PTHREAD_PRIO_INHERIT)
```

No other task performs I/O. The gateway publishes a snapshot of the world and drains a
priority command queue; every remaining critical section is a `memcpy`, so the worst-case
execution time is trivial to bound and simple to measure.

| Task | Period | Priority | Role |
|------|--------|----------|------|
| `traci_gateway` | 50 ms | 90 | Sole owner of the TraCI socket |
| `watchdog` | 200 ms | 85 | Heartbeats, all-red failsafe latch |
| `emergency_handler` | 50 ms | 80 | Detects the emergency vehicle, requests green |
| `phase_planner` | 500 ms | 50 | Ordinary phase planning |

All threads are pinned to a single core, which is what makes uniprocessor response-time
analysis applicable in the first place.

## What the measurements said

Two runs on Linux with `SCHED_FIFO` confirmed active: one at moderate load, one sustained
over a simulated hour.

The honest result is that the system is **not formally schedulable in the classical hard
real-time sense** once the true cost of a TraCI roundtrip on that platform is measured —
while remaining functionally correct and safe: zero failsafe activations, bounded queues,
no missed emergency preemption.

The measured roundtrip cost is also inflated by the test environment (a virtualised ARM64
Linux guest sharing CPUs with the host); the same code on native hardware measured two
orders of magnitude less. A number for a real embedded target would need real embedded
hardware. Saying so is part of the analysis, not a footnote to it.

## Layout

```
controller/          the controller itself: C11, POSIX threads, no dependencies
common/              the shared memory contract between controller and dashboard
tools/               the dashboard: a read-only observer, builds on its own
scenarios/test1_4/   the SUMO test bench: network, demand, detectors, light programs
scripts/             run the scenario, and run a measurement on Linux
docs/                architecture, analysis, comparison, and what went wrong
```

## Running it

You need SUMO (1.18 or newer, with `sumo` and `netconvert` on `PATH`) and a C11
compiler. Nothing else.

```bash
make -C controller
./scripts/run_demo.sh test1_4
```

That starts the simulation and drives it. For a live view of which task holds the CPU,
build `make -C tools` and run `./tools/build/dashboard` in a second terminal.

To see the network move without building anything, the fixed-time baseline needs only
SUMO:

```bash
cd scenarios/test1_4 && sumo-gui -n incrocio_test1.net.xml -r incrocio_test1.rou.xml -a tllogic_fixed30.add.xml --step-length 0.1
```

That is the dumb traffic light the controller is measured against — see
[the scenario README](scenarios/test1_4/README.md).

**Measurements are Linux only.** macOS builds and runs for development, through a shim,
but has no real-time policy and no CPU affinity: timing numbers taken there mean
nothing. `scripts/run_measurement.sh` refuses to run anywhere else for that reason.
See [the setup guide](docs/setup-linux-vm.md).

## Roadmap

- [x] Documentation: architecture and design rationale
- [x] Linux + SUMO environment setup guide
- [x] SUMO scenario: 4 intersections, 26 E2 detectors
- [x] Scenario runner and measurement harness
- [x] Telemetry contract and dashboard
- [x] Controller sources (C11)
- [ ] Measurement data behind the analysis
- [ ] Analysis scripts and the remaining comparison figures

## Documentation

- [Architecture](docs/architecture.md) — task set, gateway pattern, shared resources
- [Design decisions](docs/design-decisions.md) — what was chosen, and what was rejected and why
- [Schedulability analysis](docs/analysis.md) — measurements, RTA, and why the system stays safe
  when classical analysis says it should not
- [Controller comparison](docs/comparison.md) — against fixed-time and SUMO's actuated control
- [Five bugs worth writing down](docs/notable-bugs.md) — including one wrong diagnosis
- [Running on Linux](docs/setup-linux-vm.md) — `SCHED_FIFO`, affinity, and how to not invalidate
  your own measurements

## License

MIT — see [LICENSE](LICENSE).
