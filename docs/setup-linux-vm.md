# Running on Linux with real `SCHED_FIFO`

> Historical 0.1.0 material. Current role priorities, timing contracts, convoy behavior and proof limits are in [the timing model](analysis.md) and [version 0.2 validation](CONVOY_VALIDATION.md). Earlier RM/WCET/hard-guarantee or measurement claims below retain their original scope.

> Current diagnostics: use the guarded commands in [verification](../tests/README.md). Actual FIFO/priority/affinity are read back; temporary capabilities are removed by the new runners. A common guest CPU is not a physical host CPU reservation. The current generic PREEMPT_DYNAMIC guest runs in voluntary mode. An explicitly authorized December 1 experiment temporarily selected full, still observed misses, and restored voluntary with independent readback. No permanent kernel, boot, service or host configuration was changed. The legacy shell measurement runner below belongs to the historical dataset and does not provide the new cleanup/acceptance gates.

The controller runs on macOS, but it falls back to `SCHED_OTHER` there: no real-time policy,
no CPU affinity, no meaningful timing measurements. **Every number in
[analysis.md](analysis.md) comes from Linux**, and this is how that environment was built.

If you only want to see the system work, macOS is fine. If you want to measure it, you need
this.

## What you need

| | |
|---|---|
| Guest OS | Ubuntu Server 24.04 LTS (ARM64 on Apple Silicon, x86_64 elsewhere) |
| Toolchain | `build-essential`, GCC 13 or newer |
| Simulator | SUMO 1.18 or newer, with `sumo` and `netconvert` on `PATH` |
| Access | SSH with key authentication — you will be copying files back and forth |

On Apple Silicon, UTM with the Apple Virtualization Framework works well. Any hypervisor
does, as long as you can give the guest a stable CPU allocation.

## `SCHED_FIFO` without running as root

Real-time scheduling policies need privileges, but running the whole stack as root is a bad
idea — and SUMO in particular should not run as root at all.

Grant the capability to the binary instead:

```bash
sudo setcap cap_sys_nice+ep ./controller/build/greenlight_rt
```

The controller checks at startup whether it actually obtained `SCHED_FIFO` and logs the result.
**Check that line.** Silently falling back to `SCHED_OTHER` and then reporting timing numbers is
the easiest way to publish nonsense.

Note that `setcap` must be re-applied after every rebuild: the capability belongs to the file,
not to the path.

## CPU affinity

Threads are pinned to a single core (`pthread_attr_setaffinity_np`, Linux only). This is not a
performance tweak — it is what makes uniprocessor response-time analysis valid and measurements
repeatable. Without it, the analysis in `analysis.md` does not apply to the thing being measured.

## Budgeting real time

Simulated time and wall-clock time are **not** the same. On a virtualised guest sharing CPUs
with its host, a clean run takes roughly **1.9× to 2×** wall-clock time per unit of simulated
time.

One simulated hour costs about two real hours. Plan accordingly, and start long runs detached:

```bash
nohup ./scripts/run_measurement.sh 3600 &
```

## The trap that nearly invalidated a measurement

During a one-hour run, the host machine went to sleep and suspended the guest for several hours.

The symptom is easy to misread: `uptime -s` reports an apparent boot time days after the real
one, while `who -b` shows the true boot. That mismatch is the signature of a long-suspended VM.

**How to check the measurement survived.** Job counts are proportional to *active* time, not to
calendar time. Three independent tasks with different periods should agree on total active time:

```
watchdog:          34745 jobs × 0.2 s  ≈ 6949 s
emergency_handler: 138975 jobs × 0.05 s ≈ 6949 s
phase_planner:     13898 jobs × 0.5 s  ≈ 6949 s
```

Agreement within a second confirms `CLOCK_MONOTONIC` did not count the suspension, and the
timing data is intact. Disagreement means the run is worthless — better to know.

Prevent it on the host side (on macOS, `caffeinate` for the duration of the run).

## Practical friction, and the way around it

Two annoyances that cost more time than they should have:

**No clipboard in the VM console.** Getting an SSH public key into a fresh guest without
copy-paste is tedious. A temporary local HTTP server on the host, and one `curl` from the
guest, solves it in seconds.

**The `~` character can be hard to type** on some keyboard layouts inside a raw VM console.
Use `$HOME` instead — it always works, and it is not worth fighting the layout.

## Syncing the project

`rsync` from the host into the guest is enough; there is no build artefact worth carrying
across, and `.gitignore` already excludes them.

Run the measurement scripts on the guest, then copy the output directory — `jobs.csv`,
`events.csv`, the run log and the metadata file — back to the host for analysis. Keeping
analysis off the measured machine avoids adding load to the system under test.
