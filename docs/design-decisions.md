# Design decisions

> Historical 0.1.0 material. Current role priorities, timing contracts, convoy behavior and proof limits are in [the timing model](analysis.md) and [version 0.2 validation](CONVOY_VALIDATION.md). Earlier RM/WCET/hard-guarantee or measurement claims below retain their original scope.

Every choice below was made once, on purpose, with a reason. The discarded alternatives are
kept because a decision without its rejected options is just a preference.

## The turning point

After the bring-up phase the system worked: three tasks, TraCI calls, phases changing,
emergency vehicle handled. Then came the question that changed the project:

> The bottleneck is no longer making the system *work*. It is making it **defensible** as a
> real-time system.

Everything after that follows from taking that sentence seriously.

## Blocking defect: I/O inside a global mutex

All three tasks performed TraCI roundtrips — including a full simulation step — inside a
default mutex with no priority inheritance.

Consequences, in order of severity:

1. Tasks were serialised in practice, so `SCHED_FIFO` priorities bought almost nothing.
2. The emergency handler could block behind a lower-priority task holding the mutex for an
   entire simulation step: **unbounded priority inversion**, precisely the failure priority
   inheritance protocols exist to prevent.
3. The blocking term `B` was not computable, because it depended on network and simulator
   timing. No computable `B` means no honest schedulability analysis.

**Decision:** a single `traci_gateway` task owning the socket — resource server pattern, the
software analogue of the Priority Ceiling Protocol — publishing a state snapshot and draining
a priority command queue, with priority-inheritance mutexes on what remains.

**Rejected:** simply splitting "state mutex" from "socket mutex". It does not work, because
TraCI is single-client and sequential regardless. **The serialisation is unavoidable and has
to be managed, not hidden.** Splitting the locks would have hidden it while leaving the
inversion in place.

## Emergency detection: polling → subscriptions

The first version queried every vehicle ID every 50 ms — an O(n) sequence of TCP roundtrips,
and conceptually a controller with a god's-eye view of the network, which no embedded
controller has.

**Decision:** TraCI subscriptions, so detector and phase data arrive attached to the step
response in a single roundtrip. About 30 explicit GET calls per cycle became zero additional
roundtrips.

Two gains at once: worst-case execution time drops, and the design becomes defensible as a
*simulated V2I receiver* rather than an omniscient observer.

## Scheduling: Rate Monotonic, not EDF

**Decision:** Rate Monotonic priorities on `SCHED_FIFO`, single core via CPU affinity.

**Why not EDF:** POSIX does not expose it without `SCHED_DEADLINE`, which is Linux-specific
and outside what the platform guarantees. RM is analysable with standard tools and available
everywhere the code has to run.

**Why a single core:** not an optimisation — it is what makes uniprocessor response-time
analysis applicable in the first place, and measurements repeatable. An analysis whose
assumptions the runtime violates is decoration.

One deliberate exception to RM: the gateway runs at ceiling priority because it performs I/O
for everyone. A delay there delays every task, so it must be able to preempt anyone.

## One language: C11 throughout

**Decision:** everything in C11 with a Makefile. The early Python baseline was deleted, plots
are generated with gnuplot, tooling is shell.

**Why:** the domain being demonstrated is POSIX threads and real-time scheduling in C. A mixed
stack would have added dependencies and a second toolchain without adding anything to the
argument being made.

**Rejected:** CMake — extra machinery for a project with two binaries.

## The simulator stays SUMO

**Rejected:** writing a custom traffic simulator. It is an orthogonal project: it would consume
the entire budget and produce a worse simulator, while adding nothing to the real-time analysis
that is the actual subject.

Accepting SUMO also means accepting its constraint — single-client sequential TraCI — which is
what shaped the architecture. Constraints you cannot remove are constraints you design around.

## Failsafe: a latch, with no automatic recovery

**Decision:** once the all-red failsafe fires, the gateway rejects every subsequent non-failsafe
command. Recovery requires a restart.

**Why:** a controller that re-enables itself after an anomaly it never diagnosed is more
dangerous than one that stays safe and stops. Automatic recovery would be a feature only if the
system could establish that the cause is gone — it cannot.

**Not implemented:** flashing yellow instead of solid red. It needs a task dedicated to periodic
toggling; the cost/benefit did not justify it.

## Scaling to eight intersections: dropped

**Decision:** dropped deliberately, with the sizing document kept as reference.

**Why:** more intersections would have multiplied the same real-time structure without adding
anything *analysable* — the same task set, the same protocols, more instances. The budget went
into instrumentation and measurement instead, which is where the substance was.

Saying no to work that looks impressive but adds nothing is a decision too, and it is worth
recording as one.

## Observability: a separate process, never a thread

**Decision:** live telemetry goes to shared memory with atomic stores, read by a separate
dashboard process.

**Why:** an instrument that perturbs the system it measures is not an instrument. An internal
thread would have added scheduling load and a shared resource to the very system whose timing
is under examination. The dashboard can start, stop or crash with no effect on the controller.

Same reasoning for per-job logging: buffered in RAM, flushed at the end of the run, never disk
I/O on a real-time path.

## Testing hook in the shipped binary

**Decision:** `--freeze-task <name>@<seconds>` deliberately stalls a task on demand.

**Why:** the failsafe path is the one piece that must work and is hardest to observe naturally.
A mechanism that can be triggered on purpose can be verified and demonstrated, instead of being
argued about on paper.
