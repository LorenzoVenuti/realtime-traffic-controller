# GreenLight checkpoint — 3 December 2026

This checkpoint preserves two distinct observations. Do not combine their acceptance claims.

## Nominal Linux timing before the planner correction

Three 600-second runs each complete 28,200 jobs with zero misses, skipped or cancelled releases. The 3,600-second run completes 169,208 jobs with zero deadline misses and two skipped gateway releases. It fails overall: 1,110 of 1,224 vehicles arrive. All 24 priority vehicles arrive and 72 critical transitions meet their checked limits.

`timing/` contains the complete job and optional SIMSTEP I/O records as gzip CSV, configuration/readback metadata, original validation status and the two exceptional activation breakdowns. The skipped gateway releases follow late starts of 78.650197 and 50.281446 ms, with 3.035054 and 3.994797 ms of work afterwards. Their 100 ms deadlines hold while the next 50 ms releases are skipped. The physical host/kernel cause remains unproved.

## Matched accelerated replay after the planner correction

Intersections 1 and 3 now group west/east in phase 0 and south in phase 2. Both replay variants use the original 1,224-vehicle route file, seed 123, 3,600 simulated seconds and time scale 0.03 on Linux SUMO 1.18.0.

| Measure | Before | Corrected |
| --- | ---: | ---: |
| Arrivals | 1,119/1,224 | 1,224/1,224 |
| Still running | 19 | 0 |
| Waiting for insertion | 86 | 0 |
| Maximum south insertion delay | 1,199.0 s | 2.5 s |
| Priority arrivals | 24/24 | 24/24 |

The corrected replay confirms 72 critical transitions and 36 restorations after both pair members clear. All 69 focused tests pass on macOS and Linux, as do the eight original normal/fault cases and three convoy cases. `functional/` preserves complete trip records, SUMO running/waiting summaries, priority trajectories, commands, events and signal stages. XML publication removes only configuration comments containing machine-specific paths; measured elements and attributes are preserved.

The accelerated baseline with 1,119 arrivals is distinct from the original nominal observation with 1,110 arrivals. Corrected nominal timing remains pending while the host runs competing heavy jobs. Finite VM observations do not prove hard-real-time bounds.

`source-before.json` identifies the runtime sources used by the earlier nominal measurements. `source-after.json` identifies the corrected sources. `checksums.json` records every file in this checkpoint except itself. Original full kernel captures and host diagnostics remain local and are intentionally excluded from this public dataset.

Build and verify software with `make -C controller test`. Read gzip CSV using Python's standard-library `gzip` and `csv` modules. The topology regression in `tests/test_signal_mapping.py` checks compiled directions against the actual SUMO controlled links.
