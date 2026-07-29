# Schedulability analysis

Measured on Linux with `SCHED_FIFO` confirmed active and CPU affinity pinned to one core.

**The short version:** once the real cost of a TraCI roundtrip is measured on this platform,
the system is **not schedulable in the classical hard real-time sense** — while remaining
functionally correct and safe across more than two hours of runs: zero failsafe activations,
bounded queues, every emergency preemption honoured.

That is not a contradiction, and section 7 explains why. It is the most interesting result
in this project.

## 1. Task set and assumptions

| Task | Activation period | T/D used for RTA | Priority | Type |
|------|------------------:|-----------------:|---------:|------|
| `traci_gateway` | 50 ms | **100 / 100 ms** | 90 (ceiling) | Periodic, resource server |
| `watchdog` | 200 ms | 200 / 200 ms | 85 | Periodic supervision |
| `emergency_handler` | 50 ms | 50 / 50 ms | 80 | Periodic, polls the snapshot |
| `phase_planner` | 500 ms | 500 / 500 ms | 50 | Periodic, firm |

**The gateway has two cadences, not one period.** The thread wakes every 50 ms to drain the
command queue — negligible work, under 0.01 ms — but the actual `SIMSTEP` towards SUMO, the
only expensive operation, happens every *second* activation, at a natural cadence of 100 ms.

For utilisation and response-time analysis the relevant period is therefore **T = D = 100 ms**,
the true rate at which the expensive work recurs. Using 50 ms would count the heavy work twice
per 100 ms and inflate `U` artificially. The code keeps the two concepts separate on purpose:
`period_ns` = 50 ms drives release and scheduling, `deadline_ns` = 100 ms drives deadline-miss
accounting.

Priorities follow **Rate Monotonic**, with one deliberate exception: the gateway runs at ceiling
priority because it performs I/O on behalf of everyone else. A delay there delays *all* tasks,
so it must be able to preempt anyone.

## 2. Measurement method

Every job appends a record to `jobs.csv` (`task, job_seq, release_ns, start_ns, end_ns,
response_ns, miss`) through a lock-free RAM buffer holding 400,000 records. Nothing touches
the disk during a run.

Two quantities that are **not** interchangeable:

- **Execution time** = `end − start`. Actual CPU time of the job — this is what estimates `C`.
- **Response time** = `end − release`. Includes release latency; relevant for checking
  `response ≤ D`, but it is not `C`.

## 3. Results

### 3.1 Moderate load — 300 s simulated

Standard scenario, 50 vehicles, time-scale 1.0. **Zero failsafe.** 6001 gateway jobs,
**375 deadline misses (6.25%)**.

| Gateway execution time | Value |
|---|---:|
| mean (all jobs) | 54.58 ms |
| p50 (steady state) | 45.5 ms |
| **p90 (steady state)** | **91.3 ms** |
| p99 (steady state) | 267.4 ms |
| max observed | 384.8 ms |

The p99 and max are SUMO's own response variability — the simulator taking longer to answer a
`SIMSTEP` on a step involving, say, the physics of an emergency braking. Not scheduling noise
on our side. The other three tasks stay in the sub-millisecond range.

### 3.2 Sustained load — one simulated hour

A dedicated scenario replaces the one-off 50 vehicles with continuous flows on 10 routes,
3000 veh/h total, so the network stays loaded for the whole hour. The gateway's cost depends
on how many vehicles are present, so a meaningful observed WCET needs sustained load, not a
burst at the start. The flow includes 12 emergency vehicles.

Simulated time reached 3600 s in about **6949 s of real active time** — a ratio of ~1.93×,
consistent with lighter runs. The figure is derived from job counts of three independent
tasks, which agree with each other to within a second.

> Methodological note: the host suspended the virtual machine for several hours mid-run.
> Job counts are proportional to *active* time rather than wall-clock calendar time, and they
> confirm `CLOCK_MONOTONIC` was unaffected — the measurement stands. Subsequent runs were
> protected against suspension.

**Execution time per task:**

| Task | jobs | mean | max | Note |
|------|-----:|-----:|----:|------|
| `traci_gateway` (light ticks) | 35750 | 0.004 ms | 0.70 ms | queue drain only |
| `traci_gateway` (**heavy** ticks, `SIMSTEP`) | 36251 | **139.4 ms** | **534.7 ms** | the cost that matters |
| `watchdog` | 34745 | 0.006 ms | 2.35 ms | |
| `emergency_handler` | 138975 | 0.013 ms | 5.15 ms | |
| `phase_planner` | 13898 | 0.039 ms | 3.07 ms | |

**Gateway deadline misses (D = 100 ms):** 18783 of 72001 jobs (26.09%) — which is
**51.8% of heavy jobs**. Under sustained load, more than half the simulation steps exceed
100 ms.

And still: **zero failsafe** across the whole hour, queues bounded between 15 and 29 vehicles
per intersection, no gridlock, and all 12 emergency vehicles detected and granted preemption.

**Response time and release latency (ms):**

| Task | rel. lat. mean | rel. lat. p90 | rel. lat. max | resp. p50 | resp. p90 | resp. max |
|------|---------------:|--------------:|--------------:|----------:|----------:|----------:|
| `traci_gateway` | 1.51 | 4.80 | 34.5 | 81.8 | 264.8 | 537.2 |
| `watchdog` | 4.22 | 9.37 | 72.6 | 3.64 | 9.38 | 72.6 |
| `emergency_handler` | 3.04 | 6.94 | 109.2 | 2.44 | 6.95 | 109.2 |
| `phase_planner` | 4.20 | 9.31 | 35.7 | 3.63 | 9.35 | 35.7 |

Release latency here reflects **real contention**: the gateway, at the highest priority, has
the lowest latency; the other three show tails up to 35–109 ms. That is exactly the
interference from a gateway with occasionally very long jobs that RTA predicts in section 5.

![Response time distribution per task](figures/response_time_hist.png)

![Response time over the run](figures/jitter_timeline.png)

The jitter timeline shows a **three-band pattern** for the gateway — around 90–100 ms, 190 ms,
and 290–400 ms — rather than a single distribution. It is consistent with a job that, once
late, sometimes has to absorb the work of two or three simulation cycles before catching up.
The bands are stable over time: the system oscillates between them without diverging, which is
the difference between a system under pressure and one that is failing.

![Emergency event timeline](figures/emergency_timeline.png)

The emergency timeline shows the full cycle repeating: detection, preemption of each
intersection in turn as the vehicle approaches — at 29.3 m, 24.5 m, 24.8 m from the respective
stop lines — restoration behind it, and clearing. Functional correctness of emergency handling
does not degrade under sustained load, even while the gateway is accumulating delay.

## 4. Utilisation bound

Using the gateway's p90 at moderate load as nominal `C` (91.3 ms — the typical case, not the
stress case) and T = 100 ms:

```
U = 91.3/100 + 2.35/200 + 5.15/50 + 3.07/500
  = 0.913 + 0.0118 + 0.103 + 0.0061
  ≈ 1.034
```

**U ≈ 1.034 > 1** fails the *necessary* condition for schedulability, well before the
Liu–Layland sufficient bound for n = 4 (≈ 0.757) comes into play.

Using instead the mean of heavy jobs under sustained load:

```
U_gateway = 139.4/100 = 1.394
```

The gateway alone, on average, asks for more CPU than its own period grants it. This is a real
result, not a measurement error.

## 5. Response time analysis

```
R_i = C_i + B_i + Σ_{j ∈ hp(i)} ⌈R_i / T_j⌉ · C_j
```

**Blocking term B ≈ 0**: every critical section is a `memcpy` under a priority-inheritance
mutex — bounded analytically an order of magnitude below the measured execution times.

Using nominal `C` values (gateway at p90):

| Task | Result | |
|------|--------|---|
| `traci_gateway` | R = 91.3 ms ≤ D = 100 ms | schedulable, 8.7% margin — tight |
| `watchdog` | R = 93.65 ms ≤ D = 200 ms | schedulable, 53% margin |
| `emergency_handler` | R = 98.8 ms > D = 50 ms | **miss** |
| `phase_planner` | does not converge below D = 500 ms | **miss** |

Two tasks are schedulable, two are not — already using the gateway's *typical* cost, not its
worst case. A single long gateway job can block a lower-priority task well beyond its nominal
deadline. This is not an analysis error: it follows directly from a gateway cost that is not
tightly bounded under 100 ms.

## 6. Theory against measurement

| Task | RTA prediction | Observed |
|------|----------------|----------|
| `traci_gateway` | schedulable, tight margin | 6.25% misses at moderate load, 51.8% of heavy jobs under sustained load — consistent |
| `watchdog` | schedulable, wide margin | zero critical misses, zero failsafe — consistent |
| `emergency_handler` | **not schedulable** | no emergency preemption ever missed (12/12) — apparently inconsistent |
| `phase_planner` | **not schedulable** | queues always bounded, no gridlock — apparently inconsistent |

## 7. Why the system stays safe when classical RTA says it should not

The central point of this analysis: **the nominal deadline of `emergency_handler` and
`phase_planner` is not the system's real safety constraint.** Setting D = T for those two tasks
is a scheduling convenience — "check again every so often" — not a physical requirement.

The real constraints live elsewhere, with far wider margins:

**The emergency handler's requirement** is not "decide within 50 ms". It is "detect the
emergency vehicle and preempt the intersection before it arrives". The approach-zone logic
builds a margin measured in **seconds** — a 3-second ETA threshold, a 25 m minimum distance.
A polling cycle delayed by 50, 100, or even a few hundred milliseconds is functionally
irrelevant against a 3-second preemption margin. All 12 emergency vehicles confirm it.

**The phase planner's 500 ms** is an optimisation cadence, not a safety deadline. A late
replanning cycle means a green phase slightly longer than necessary — not a blocked
intersection and not a lost command, since commands sit in the queue and are drained on the
next gateway job. Observed queues stayed bounded throughout: the system degrades gracefully
instead of diverging.

**The system's one genuine hard real-time constraint is the watchdog.** Its 1-second threshold
is calibrated to separate "the gateway is responding, just more slowly than usual" — observed
up to 535 ms, always under 1 s — from "the gateway is stuck forever", which is the only real
safety event. On that constraint, across more than two hours of runs: zero false positives,
zero false negatives.

**In short:** the model "activation period = hard deadline" is the wrong model for two of these
four tasks. They are soft/firm tasks whose real safety margin is far wider than their nominal
period. Applying classical RTA with D = T produces a false alarm that two hours of observation
contradict — not because RTA is the wrong tool, but because the deadline handed to it did not
represent the system's real timing requirement.

Choosing the right deadline turns out to be a modelling decision, and it deserves the same
scrutiny as the code.

## 8. Known limits and future work

1. **The measured gateway cost is inflated by the test environment.** On native hardware
   without virtualisation, the same TraCI roundtrip measured **under 5 ms** — two orders of
   magnitude less. The Linux guest used for the definitive measurements shares CPUs with its
   host, which is unlikely to represent a real embedded deployment target. A meaningful number
   for real hardware requires real hardware.
2. **The blocking term was not measured directly**, only bounded architecturally.
3. **U > 1 even in the nominal case** says that on this platform the gateway consumes more CPU
   than a fixed-period model grants it. Not a code defect: a limit of applying a fixed-activation
   model to a task whose cost depends on an external component's response time.
4. **An unimplemented improvement**: an explicit circuit breaker in the gateway — skipping a
   sensing cycle when the previous one already exceeded a threshold — could limit the backlog
   behind the three-band pattern, at the cost of staler sensing on those cycles. Left out
   deliberately: the data show the system stays safe without it, and the change would alter the
   measured behaviour enough to deserve a fresh verification run.
