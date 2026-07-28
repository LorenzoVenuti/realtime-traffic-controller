# Architecture

How the controller is put together, and why it was rebuilt once.

## The constraint that shapes everything

The controller talks to SUMO over **TraCI**, which is a single-client, strictly sequential
protocol: one command at a time, one answer at a time. Any design where several threads
talk to the simulator directly is a design where those threads serialise against each
other, whether or not that serialisation is visible in the code.

Time model: the controller acts as the **pacer** of the simulation. It advances SUMO by
0.1 s of simulated time every 100 ms of wall-clock time, so simulated time and real time
stay in a fixed, known relation — otherwise no timing measurement would mean anything.

## The first design, and why it was wrong

Three tasks performed TraCI I/O inside a global mutex with no priority inheritance.

It ran. It also had two defects that are invisible until you try to *analyse* it:

1. **Unbounded priority inversion.** A low-priority task holding the mutex could be
   preempted by an unrelated medium-priority task, delaying a high-priority task for an
   interval with no upper bound.
2. **No computable blocking term.** Response-time analysis needs `B`, the longest time a
   task can be blocked by lower-priority tasks. With a whole TraCI roundtrip inside the
   critical section, `B` depended on network and simulator behaviour — not something you
   can bound honestly.

The second point is the one that mattered. A system you cannot analyse is a system whose
timing guarantees are an opinion.

## The rebuild: a gateway as sole owner

One task, `traci_gateway`, owns the socket. Nobody else performs I/O. It is the software
analogue of the **Priority Ceiling Protocol**: instead of many tasks contending for a
resource, the resource has a single custodian at the ceiling priority.

```
   emergency_handler ─┐
   phase_planner ─────┼──▶ [ priority command queue ]──▶ traci_gateway ──▶ SUMO
   watchdog ──────────┘                                       │
                                                              ▼
                                                     [ world snapshot ]
                                                  (PTHREAD_PRIO_INHERIT)
```

The gateway does two things every period: it publishes a **snapshot** of the world state,
and it drains a **priority-ordered command queue**. Every other task reads the snapshot and
posts commands.

What this buys: every remaining critical section is a `memcpy`. The blocking term becomes
small, constant and directly measurable — which is what makes the analysis in
[analysis.md](analysis.md) possible at all.

A second gain, almost free: TraCI **subscriptions** for detectors and phases replaced about
30 explicit GET calls per cycle with zero additional roundtrips.

## Task set

| Task | Period | Deadline | Priority | Role |
|------|--------|----------|----------|------|
| `traci_gateway` | 50 ms | 100 ms | 90 | Sole owner of the socket; publishes snapshot, drains queue |
| `watchdog` | 200 ms | 200 ms | 85 | Heartbeat supervision, failsafe latch |
| `emergency_handler` | 50 ms | 50 ms | 80 | Detects the emergency vehicle, requests green |
| `phase_planner` | 500 ms | 500 ms | 50 | Ordinary phase planning |

Rate Monotonic priorities on `SCHED_FIFO`, all threads pinned to one core with
`pthread_setaffinity_np`. The pinning is not an optimisation: it is what makes uniprocessor
response-time analysis applicable, and measurements repeatable.

Note the gateway's deadline: **D = 100 ms with T = 50 ms**. The task is released every
50 ms, but an actual simulation step towards SUMO happens every *second* activation. An
earlier version modelled it as D = T = 50 ms and reported a 50% deadline miss rate that was
an artefact of the model, not of the system. Correcting the model brought it to 6.25%,
which is a genuine residual consistent with SUMO's own variability.

Getting this wrong in the safe direction — reporting misses that are not there — is how you
find out that the model deserves as much scrutiny as the code.

## Shared resources

| Resource | Protection | Writers | Readers |
|----------|-----------|---------|---------|
| World snapshot | mutex, `PTHREAD_PRIO_INHERIT` | gateway | planner, emergency, watchdog |
| Command queue | mutex with priority inheritance + condvar | planner, emergency, watchdog | gateway |
| TraCI socket | exclusive ownership, no lock | gateway | gateway |
| Heartbeat counters | atomics (`stdatomic.h`) | all tasks | watchdog |

No task ever holds more than one lock at a time, so deadlock is impossible by construction
rather than by inspection.

## Failsafe

Every real-time task increments an atomic heartbeat on each job — free, no extra dependency.
The watchdog compares each registered task's heartbeat against the value seen at the previous
check. If it has not advanced for longer than `max(3 × task period, 150 ms absolute)`, the
failsafe fires: an all-red command is queued at maximum priority for every intersection.

It is a **latch**. Once active, the gateway rejects every subsequent non-failsafe phase
command. There is no automatic recovery, deliberately: a controller that re-enables itself
after an anomaly it did not diagnose is worse than one that stays safe.

The absolute 150 ms floor exists because of a real bug. At reduced time-scale the periods
shrink proportionally, and a threshold expressed only in periods can drop below the operating
system's own scheduling noise — producing a failsafe with nothing wrong.

The watchdog does not supervise itself: a blocked watchdog cannot detect that it is blocked.

### A known limit, stated rather than hidden

If the **gateway itself** stalls, the failsafe command cannot execute — nobody drains the
queue, because the gateway is by design the only one who can.

The watchdog still detects and logs the stall, but the correct fix lives at **process level**,
not thread level: an external supervisor (`systemd` with `Restart=on-failure`, or an
equivalent) that restarts the controller. Handling this case inside the watchdog would mean
giving a second task access to the socket — reintroducing exactly the concurrent access the
whole architecture exists to prevent.

Fixing a failure mode by breaking the invariant that prevents a worse one is not a fix.

## Observability

Live telemetry is written to shared memory with atomic stores, and read by a **separate
process** — never by an internal thread. An instrument that perturbs the system it measures
is not an instrument. The dashboard can be started, stopped or crash without any effect on
the controller's timing.

Per-job records (`task, job_id, release, start, end, response, miss`) are buffered in RAM and
flushed at the end of the run: no disk I/O on real-time paths.

## Testing hook

`--freeze-task <name>@<seconds>` deliberately stalls a task, so the failsafe path can be
demonstrated and verified on demand instead of being argued about on paper.
