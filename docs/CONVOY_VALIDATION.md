# Same-route priority convoy validation

Updated: 3 December 2026. Version 0.2.0 extends the configured emergency policy to at most two active vehicles on the existing west-to-east route. Police is represented by a separate type with `vClass="emergency"` and `guiShape="police"`; no camera or dispatch-center integration is implied. November 30 baseline observations and December 1 diagnostics are recorded separately below.

## Ownership and admission

Tracking uses vehicle identities, not list positions or one global preempted intersection. An intersection remains reserved while any known priority vehicle still needs to clear it, including a follower outside its immediate approach zone. Internal junction edges retain the previous route position until a public outgoing edge confirms clearance. Restoration occurs only after both known convoy members are beyond the junction.

Four critical slots permit one queued/active transition per intersection. Admission rejects duplicate targets and remains atomic. Active tokens are retained through final confirmation. No mutex is held for I/O or clearance waits. The old singular preempted-index API and forced give-up restoration path are removed. A 30-second confirmed reservation hold limit now faults rather than restoring under a waiting priority vehicle. A third simultaneous priority vehicle, duplicate identity, unsupported route or expired request faults explicitly.

The 100 ms decision, 500 ms first-state and 5-simulation-second/origin-relative wall envelopes are unchanged. Yellow/all-red minima remain 3/1 simulated seconds. Handler/watchdog retain nominal releases while within their job deadlines. Ordinary gateway/planner skips remain visible. Native timing/progress and physical clearance bounds remain unproved.

## Scenarios and checks

```bash
make -C controller test
python3 tests/run_sumo_checks.py --output /tmp/greenlight-regression-new
python3 tests/run_convoy_checks.py --output /tmp/greenlight-convoys-new
python3 tests/run_convoy_checks.py --output /tmp/greenlight-convoy-nominal-new \
  --time-scale 1 --cases long
```

Use a new output directory. The nominal command requires an appropriately configured target; verify actual FIFO/affinity separately.

| Case | Ordinary vehicles | Priority vehicles | Scheduled departures | Window |
| --- | ---: | ---: | --- | ---: |
| `police_5s` | 50 | Ambulance + police | 40 / 45 s | 600 s |
| `ambulance_10s` | 50 | Two ambulances | 40 / 50 s | 600 s |
| `long` | 120 | Ambulance/police, then two ambulances | 60 / 65 s and 240 / 250 s | 600 s |

The preserved scenario files are `incrocio_test1.convoy.rou.xml` and `incrocio_test1.convoy.sumocfg`. The runner generates the same long-route definition in an isolated output directory. Existing network, detector and original route inputs remain unchanged.

The independent checker reads FCD lane progress, trip arrivals, command history and numeric emergency events. It checks every priority vehicle reaches all three corridor junctions, all expected vehicles arrive, every restoration follows both convoy members, all final critical outcomes close, and yellow/all-red/readback deadlines hold. A second SET_PROGRAM is not required when the shared green already serves the follower.

## November 30 functional results

Mac checks: all three convoy cases pass, with 52/52, 52/52 and 124/124 arrivals, and 3, 3 and 6 restorations after both vehicles clear. Both systems pass 37 focused tests. Linux functional success and failed nominal acceptance are recorded below.

Scheduled offsets do not guarantee identical actual insertion gaps: SUMO waits if the entry lane is occupied. In the Mac observations, `police_5s` inserts at 40.0 / 47.7 s, `ambulance_10s` at 40.0 / 52.9 s, and the long pairs at 60.0 / 67.7 s and 240.0 / 250.0 s. These actual times are recorded rather than described as exact 5/10-second headways along the whole route. Police can overtake within SUMO's emergency permissions; ownership does not depend on convoy order.

The original 260-second normal-traffic window and an initial 300-second pair window each left ordinary vehicle `car_33` unfinished, while the priority vehicles completed. The 600-second observation retains the all-arrived assertions. No job deadline or critical response limit was widened. These are traffic-completion windows for soft optimization, not an ordinary-vehicle arrival deadline or a matched performance comparison.

## Review gates

1. Core/admission: clean warning build, pure-core cases for follower hold, reordered IDs, internal occupancy, excess/duplicate input and hold-timeout failure. Queue contention/atomicity/duplicate-target/capacity checks pass. No new lock edge; queue mutex covers bounded metadata only.
2. Functional integration: independent FCD restoration checks and original fault cases. Selected core ASan/UBSan and queue TSAN checks report no defects in exercised paths. All 16 controller units pass Clang analysis; retired symbols have no live callers.
3. Target observations: Linux uses a fresh temporary copy, source identity, actual policy/affinity evidence and automatic temporary-capability removal. Results remain finite VM observations.
4. Commit review: runtime/tests/scenario inputs are compared with the development source, generated/private files are excluded, historical public evidence remains historical, and remote commit identity is read back after push.

## November 30 Linux observation

All 37 focused tests, three accelerated convoy cases and eight original regression cases pass. The 600-second nominal VM experiment **fails temporal acceptance**: handler has three deadline misses and eight cancelled releases; gateway has six misses and 22 skipped releases. Watchdog and planner have zero misses. The critical misses have wake lateness 100.654, 132.253 and 101.130 ms, with only 0.016, 0.003 and 0.003 ms of subsequent execution. The lost budget is therefore before job start; the cause of delayed dispatch or preceding accounting remains unisolated.

The first miss latches failsafe and four red states are confirmed. Six critical transitions finish before the latch. This nominal run does not establish service of the later priority pair or a hard-real-time guarantee. No deadline was changed to conceal failure. Actual FIFO priorities/worker affinity are verified and temporary cap_sys_nice is removed successfully. Guest realtime/monotonic/boottime deltas agree without a suspend discontinuity.

[Published synthetic evidence](../results/convoy_validation/README.md) contains raw nominal job/command/event traces, failure analysis and successful functional summaries. Earlier 260/300-second traffic-window failures and complete raw Linux logs are preserved locally. Scheduled and actual departure offsets remain separate.

## December 1 diagnostic extension

The focused suite passes 53 tests on both Linux and macOS. These include pre-sleep evidence, explicit sleep failure, CPU selection, report integrity, trace correlation and simulated restoration of a temporary kernel-mode change. All eight original accelerated Linux integration cases and all three convoy cases pass on the updated controller. Convoys recorded 52/52, 52/52 and 124/124 arrivals, with 3, 3 and 6 restorations after both vehicles cleared. These software checks do not replace nominal timing acceptance.

Isolated experiments reproduced late starts with an empty handler and without SUMO: one miss on CPU 0, three on CPU 3, and one with same-CPU low-priority load. The largest observed late start was 240.885045 ms. A separate perf observation localized a smaller 17.831268 ms outlier predominantly to late timer delivery; it did not reproduce a critical miss. Timerlat observations also did not reproduce a 100 ms threshold crossing. Exact attribution of the critical untraced episodes to guest kernel versus host/hypervisor remains open.

The December 1 nominal campaign passed its first 600-second run but failed its second: the gateway had one miss and five skipped releases, while the other tasks had zero misses/skips/cancellations. Both runs completed 124/124 arrivals and confirmed all 12 critical transitions within their checked envelopes. The campaign stopped on the failed timing criterion, successfully removed its temporary capability and skipped the gated one-hour case. The [timing model](analysis.md) separates the missed gateway call from the earlier empty-handler wake-up failures.

An explicitly authorized 12,000-job empty-runtime comparison in temporary PREEMPT_DYNAMIC `full` mode also failed: 26 misses, 121 cancelled releases and a maximum 407.218214 ms late start. Host workload was not controlled across observations, so the counts do not establish that `full` caused a regression. They establish that this change alone did not make this VM meet the contract. The original `voluntary` mode was restored and read back; all temporary capabilities were removed and no measurement process remained.

The [timing model](analysis.md) records the measurements and their boundaries. [Verification](../tests/README.md) describes the standalone Italian HTML report and guarded nominal campaign. Original evidence and deadlines are preserved. No permanent kernel, boot, service or host configuration change was made.

## December 2 diagnostic preparation

The expanded 68-test suite passes on macOS, with clean static analysis of the four changed C modules. New opt-in SIMSTEP I/O records preserve both successful and failed exchanges; the normal/stalled-server accelerated cases pass. Perf capture now requires an explicit readiness acknowledgement and the analyzer exposes capture gaps. The user subsequently authorized December 3 Linux observations, recorded separately below. See [timing analysis](analysis.md) and [verification commands](../tests/README.md).

## December 3 Linux verification

The expanded 68-test suite and all eight accelerated functional cases pass on Linux. The two short convoy cases pass; the long case first fails at its initial TraCI SET_PROGRAM, then passes a targeted repeat with 124/124 arrivals, four priority vehicles and all 12 critical transitions confirmed. The original startup failure remains preserved and unattributed.

The first new nominal 600-second observation records 28,200 jobs with zero misses, skips or cancellations across all four tasks, 124/124 arrivals and 12/12 critical transitions. The perf enable acknowledgement precedes the first release, trace coverage includes the entire job interval and all 6,000 SIMSTEP I/O records succeed. The [timing analysis](analysis.md) records all repetitions, any gated endurance outcome, host conditions and remaining proof boundaries. Historical failures retain their original status.

All three December 3 nominal 600-second runs pass with zero misses, skips or cancellations across all four tasks. The one-hour experiment fails overall: 1,110/1,224 arrivals and two gateway skips, despite zero deadline misses in 169,208 jobs. All 24 priority vehicles arrive; independent subchecks confirm 72/72 critical transitions and 36 restorations after both pair members clear. The two skipped releases follow 78.650/50.281 ms late starts and 3.035/3.995 ms of subsequent work; their 100 ms deadlines hold while the next 50 ms releases are resynchronized. All missing arrivals are ordinary vehicles on routes from the south entry. The original failed validation and full evidence remain preserved.

## December 3 planner phase-group correction

The planner's east/south groups were swapped at intersections 1 and 3. They now follow the network: west/east in phase 0, south in phase 2. A compiled-configuration check covers all four intersections and all 69 focused tests pass on macOS/Linux.

The matched accelerated 3,600-second replay keeps 1,224 vehicles and seed 123: unchanged 1,119 arrivals, 19 running and 86 waiting; corrected 1,224 arrivals and zero running/waiting. All 24 priority vehicles arrive, with 72 critical transitions and 36 safe restorations; the eight normal/fault and three convoy cases pass. These are functional observations. Earlier nominal timing remains historical, and corrected nominal timing is pending. See the [complete comparison and evidence boundaries](analysis.md#december-3-planner-phase-group-correction).
