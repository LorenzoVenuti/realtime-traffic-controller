# Version 0.2.0 convoy observations

30 November 2026. Data is synthetic SUMO traffic. The three accelerated convoy cases and eight original regression cases pass on Linux. All 37 focused tests pass. Functional summaries, trajectory samples and command/state traces are preserved below.

**The 600-second nominal Linux VM experiment fails temporal acceptance.** The handler misses three deadlines after waking 100.654, 132.253 and 101.130 ms late; execution after waking takes only 0.016, 0.003 and 0.003 ms. It reports eight cancelled releases. Gateway has six misses and 22 skips; watchdog/planner have zero misses. The first fault latches failsafe and confirms four red states. Six critical transitions complete before the latch; service of the later priority pair is not established by this run.

See [nominal status and timestamp analysis](nominal/status.json), [raw job timestamps](nominal/jobs.csv), [events](nominal/events.csv), [functional summaries](functional-summary.json), [original regression summaries](regression-summary.json) and [environment metadata](metadata.json). Actual FIFO/affinity were read back, and the temporary capability was removed successfully. No task/request deadline was increased.

The exact kernel/VM/host cause of the wake delays remains unisolated; this observation does not establish a native hard-real-time guarantee. Expected failure exits in fault-injection regression cases are successful checks, while the nominal failure is reported as failed acceptance. Historical public datasets describe their original implementation.
