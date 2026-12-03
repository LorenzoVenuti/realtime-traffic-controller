# Timing model and proof boundary

Updated: 3 December 2026 with capture-readiness and I/O diagnostics; the version 0.2.0 traffic/deadline contract is unchanged. Ordinary traffic optimization uses best-effort service. Emergency response has explicit monitored deadlines; native hard-real-time schedulability remains conditional.

## Tasks and dependencies

| Task | Period / deadline | Priority | Behavior |
| --- | --- | ---: | --- |
| Watchdog | 200 / 200 ms | 95 | Periodic heartbeat monitoring |
| Emergency handler | 50 / 100 ms | 94 | Bounded CPU-only decision and admission for two priority vehicles |
| Gateway | 50 / 100 ms | 93 | Single socket owner; self-suspending simulation, sensing and actuation |
| Planner | 500 / 500 ms | 90 | Best-effort ordinary traffic optimization |

Priorities follow roles. Snapshot/queue PI mutexes cover bounded memory operations, with no socket call, sleep, join or signal-clearance wait under a shared mutex. The decision core has fixed arrays for two vehicles and four intersections. Four critical slots admit at most one queued/active transition per intersection, separate from 32 ordinary slots and four reserved red slots.

Each known priority vehicle has an identity and monotonically advancing route position. An active reservation is shared until all known vehicles are beyond the junction, including internal-edge occupancy. A follower does not require another SET_PROGRAM when the active green already serves it. A third simultaneous priority vehicle, unsupported/backward route, duplicate identity, expired request or excessive hold faults explicitly. Restoration uses the same clearance/readback path as activation.

At nominal speed, handler/watchdog preserve their original releases while their deadlines hold. After a critical miss, failure is latched and subsequent abandoned activations are counted as cancellations. Gateway/planner resynchronization remains visible as skipped releases. Preserving or cancelling releases does not remove a timing violation or establish schedulability.

## Request timing

Decision/admission is limited to 100 ms from the triggering snapshot, first confirmed actuation to 500 ms after admission, and final confirmation to 5 simulated seconds plus an origin-relative wall limit of `5 * time_scale + 1` seconds. Compatible states can be retained; other changes confirm at least 3 simulated seconds of yellow and 1 of all red. SUMO progress continues while the state machine waits. A matching late readback cannot become timely success.

TraCI's 250 ms transaction and 500 ms cycle failure caps are not successful-service bounds within the gateway's 100 ms job deadline. A socket failure can prevent red delivery. Snapshot publication is the decision origin rather than physical dispatch or arrival, and no camera/dispatch-center input is implemented.

## Missing bounds

A complete proof requires target-specific CPU WCET C, PI blocking B, release/dispatch jitter J, memory/cache/page-fault behavior, instrumentation/fault-reporting tail and external SUMO/TraCI progress. None is supplied by a finite observed maximum. D>T for handler/gateway and the gateway's self-suspensions require an applicable analysis; a simple utilization test is insufficient.

Job response includes original-release lateness and wall waits. `cpu_ns` measures thread CPU, while `simstep_roundtrip_ns` includes external waits. Record preparation is included; the final instrumentation/reporting tail remains outside a justified bound. `resynced_releases` and `cancelled_releases` have separate meanings. Stage traces and immutable command results permit checks beyond exit status.

New records append absolute `sleep_enter_ns` and `previous_end_ns`, plus the actual configured period/deadline. Their difference measures the preceding record/counter/telemetry tail up to the userspace timestamp immediately before the sleep call. Kernel timer arming requires separate trace evidence; a preemption between that timestamp and the syscall remains possible. These timestamps do not silently redefine completion or prove a worst-case bound. `--rt-cpu` selects the common Linux worker CPU before creation. Strict FIFO startup verifies actual policy, requested priority and single-CPU affinity. Worker kernel names distinguish scheduler traces.

## Isolated wake-up observations, 1 December

On the current Linux 6.8.0-151-generic ARM64 VM, the buffered FIFO:94 isolated probe collected 12,000 samples at 50 ms on vCPU 0. Maximum wake delay was 7.806737 ms; no sleep entry was late and no wake exceeded the 100 ms comparison reference. The probe writes no CSV inside its periodic loop and locks its sample buffer in RAM.

A separate 12,000-job experiment using the real task helper/logger and an empty handler body reproduced one miss and two cancelled releases. Job 1906 woke 126.862986 ms late. Its pre-sleep userspace timestamp was 49.105562 ms before release; the preceding completion-to-pre-sleep tail was 0.000417 ms. Post-start elapsed time was 0.583919 ms, including 0.004709 ms of CPU time. The maximum preceding tail over that run was 0.195126 ms.

For this activation, preceding bookkeeping up to the pre-sleep timestamp, SUMO and emergency decision logic do not explain the delay. The exact kernel timer-arm boundary was not captured in that run. Different outcomes between finite runs are not causal proof. A successful isolated probe is not controller acceptance, and VM observations do not bound host CPU availability.

A separate traced 12,000-job run had no misses; its largest wake delay was 17.831268 ms. For that activation the kernel trace confirms timer arming before release, a 17.741562 ms late timer callback, 0.065291 ms between runnable and scheduling-in, and 0.013916 ms from scheduling-in to the userspace start timestamp. No lost trace records were found. This identifies the timer-delivery boundary for this sub-deadline outlier, not the physical cause of the earlier untraced 126 ms miss. The raw capture is preserved together with a separate export-recovery record: the original root/user file-ownership export failure is not erased.

Moving the untraced empty runtime to vCPU 3 did not solve the problem: 12,000 jobs had three misses and 14 cancelled releases, with wake delays of 101.453607, 126.362198 and 106.689782 ms. A CPU choice inside the guest is not a physical host CPU reservation.

A same-vCPU SCHED_OTHER background-load experiment also failed: one miss, six cancelled releases and a 240.885045 ms late start, followed by 0.006833 ms elapsed/0.003208 ms CPU. The background workload was stopped and the temporary capability removed. Artificial load is a diagnostic condition, not an accepted remedy.

An independent 600-second `rtla timerlat` user-thread observation on vCPU 3 with a 100,000 us stop threshold did not reproduce a threshold crossing. It reported `tracing_max_latency=45446` (microseconds, or 45.446 ms); no stop-triggered trace file was created. Tracefs maximum-latency units are documented in [Linux ftrace](https://docs.kernel.org/6.8/trace/ftrace.html#the-file-system). This different observation does not invalidate the original missed deadlines or establish a cause for them.

The first December 1 nominal controller run passed its 600-second acceptance checks: 124/124 arrivals, all 12 critical transitions confirmed, and zero misses, skipped or cancelled releases across all four tasks. The handler, gateway and watchdog nevertheless had nearly coincident late starts of 49.461242, 49.035465 and 48.737755 ms at about 185.4 seconds. This is compatible with a shared platform delay, without proving its origin. The host command used a temporary `caffeinate -i` assertion against idle system sleep; the host remained interactive and unreserved. A successful repetition does not erase the other failures or identify which condition changed the outcome.

The second 600-second nominal run failed the gateway criterion: job 3929 responded in 168.785264 ms, comprising 10.192757 ms before start and 158.592507 ms after start. The `SIMSTEP` call accounted for 158.017009 ms; the guest thread clock recorded 92.739042 ms of CPU time. These records do not distinguish individual socket/parse/kernel/host contributors within that call. Five gateway releases were skipped: one after a 53.610025 ms late start, three after the missed job, and one after a separate 52.563380 ms `SIMSTEP`. Handler, watchdog and planner had zero misses/skips/cancellations. All 124 vehicles arrived and all 12 critical transitions met their checked envelopes. The campaign stopped at this failure, removed its temporary capability successfully and did not run the gated one-hour case.

The separately authorized temporary PREEMPT_DYNAMIC `full` comparison collected 12,000 empty-runtime jobs on vCPU 3. It recorded 26 misses, 121 cancelled releases and a maximum wake delay of 407.218214 ms. The largest response was 473.426629 ms, including time after start; even the empty runtime is not immune to interruptions during record preparation. This is a counterexample to treating generic `full` preemption as a sufficient remedy. It is not a matched performance comparison: host conditions were interactive and uncontrolled, and no causal increase in failures is inferred from the counts. The runner restored `voluntary`, independently read back afterward, and removed its temporary capability successfully. No experiment processes or temporary capabilities remained at final inspection.

The remaining diagnostic boundaries are the cause of the rare critical late starts and the components inside an anomalously long `SIMSTEP` call. No speculative scheduler, timeout or queue change is presented as a fix. Native target CPU availability, memory residency and external progress still require controlled validation; more RAM in a future host does not itself establish these bounds.

## December 2 diagnostic preparation

A 2,400-job traced empty-runtime run reproduced one critical miss and two cancelled releases. Job 158 woke 129.282458 ms late and used 0.003833 ms of guest-accounted CPU afterward. However, the first available trace event was 8.267574175 seconds after job zero, later than this missed activation. No lost events were reported, but that does not establish coverage of the missed job. The previous fixed 300 ms recorder-start delay did not establish capture readiness. The new recorder waits for an explicit perf enable acknowledgement; this change was subsequently verified on Linux on December 3.

The same trace covered a later timely outlier: job 2335 woke 20.933710 ms late, with a matched timer armed 49.817379 ms before release, a 20.883295 ms late callback, 0.026583 ms runnable-to-CPU delay and 0.012791 ms until the userspace start timestamp. This observation does not attribute the earlier uncovered critical miss.

A subsequent host observer collected 120 memory-counter samples over 119.020915 seconds. At 16,384 bytes per page, it recorded 7,047,331,840 swap-in bytes and 5,569,396,736 swap-out bytes. Its interval began approximately 16.56 seconds after the critical miss according to coarse guest wall-clock mapping; host/guest clock offset and transport uncertainty were not bounded. Thus it establishes substantial host paging in an overlapping part of the experiment, not paging during that individual miss. The user subsequently authorized new observations on December 3; their host conditions are recorded separately below.

Optional I/O diagnostics now distinguish SIMSTEP readiness, send and receive elapsed time, preserving failed exchanges in fixed-memory evidence. The 68-test suite passes on macOS, and static analysis of all four changed C modules is clean. Two accelerated integration cases pass: normal traffic completes 51/51 arrivals; the injected stall terminates as expected and retains a failed exchange with 252.022 ms readiness time, 14 sent bytes and no received bytes. These are functional/evidence checks, not nominal timing acceptance. Subsequent December 3 Linux checks and nominal observations are recorded below.

## December 3 Linux verification

All 68 focused tests pass on Linux. All eight accelerated functional cases pass with I/O diagnostics enabled. The police/follower and two-ambulance cases pass on their first attempts. The long convoy first stops during gateway initialization at its first SET_PROGRAM and produces no job/command CSV. Its original logs remain preserved; a targeted repeat passes with 124/124 arrivals and all 12 critical transitions confirmed. The first attempt has no errno/syscall trace, so its root cause is not established and the successful repeat does not erase it.

A short real perf smoke test verifies the readiness acknowledgement before the first release and collects all 120 jobs. The first 600-second nominal observation starts 232.724 ms after the acknowledgement, captures 576,937 perf samples without lost records, completes 124/124 arrivals and confirms all 12 critical transitions. No task misses, skipped releases or cancellations occur in that observation.

| Run | Jobs | Misses | Skipped | Cancelled | Checked acceptance |
| --- | ---: | ---: | ---: | ---: | --- |
| nominal-diagnostic/nominal-1 | 28200 | 0 | 0 | 0 | Passed |
| followup-campaign/nominal-1 | 28200 | 0 | 0 | 0 | Passed |
| followup-campaign/nominal-2 | 28200 | 0 | 0 | 0 | Passed |
| followup-campaign/sustained-3600s | 169208 | 0 | 2 | 0 | Failed or incomplete |

In the first nominal observation, the maximum handler/gateway/watchdog/planner responses are 31.787/47.411/31.938/31.297 ms. The longest SIMSTEP lasts 41.107 ms: 41.003 ms in readiness, 0.083 ms sending, 0.016 ms receiving and 0.006 ms outside those calls. These components are elapsed time, not external CPU execution. All 6,000 I/O exchanges succeed. The largest handler wake delay is 31.783 ms; its timer was armed 48.882 ms before release, its callback is 30.733 ms late, runnable-to-CPU delay is 1.045 ms and the following userspace timestamp takes 0.002 ms. This identifies the guest-visible boundary of a timely outlier, not a physical host cause.

Host observation begins before the SSH launch and collects 598 valid samples across 603.537 seconds for the first nominal run: 1,999 swap-in pages (32,751,616 bytes) and zero swap-out pages. The host remains interactive and unreserved. Guest wall-clock offset after VM resume was not bounded before launch; later clock agreement cannot retroactively establish per-job host correlation. One earlier launch fails because UTM is paused and records no timing samples; it is retained separately from the fresh completed run.

Periods, deadlines, traffic policy, transaction/cycle budgets and kernel preemption mode are unchanged. Strict startup reads back FIFO priorities 95/94/93/90 on vCPU 0. Cleanup removes temporary capabilities and checks for remaining test processes; voluntary is verified. These traced finite VM observations do not prove a hard-real-time bound or that the historical rare failures are fixed. Raw captures, source hashes, host samples and startup failures remain local in artifacts/timing-2026-12-03/.

The endurance case uses 1,200 ordinary vehicles and 24 priority vehicles in twelve pairs. It fails its original all-arrivals criterion: 1,110/1,224 vehicles arrive. All 24 priority vehicles arrive; independent post-run subchecks confirm 72/72 critical transitions within their original deadlines and 36 restorations after both pair members clear. These subchecks do not relabel the overall failed experiment.

All 169,208 recorded jobs meet their deadlines. The gateway skips two releases, while the other tasks have zero skips or cancellations. Gateway job 33895 starts 78.650197 ms late and finishes 3.035054 ms afterward (81.685251 ms response). Job 68683 starts 50.281446 ms late and finishes 3.994797 ms afterward (54.276243 ms response). Both meet their 100 ms deadlines but complete after the next 50 ms release; the configured best-effort resynchronization advances past one release in each case. The skipped releases are not caused by long job bodies in these observations.

The timer/scheduler trace now covers both events without reported loss. For job 33895 the timer is armed 49.959156 ms before release, its callback is 78.194041 ms late, runnable-to-CPU delay is 0.421240 ms and the following userspace timestamp takes 0.033291 ms. For job 68683 the timer is armed 49.958398 ms early, callback delay is 2.412129 ms, runnable-to-CPU delay is 47.806817 ms and the following timestamp takes 0.036667 ms. This separates a guest-visible timer-delivery delay from a guest-visible dispatch delay; the physical host/kernel/hypervisor cause remains unproven. All 36,001 I/O exchanges succeed; maximum measured SIMSTEP elapsed time is 23.139832 ms.

The 114 missing arrivals are ordinary vehicles on the south-to-west/north/east routes (39/38/37). Recorded insertion delays reach 1,279.1 simulated seconds. The final snapshot has 18 active vehicles, consistent with another 96 still waiting to enter; those pending identities were not directly recorded. The result exposes sustained south-entry congestion under this workload, without establishing whether demand/capacity, lane interactions or the planner policy is the root cause. Do not repair acceptance by increasing the simulation endpoint or changing the expected-arrival count.

The two ten-minute repetitions and the endurance run share host observation from before launch: 4,751 samples over 4,814.299 seconds, 3,716 swap-in pages and zero swap-out pages. No per-job physical host cause is established. Cleanup independently confirms no remaining measurement processes, temporary capabilities or control FIFOs; voluntary remains selected. Raw records and the original failed validation are unchanged. The per-task counters, partial emergency audit and trace/I/O attribution remain in validation-summary.json, endurance-audit.json and the offline report.

## Observation scope

[Convoy validation](CONVOY_VALIDATION.md) distinguishes the historical 37-test baseline from the expanded diagnostic suite, three pair/long scenarios, original fault regressions and nominal VM experiments. The default functional observation window is 600 simulated seconds; task/request deadlines remain unchanged. SUMO may delay insertion, so scheduled and actual pair gaps are recorded separately.

The published July/August and local 27 November single-vehicle datasets remain historical evidence for their original source, not measurements of version 0.2.0. Matched traffic-performance comparisons, native timing/progress bounds and physical road-clearance certification remain open. The dashboard samples application states rather than a kernel scheduling trace.

## December 3 planner phase-group correction

The controller's hardcoded main service groups at intersections 1 and 3 disagreed with the measured SUMO network: phase 0 serves west/east, and phase 2 serves south. The former configuration counted south as current during phase 0, although all of its controlled links 4–7 were red, and counted east as current during phase 2. This could prolong the wrong phase and shorten south's actual green after the minimum duration.

The correction changes only those two topology entries. A regression compiles the actual topology and derives the service phases from the network, detector and signal-program XML, ignoring turns that stay green in both main phases. It fails on all four incorrect east/south assignments before the fix and passes afterwards. All 69 focused tests pass on macOS and Linux; clean builds and Clang analysis of the topology module pass. There are no new locks, threads, runtime branches or exported symbols; the existing queue-contention/shutdown checks pass.

A matched Linux SUMO 1.18.0 functional replay uses the original 1,224-vehicle route file, seed 123, 3,600 simulated seconds and time scale 0.03 for both variants. An additional SUMO summary output records running and pending insertion counts. The unchanged replay completes 1,119/1,224 arrivals, with 19 still running and 86 waiting for insertion; south's maximum insertion delay is 1,199.0 simulated seconds. The corrected replay completes 1,224/1,224 arrivals, with zero running or waiting, all 360 south-origin cars arriving and a maximum south insertion delay of 2.5 seconds. All 24 priority vehicles arrive; independent checks confirm 72 critical transitions and 36 restorations after both pair members clear. All eight original normal/fault cases and all three existing convoy cases pass on the corrected controller.

This accelerated comparison establishes a functional effect of the phase-group correction. Its unchanged replay is distinct from the original nominal endurance observation of 1,110 arrivals and two gateway skips. Neither dataset is relabelled, and no deadline, demand, simulation endpoint or kernel mode is changed. Corrected nominal timing remains unverified while the host runs competing heavy jobs; the historical two gateway skips remain open. Organized raw evidence, source identities and the before/after comparison are in `artifacts/phase-mapping-2026-12-03/`.

A compact [committed checkpoint](../results/checkpoint_2026_12_03/README.md) preserves the complete nominal job/I/O CSV data and matched functional trip/trajectory evidence, with checksums and before/after runtime source hashes. Host diagnostics and full kernel captures remain local.
