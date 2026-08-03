# Changelog

Format: [Keep a Changelog](https://keepachangelog.com/en/1.1.0/).
Versioning: [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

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
