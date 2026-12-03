# Changelog

Format: [Keep a Changelog](https://keepachangelog.com/en/1.1.0/).
Versioning: [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added

- Append activation timestamps and configured contracts to job evidence; verify Linux worker CPU, FIFO policy and priority at strict startup.
- Add buffered wake-up/runtime probes, bounded optional perf capture, timer correlation and guarded nominal campaigns.
- Add an offline Italian HTML report with per-task charts, all exceptional activations and individual job breakdowns.
- Add an explicitly opt-in temporary guest preemption comparison with restoration and interruption checks.
- Add opt-in SIMSTEP readiness/send/receive evidence, including failed exchanges, and matching per-job report details.

### Fixed

- Align planner queue groups at intersections 1 and 3 with SUMO: west/east in phase 0 and south in phase 2; verify the compiled configuration against actual controlled links.

- Fail explicitly on a periodic sleep error instead of opening a phantom job.
- Wait for perf's event-enable acknowledgement before launching measured jobs; expose uncovered activations in trace analysis.
- Respect the HTML hidden attribute in timing-report controls so the show-more button appears only when additional exceptional rows exist.

### Validation and limitations

- After the phase-group correction, a matched accelerated Linux replay completes 1,224/1,224 arrivals versus 1,119/1,224 unchanged; no vehicles remain running or waiting. All eight original functional/fault and three convoy cases pass. Corrected nominal timing is still pending.

- December 3: three 600-second nominal runs pass. The one-hour experiment records 169,208 jobs with zero misses but two gateway skips and 1,110/1,224 arrivals; overall acceptance fails. All 24 priority vehicles arrive and all 72 critical transitions satisfy their checked deadlines.

- 69 focused tests pass on both Linux and macOS. December 3 Linux checks verify perf readiness and all eight accelerated functional cases; one long-convoy TraCI startup failure and its successful targeted repeat remain explicit.
- The December 1 nominal campaign passes one 600-second run and fails the next on a gateway miss; its one-hour case is gated off. December 3 observations are recorded separately in the timing analysis.
- Empty-runtime timing failures persist with temporary generic full preemption. Original voluntary mode and temporary capabilities are restored; root-cause attribution and native hard-real-time bounds remain open.

## [0.2.0] - 2026-11-30

### Added

- Bounded shared reservations for two same-route priority vehicles, including police and ambulance pairs.
- Per-vehicle identity/progress tracking and per-intersection completion state.
- Four critical transition slots, duplicate-TL admission rejection and explicit excess-demand faults.
- A 600-second scenario with 120 ordinary vehicles and four priority vehicles in two pairs.
- Independent FCD checks that every convoy member clears before normal restoration.
- 37 focused tests plus convoy and original fault-scenario verification.

### Changed

- Keep ordinary traffic optimization best effort and state the unproven native hard-real-time boundary explicitly.
- Extend functional traffic observation to 600 simulated seconds without changing task or request deadlines.
- Restore only after all known priority vehicles have cleared; fail on a hold timeout rather than releasing beneath a follower.
- Bring the public runtime forward to the bounded protocol/I/O/failsafe/release-accounting corrections and timed yellow/all-red path developed after 0.1.0.

### Known limitations

- Nominal Linux VM timing acceptance fails: three critical late-start handler jobs and eight cancelled releases trigger failsafe; gateway has six misses and 22 skips. Functional convoy/regression checks pass, and the timing failure remains published explicitly.

## [0.1.0] - 2026-08-03

First public release. The complete system, the data it was measured on, and the
reasoning behind both.

### Added

- **Controller** (C11, POSIX threads): four periodic tasks under `SCHED_FIFO` with Rate
  Monotonic priorities, pinned to one core. A gateway task owns the TraCI socket as a
  resource server; the other tasks read a published snapshot and actuate through a
  priority command queue. Watchdog with a latching all-red failsafe.
- **Hand-written TraCI client**: the subset of SUMO's binary protocol the controller
  needs, including subscriptions, which collapse about thirty round trips per sensing
  cycle into one.
- **Dashboard**: a separate read-only process that maps the telemetry shared memory and
  shows which task holds the CPU. It cannot affect the timing of what it observes.
- **SUMO scenario**: four signalled intersections, 26 E2 detectors, standard and
  sustained traffic demand, and three traffic light programs — one driven by the
  controller, one for emergency preemption, one fixed-time baseline.
- **Measurement harness**: a runner that refuses to produce timing numbers anywhere but
  Linux with real `SCHED_FIFO`, and records the toolchain without recording who ran it.
- **Measurement data**: 259,619 job records from a one-hour sustained-load run, the
  emergency event log, and the three-way controller comparison — published whole, so the
  numbers can be recomputed and disagreed with.
- **Documentation**: architecture and the rationale behind it, the schedulability
  analysis including where it fails, the controller comparison, the Linux setup guide,
  and five bugs worth writing down — one of which is a wrong diagnosis, kept because the
  wrong path is the instructive part.
