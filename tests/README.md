# Verification

The controller is C11/POSIX. Tests use Python standard-library tooling and the existing C compiler. Run in an environment permitting local TCP loopback sockets.

```bash
make -C controller
make -C controller test
python3 tests/run_sumo_checks.py --output /tmp/greenlight-regression-new
python3 tests/run_convoy_checks.py --output /tmp/greenlight-convoys-new
```

69 focused tests cover protocol framing/capacities, bounded/atomic admission, queue contention and priority, immutable results, watchdog startup, snapshot age, critical release recovery, timed clearance, two-vehicle shared ownership, sleep failures, activation evidence, worker CPU selection, report integrity, capture readiness, optional I/O attribution and compiled signal-group consistency against SUMO XML. Input-order changes, internal-edge occupancy, duplicate/excess demand and hold-timeout faults are explicit cases. The comparison runner also verifies that a timed-out measurement receives its cleanup signal before the kernel mode is restored.

The original functional runner defaults to a 600-second observation window and eight normal/fault cases. The new runner covers ambulance/police at a scheduled 5-second offset, two ambulances at 10 seconds, and a 120-car/four-priority-vehicle long scenario. Every output directory must be fresh. No task or critical-request deadline is increased by the longer traffic observation.

Convoy verification uses independent FCD lane progress, trip arrivals, command history and numeric events. Both priority vehicles must clear before restoration; all expected arrivals and approach observations are checked. Scheduled offsets and actual insertion times are recorded separately. A shared active green can serve the follower without a second command.

```bash
python3 tests/check_emergency_contract.py /path/to/nominal-run --nominal
scripts/summarize_timing.sh /path/to/run
```

The nominal checker additionally requires complete critical release grids with zero misses/skips/cancellations. For a fresh diagnostic nominal convoy run on a suitably configured target:

```bash
python3 tests/run_convoy_checks.py --output /tmp/greenlight-nominal-new \
  --time-scale 1 --cases long
```

Actual Linux FIFO/affinity and permissions must be checked separately. Do not silently grant privileges. Accelerated/macOS/VM observations are not native timing proofs.

Version 0.2.0 passes all 37 focused tests, three accelerated convoy cases and eight original regressions on Linux. **The 600-second nominal Linux VM experiment fails temporal acceptance:** three handler misses/eight cancelled releases latch failsafe. The failure and raw timestamps are preserved in [synthetic evidence](../results/convoy_validation/README.md) and [the current report](../docs/CONVOY_VALIDATION.md). Tests for injected faults expect nonzero controller exits; the nominal failure is not counted as a passing case.

## Wake-up diagnostics and offline report

Use a fresh output directory for each experiment. Linux and an explicitly authorized temporary FIFO capability are required:

```bash
python3 scripts/run_wakeup_probe.py --output /tmp/wake-new \
  --samples 12000 --cpu 0 --grant-fifo
python3 scripts/run_wakeup_probe.py --output /tmp/runtime-new \
  --samples 12000 --cpu 0 --mode runtime-one --grant-fifo
```

`isolated` locks the sample buffer in RAM and emits CSV only after restoring its original scheduler. `runtime-one` and `runtime-four` exercise the real periodic helper/logger with empty job bodies. These are diagnostics, not traffic acceptance: runner exit zero means collection completed. The C probe's exit code 2 and real timing failures remain in metadata and appear as failures in the report. `--trace` additionally authorizes a bounded `sudo perf` capture on the selected guest CPU, including scheduler, timer and IRQ events. Tracing is stopped and the temporary capability is removed in cleanup. A trace can perturb the measurement; preserve untraced observations for comparison.

The recorder starts with events disabled and waits for perf's explicit `enable` acknowledgement through private control FIFOs. A fixed startup sleep does not establish readiness. Missing/invalid acknowledgements fail within 30 seconds; child processes, descriptors and owned FIFOs are cleaned up. `perf_ready_ns` records the acknowledged monotonic timestamp. The trace analyzer distinguishes a missed job outside the observed capture interval from a captured timer/dispatch delay.

New controller CSV columns append `sleep_enter_ns`, `previous_end_ns`, `period_ns` and `deadline_ns`. The previous completion-to-pre-sleep interval exposes the bookkeeping/telemetry tail. `sleep_enter_ns` is a userspace timestamp immediately before the call, not proof of kernel timer arming: preemption between the timestamp and syscall remains possible. `analyze_wakeup_trace.py` correlates the actual timer and scheduler events, checks the monotonic clock and retains unknown/lost evidence. Failed sleeps now fail explicitly instead of opening a phantom job.

```bash
python3 scripts/timing_report.py \
  --run "Historical failure=results/convoy_validation/nominal" \
  --run "Isolated probe=/tmp/wake-new" \
  --run "Real helper, empty job=/tmp/runtime-new" \
  --output artifacts/timing-report.html
```

Open the HTML directly. It starts on the latest controller run and selects a task with violations when present. Select a run, task and metric; click an exceptional job to see its timing breakdown. Charts preserve interval maxima and the table retains every exceptional activation. The time after job start includes preemption and I/O; it is not CPU WCET. Legacy v0.2.0 logs use their documented task contracts and leave unavailable sleep-entry evidence unknown. Green requires recorded complete acceptance, not merely zero miss flags.

For a traced run, `python3 scripts/analyze_wakeup_trace.py /path/to/run` writes `trace-analysis.json`. It includes missed critical activations and the largest wake delay, even when the latter remains within deadline. The report adds matched timer-arm, timer-delivery and runnable-to-CPU measurements. `--background-load` on the wake-up runner is a bounded, same-CPU SCHED_OTHER load experiment for investigating idle effects; it is labelled artificial load and never becomes controller acceptance.

## Optional SIMSTEP I/O diagnosis

```bash
python3 tests/run_sumo_checks.py --diagnose-io --cases normal stall \
  --output /tmp/io-functional-new
python3 scripts/run_timing_validation.py --diagnose-io --trace \
  --cpu 0 --repeats 1 --grant-fifo --output /tmp/io-nominal-new
```

`--diagnose-io` is opt-in. The single socket owner accumulates elapsed readiness, send and receive times plus byte/call counts in fixed memory. Successful and failed SIMSTEP calls are recorded in `gateway_io.csv`; the file is flushed after joins and contains no data rows when diagnostics are disabled. The original CSV schemas and task/request deadlines remain unchanged. Saturation makes the evidence flush fail.

The report matches each I/O interval to its containing gateway job. Readiness time includes poll and its bookkeeping; time outside the measured calls includes parsing, measurement overhead and possible preemption. These are elapsed-time boundaries, not SUMO CPU time or physical host scheduling evidence. Components are already included in the SIMSTEP/job response and must not be added again. Inconsistent or unmatched I/O records prevent a positive acceptance result.

## Nominal campaigns

```bash
python3 scripts/run_timing_validation.py --output /tmp/nominal-new \
  --cpu 0 --repeats 3 --long-seconds 3600 --grant-fifo
```

The runner builds in a fresh private directory, requires and checks actual FIFO/priority/affinity, preserves failures, verifies FCD/clearance/command deadlines and additionally rejects gateway job misses. It stops nominal repetitions after a failure. The one-hour continuous-demand/repeated-pair case runs only after all requested 600-second cases pass. `--cpu 3 --sumo-cpus 0-2` permits a controlled guest CPU separation experiment on a four-vCPU target; it does not reserve a physical host CPU. `--trace` is optional and should be used for diagnosis, with untraced runs for acceptance comparisons. No global bandwidth, kernel, IRQ or service settings are changed by these scripts.

`run_preemption_comparison.py` is a separate, explicitly authorized guest-wide PREEMPT_DYNAMIC experiment, not part of those default runners. Review its restoration behavior before opting in with `--confirm-kernel-change`. It restores the prior mode after normal exit, exceptions and handled interruptions, refuses to overwrite an unexpected external change, and does not survive SIGKILL cleanup. Mode `full` is generic kernel preemption, not PREEMPT_RT or a host CPU reservation. The restoration tests use fake state and never change the test machine.

## Latest local Linux verification: December 3

The current 69 focused tests pass on both Linux and macOS. The perf acknowledgement is verified in a real 120-job Linux smoke test before nominal measurement. All eight accelerated functional cases pass with I/O diagnostics. The first long-convoy startup fails at SET_PROGRAM without producing CSV evidence; a targeted repeat passes, and both attempts remain preserved. See [timing analysis](../docs/analysis.md) for individual nominal/endurance results. Local evidence and the offline HTML report are stored under artifacts/timing-2026-12-03/. No deadlines are relaxed and finite VM samples do not establish hard-real-time guarantees.

All three December 3 nominal 600-second runs pass with zero misses, skips or cancellations across all four tasks. The one-hour experiment fails overall: 1,110/1,224 arrivals and two gateway skips, despite zero deadline misses in 169,208 jobs. All 24 priority vehicles arrive; independent subchecks confirm 72/72 critical transitions and 36 restorations after both pair members clear. The two skipped releases follow 78.650/50.281 ms late starts and 3.035/3.995 ms of subsequent work; their 100 ms deadlines hold while the next 50 ms releases are resynchronized. All missing arrivals are ordinary vehicles on routes from the south entry. The original failed validation and full evidence remain preserved.

## Planner signal-group regression

```bash
python3 -B -m unittest discover -s tests -p test_signal_mapping.py -v
```

The test compiles the real topology module and compares each planner queue group with the controlled links in the network, detector and static-program XML. Always-green turns are excluded when identifying a direction's main service phase. Before the December 3 correction it detects the east/south swaps at intersections 1 and 3; afterwards all four intersections pass. This is a functional topology check and does not measure scheduler latency.

The matched accelerated 3,600-second Linux replay keeps the original 1,224 vehicles and seed 123. Before correction, 1,119 arrive, 19 remain running and 86 await insertion; after correction all 1,224 arrive, with no running or waiting vehicles. All eight fault/normal cases and three convoy cases pass. The replay is functional evidence only; nominal timing of the corrected source remains pending. Raw results and the exact replay helper are retained under `artifacts/phase-mapping-2026-12-03/`.
