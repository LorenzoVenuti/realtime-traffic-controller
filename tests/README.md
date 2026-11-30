# Verification

The controller is C11/POSIX. Tests use Python standard-library tooling and the existing C compiler. Run in an environment permitting local TCP loopback sockets.

```bash
make -C controller
make -C controller test
python3 tests/run_sumo_checks.py --output /tmp/greenlight-regression-new
python3 tests/run_convoy_checks.py --output /tmp/greenlight-convoys-new
```

37 focused tests cover protocol framing/capacities, bounded/atomic admission, queue contention and priority, immutable results, watchdog startup, snapshot age, critical release recovery, timed clearance and two-vehicle shared ownership. Input-order changes, internal-edge occupancy, duplicate/excess demand and hold-timeout faults are explicit cases.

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
