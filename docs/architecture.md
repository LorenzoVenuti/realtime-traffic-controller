# Current architecture

Version 0.2.0, 30 November 2026. A single TraCI gateway serves four intersections. Planner/emergency tasks copy a snapshot and submit commands through bounded PI-mutex metadata operations. No shared lock crosses network I/O or a signal-clearance wait.

The CPU-only emergency core tracks two priority identities on one west-to-east route. Shared per-junction ownership retains priority until both known vehicles clear; internal edges do not release the reservation. Vehicle-list ordering and convoy overtaking do not change ownership. Four critical slots permit one queued/active transition per intersection; 32 ordinary and four red slots remain separate. Failsafe cancels queued work; gateway alone terminates active transitions.

The gateway checks urgent requests between complete parsed sensing exchanges. It confirms yellow/all-red stages, keeps advancing the simulation while timers wait, then selects/reads back the final program/state. Restoration follows the same FSM. A generation counter invalidates phases sampled before intervening actuation. The planner resets phase timing after reservation release.

Watchdog/emergency/gateway/planner priorities are 95/94/93/90. Handler/watchdog retain nominal releases while within their deadlines; gateway/planner skips remain visible. Deadlines, bounded admission and fault monitors are implemented, while native scheduling/progress bounds remain unproved. See [timing model](analysis.md), [convoy validation](CONVOY_VALIDATION.md) and [README](../README.md).
