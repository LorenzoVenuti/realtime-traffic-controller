# Bugs worth writing down

> Sections 1–5 preserve historical 0.1.0 material; section 6 records the December 3, 2026 planner correction. Current role priorities, timing contracts, convoy behavior and proof limits are in [the timing model](analysis.md) and [version 0.2 validation](CONVOY_VALIDATION.md). Earlier RM/WCET/hard-guarantee or measurement claims below retain their original scope.

Every one of these was found by observation, not by reasoning about the code. Three of the
first five appeared **only after changing the execution environment or the time scale** — which is
itself the lesson: a real-time system tested in one environment has been tested in one
environment.

---

## 1. The first intersection was never preempted

**Symptom.** The emergency vehicle crossed the *first* intersection with no preemption while
approaching. Intersections 2 and 3 were preempted correctly. On a project whose headline
feature is anticipated emergency green-waving, missing the first intersection is the most
visible failure possible.

**Diagnosis.** Instrumenting the emergency task to print position, speed and ETA every cycle
showed the vehicle's position on the entry edge reaching **at most 69.4 m** — while the code
used a **hardcoded 80 m**, the node-to-node distance read from the network definition.

`netconvert` shortens drivable lanes to make room for intersection geometry, so the real lane
is about 70 m. With the length overestimated, `remaining = 80 − pos` stayed around 10 m even
right at the stop line, and `ETA = remaining / speed ≈ 3.41 s` **never dropped below the 3.0 s
threshold** before the vehicle left the edge.

Intersections 2 and 3 worked only because the vehicle stopped in a queue there, driving speed
to zero and triggering a fallback branch. **They worked for the wrong reason** — which is worse
than not working, because it hides the defect.

That same fallback (`speed ≤ 0.1 → preempt immediately`) also caused a spurious preemption at
spawn: a freshly created vehicle has speed 0 while sitting 64 m away.

**Fix.** Query the **real lane length** from the simulator, cached per lane. Read it in the
gateway, since it is the only task allowed to do I/O — preserving the invariant the whole
timing analysis rests on. Then replace the pure-ETA test with an **approach zone**: preempt
when `remaining ≤ max(ETA_threshold × speed, minimum_distance)`. The temporal criterion
dominates while moving, the distance criterion when stopped near the line.

Any hardcoded length — 80 m or 70 m — would have been fragile and tied to one topology.

| | Before | After |
|---|---|---|
| Preemption at intersection 1 | **never** | at 29.3 m from the stop line |
| Spurious preemption at spawn | yes | eliminated |
| Intersections 2 and 3 | yes, but by accident | at 25 m, by design |

---

## 2. The watchdog could have fired during startup

**Problem.** The watchdog set each task's time baseline at **registration**, which happens
before the threads start. On a heavily loaded system, a slow thread start could in theory be
counted as a stall and trigger a spurious failsafe.

Never observed in practice — zero false positives across all tests — but a latent correctness
defect in a safety-critical component is worth fixing before it becomes an observed one.

**Fix.** While a task's heartbeat is still zero, the watchdog keeps its baseline fresh instead
of measuring a stall. No detection coverage is lost: every task's first job is fast by
construction.

---

## 3. False failsafe at reduced time-scale — and a wrong diagnosis first

**Symptom.** The comparison harness runs the controller at `--time-scale 0.1` to speed up
tests. Under it, the controller delivered only 6–21 vehicles out of 51, with waits up to 200 s,
and **different results between identical runs with the same seed**.

**First diagnosis — wrong.** The hypothesis was that `setPhase` does not persist on a SUMO
`static` program under congestion, because the program keeps its own absolute clock and
"corrects" phases forced early. Plausible, and a change was made based on it.

**Empirically falsified**: with the change applied, the symptom was identical. So that was not
the cause. The change was kept anyway — harmless and conceptually right, the RT controller
being the only authority on green — but it fixed nothing.

**Real diagnosis.** Logging every phase read on every step, and every command actually executed
by the gateway, showed **zero commands executed** across an entire run while the planner kept
queueing them.

`--time-scale 0.1` shrinks every task period proportionally: the gateway goes from 50 ms to
5 ms. A stall threshold expressed as "3 task periods" therefore fell to a few milliseconds —
**below the operating system's own scheduling noise**. The watchdog read noise as a stuck task
and fired. Since the failsafe is a latch, the gateway then silently ignored every non-failsafe
command for the rest of the run, freezing the lights exactly where they were.

That also explains the non-reproducibility: it depended on the random instant when OS noise
crossed the threshold.

**Fix.** An absolute floor on the stall threshold, independent of time-scale:
`max(3 × period, 150 ms)`. It does not weaken detection of a genuine stall — a task that is
truly stuck stays stuck, so it crosses any finite threshold.

**The lesson is the diagnostic error, not the bug.** The first hypothesis was reasonable, and
it was presented as a diagnosis *before being falsified*. The right method — eventually
applied — is to instrument the causal chain end to end (command queued → command executed →
effect observed) rather than stopping at the first explanation compatible with the symptom.

---

## 4. 150 ms was not enough either, once running on Linux

**Symptom.** On the first real Linux environment with `SCHED_FIFO` genuinely active, the
watchdog fired a false failsafe **within the first second** — despite the absolute floor added
in the previous fix.

**Diagnosis.** Two distinct phenomena, both genuine:

1. The gateway's **first real job**, which establishes all ~30 subscriptions at once, costs
   significantly more on a virtualised guest than on native hardware. A one-off startup cost,
   not a stall — and the fixed 150 ms floor left no room for it.
2. Even excluding startup, a **genuine stall above 150 ms** appeared later in the run,
   coinciding with a simulator log about a vehicle's emergency braking. The gateway's response
   time includes however long SUMO takes to answer a step, which varies with the physics of
   that step. Not governed by our scheduling at all.

**Fix.** A **startup grace period** of 2 s before the watchdog evaluates a task at all — a
standard pattern in real watchdogs, for exactly this reason — and the absolute floor raised
from 150 ms to **1 s**.

**Why this is not just moving the threshold until the symptom disappears.** Both values come
from concrete observations on the target platform. The 150 ms floor had been tuned, implicitly,
on the faster behaviour of native hardware; the Linux environment revealed it had never been
validated in the environment the watchdog was designed for. That gap is exactly what running
on the real target is supposed to expose.

---

## 5. The deadline model was wrong, and it reported failures that did not exist

**Symptom.** A 300-second run on Linux reported a **50% deadline miss rate** for the gateway —
half of all jobs. No functional problem accompanied it: zero failsafe, queues bounded, emergency
handling correct.

**Diagnosis.** The gateway was modelled as `D = T = 50 ms`. But the thread wakes every 50 ms
only to drain the command queue — negligible work — while the actual simulation step towards
SUMO happens every **second** activation, at a natural cadence of 100 ms.

So half the jobs were being measured against a deadline that did not apply to them. The system
was fine; the model was not.

**Fix.** Separate the two concepts explicitly in the code: `period_ns` = 50 ms drives release
and scheduling, `deadline_ns` = 100 ms drives deadline accounting. The miss rate dropped from
50% to **6.25%** — a genuine residual, consistent with the simulator's own variability.

**Why it matters more than it looks.** A measurement that reports failures that are not there
is not conservative, it is broken: it hides the real ones in the noise and it costs credibility
when someone checks. The model deserves the same scrutiny as the code, and this project spent
a while trusting a number that came from a wrong assumption rather than a wrong system.

---

## 6. The planner counted a red approach as the active green

The December 3 endurance run completed 1,110 of 1,224 trips; all 114 missing arrivals were ordinary vehicles departing from the south entry. The final snapshot contained only 18 active vehicles, while recorded insertion delays reached 1,279.1 simulated seconds. Those observations exposed an accumulating entry queue.

The compiled topology grouped south with west in phase 0 at intersections 1 and 3. In the actual network, south uses controlled links 4–7, which are red in phase 0 and green in phase 2. East was assigned to phase 2 even though its main service phase is 0. As a result, south's red queue could prolong phase 0, and the same queue could shorten its actual green phase after the minimum duration.

The correction assigns west/east to phase 0 and south to phase 2. A regression compiles the real configuration and checks all four intersections against the independent SUMO XML. Always-green right turns do not determine the main service group. No lock, I/O, deadline, vehicle demand or simulation endpoint is changed. The [timing analysis](analysis.md) records the functional replay separately from the original timing failures.

---

## The pattern

Bugs 3, 4 and 5 have the same shape: **the code was fine, the assumptions about the environment
were not.** Reduced time-scale broke a threshold expressed in periods; a virtualised guest broke
a threshold tuned on native hardware; a two-cadence task broke a single-period deadline model.

Those three were found by changing the execution conditions. Bug 6 adds a model-consistency lesson: validate the planner against the controlled links actually loaded by the simulator, rather than trusting matching comments or short successful runs.
