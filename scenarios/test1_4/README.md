# Scenario `test1_4` — four signalled intersections

The test bench the controller is developed and measured against. It is deliberately
small: four intersections is enough to produce queue spillback and a multi-junction
emergency corridor, and small enough that a run finishes in minutes and a person can
still check by eye whether the lights did something sensible.

```
                      entry_north_4
                            |
        entry_west_4 -- incrocio4 -- entry_east_4
                            |
                            |  80 m
                            |
 entry_west_1 -- incrocio1 -- incrocio2 -- incrocio3 -- entry_east_3
                     |                          |
              entry_south_1               entry_south_3
```

Roads are two lanes per direction at 13.89 m/s (50 km/h), 80 m between intersections
and 80 m from each intersection to its border node. Traffic enters and leaves through
the same border node.

## Files

| File | What it is |
|---|---|
| `incrocio_test1.nod.xml` | Nodes: four traffic lights plus seven border nodes |
| `incrocio_test1.edg.xml` | Edges: one-way pairs, two lanes each |
| `incrocio_test1.net.xml` | The compiled network — generated, but committed (see below) |
| `incrocio_test1.rou.xml` | Standard demand: 50 cars over 100 s, one emergency vehicle at t=40 s |
| `incrocio_test1.wcet.rou.xml` | Sustained demand: continuous flows, recurring emergencies |
| `incrocio_test1.sumocfg` | Standard run, controller-driven |
| `incrocio_test1.wcet.sumocfg` | Measurement run, sustained load |
| `detectors.add.xml` | 26 E2 detectors, two per approach, covering the last 50 m |
| `tllogic_static.add.xml` | The programs the controller drives: `static_rt` and `emergency_we` |
| `tllogic_fixed30.add.xml` | The fixed-time baseline: 30 s green, 3 s yellow, no controller |

## Running it

The fixed-time baseline needs nothing but SUMO — no controller, no TraCI. It is the
quickest way to see the network move:

```bash
sumo-gui -n incrocio_test1.net.xml -r incrocio_test1.rou.xml -a tllogic_fixed30.add.xml --step-length 0.1
```

Loading a traffic light program from an additional file makes it the active one, which
is how the baseline overrides what is compiled into the network.

The controller-driven run uses `incrocio_test1.sumocfg`, which loads `tllogic_static.add.xml`
and the detectors, and expects an external TraCI client to take over. Started without
that client the lights hold their current phase forever, by design — see below.

## Two things that look like mistakes and are not

**Green phases last 9999 s in `tllogic_static.add.xml`.** A static program keeps its own
absolute clock, and it would overrule any early phase change the controller requested —
silently, and only under congestion. A near-infinite duration makes the controller the
only authority on green duration. The full story is in
[docs/notable-bugs.md](../../docs/notable-bugs.md).

**The compiled network is committed even though it is generated.** The state strings in
the traffic light programs are positional: each character maps to one link index in
netconvert's order. Commit the inputs but not the output, and a different netconvert
version can silently permute that order, leaving green where red should be. Committing
the network pins what the published measurements were actually taken on.

To regenerate it:

```bash
netconvert --node-files=incrocio_test1.nod.xml --edge-files=incrocio_test1.edg.xml --output-file=incrocio_test1.net.xml --tls.default-type=static
```

The committed file was produced by Eclipse SUMO netconvert `2549a2c41`, and regenerating
it with that version reproduces the file byte for byte. With any other version, re-verify
the state strings against the new link order before trusting a measurement.

## A note on the naming

Object ids are Italian: `incrocio` means intersection, so `incrocio2_to_incrocio3` is the
road from the second to the third one, and `det_incrocio1_W_0` is the detector on lane 0
of intersection 1's western approach. They are kept as they are because these ids appear
in the published measurement data and figures; renaming them here would leave the
artefacts disagreeing with each other for no benefit.

## A warning you will see, and should ignore

Loading the emergency programs makes SUMO print, once per intersection:

```
Warning: Missing green phase in tlLogic 'incrocio1', program 'emergency_we' for tl-index 4.
```

That is the point of the program. During a preemption everything outside the emergency
corridor is held red, so those links never see green while it is active — which is
precisely why it is only ever active for a few seconds at a time.

## Generated output, not in git

Running the scenario writes `detector_log.xml` (about 10 MB per simulated hour — SUMO
requires the attribute, the controller does not read the file) and, for controller runs,
a `logs/` directory with the job and event CSVs.
