# Measurement data

The data behind every number in [analysis.md](../docs/analysis.md) and
[comparison.md](../docs/comparison.md). It is here so the numbers can be checked rather
than believed — including recomputing a percentile a different way and disagreeing with
the conclusions.

## `measurements/2026-07-23_220635/`

The one-hour sustained-load run on Linux with real `SCHED_FIFO`, which every timing
figure comes from.

| File | What it is |
|---|---|
| `jobs.csv` | 259,619 job records: `task, job_seq, release_ns, start_ns, end_ns, response_ns, miss` |
| `events.csv` | 96 discrete events — twelve emergency cycles of detect, preempt, restore, clear |
| `run_meta.txt` | Toolchain and machine shape, for reproducing or discounting the run |

Every timestamp is `CLOCK_MONOTONIC` in nanoseconds. Response time is `end - release`,
not `end - start`: what matters is how long after its release a job finished, including
the time it spent waiting for the CPU.

The raw data is published in full rather than sampled. Sampling would smooth away
exactly the tail that a worst-case observation lives in.

The text log of that run is **not** included: it contains local filesystem paths, and it
was produced by an earlier build whose diagnostics were in another language, so it would
disagree with the source published here. Nothing numeric is lost — the CSVs are complete.

### Checking the run survived

Job counts are proportional to *active* time, so tasks with different periods must agree
on total active time. From `jobs.csv`:

```
watchdog:          34745 jobs × 0.2 s  ≈ 6949 s
emergency_handler: 138975 jobs × 0.05 s ≈ 6949 s
phase_planner:     13898 jobs × 0.5 s  ≈ 6949 s
```

Agreement within a second confirms the clock did not count a suspension of the virtual
machine mid-run. Disagreement would mean the measurement is worthless — see
[setup-linux-vm.md](../docs/setup-linux-vm.md), where that nearly happened.

## `comparison/`

The same scenario under fixed-time control, SUMO's actuated control, and this controller.
These are the **seed 123** runs — the third row group of the table in comparison.md.
Reproducing them gives back exactly those numbers, which is the point of publishing the
files rather than the summary.

| File | What it is |
|---|---|
| `trip_static.xml`, `trip_actuated.xml`, `trip_crt.xml` | SUMO tripinfo, one record per vehicle |
| `tripinfo.csv` | The three of them flattened into one labelled CSV, for plotting |
| `queues.csv` | Queue length per intersection over simulated time |
| `crt_events.csv` | The emergency events of the controller run |

Regenerate all of it with:

```bash
./scripts/compare.sh 123 600
```

Note that the comparison runs leave SUMO's default teleporting **on**, while the
controller scenario disables it. The reason is in `compare.sh`: with teleporting off, one
junction deadlock becomes permanent and dominates every average, hiding the quality of
the control that is being measured.

## Regenerating the figures

```bash
cd scripts/plots
gnuplot -e "jobs='../../results/measurements/2026-07-23_220635/jobs.csv'; outfile='../../docs/figures/response_time_hist.png'" plot_response_time.gp
gnuplot -e "jobs='../../results/measurements/2026-07-23_220635/jobs.csv'; outfile='../../docs/figures/jitter_timeline.png'" plot_jitter.gp
gnuplot -e "events='../../results/measurements/2026-07-23_220635/events.csv'; outfile='../../docs/figures/emergency_timeline.png'; tmax=700" plot_emergency_timeline.gp
gnuplot -e "trips='../../results/comparison/tripinfo.csv'; outfile='../../docs/figures/traffic_comparison.png'" plot_traffic_comparison.gp
gnuplot -e "queues='../../results/comparison/queues.csv'; events='../../results/comparison/crt_events.csv'; outfile='../../docs/figures/queue_timeline.png'; tmax=200" plot_queue_timeline.gp
```

Two of those pass a `tmax`. Both plots cover a window far longer than the interesting
part — twelve overlapping emergency cycles in one case, four hundred seconds of empty
network in the other — and cutting the axis is the difference between a figure that shows
something and one that merely contains it.
