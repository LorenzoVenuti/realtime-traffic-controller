# Four-intersection scenario and priority convoys

The original network, detector and standard route inputs remain unchanged. Version 0.2.0 adds `incrocio_test1.convoy.rou.xml` / `.sumocfg`: 120 ordinary cars and two nonoverlapping priority pairs over 600 simulated seconds. The first pair is an ambulance and police vehicle scheduled 5 s apart; the second contains two ambulances scheduled 10 s apart. Actual entry can be delayed by traffic and is recorded independently.

```bash
CFG_OVERRIDE=incrocio_test1.convoy.sumocfg scripts/run_demo.sh test1_4 --sim-end 600
```

Run from the repository root; set `GUI=0` for headless use. For controlled checks use `python3 tests/run_convoy_checks.py --output /tmp/greenlight-convoys-new`. Up to two priority vehicles on the configured west-to-east route share green reservations; restoration follows both vehicles. A third simultaneous priority vehicle faults explicitly. [Validation](../../docs/CONVOY_VALIDATION.md) documents the contract and proof boundary.
