#!/usr/bin/env python3
"""Exercise same-route priority pairs, including police, using independent FCD.

Accelerated runs establish behavior only. An existing green can serve both
vehicles; a second SET_PROGRAM is neither required nor counted as service.
"""
import argparse
import copy
import csv
import hashlib
import json
from pathlib import Path
import platform
import re
import subprocess
import xml.etree.ElementTree as ET
from run_sumo_checks import SCENARIO, case
from check_emergency_contract import check as check_contract

EDGES = ["entry_west_1_to_incrocio1", "incrocio1_to_incrocio2",
         "incrocio2_to_incrocio3", "incrocio3_to_entry_east_3"]


def definitions():
    root = ET.Element("routes")
    original = ET.parse(SCENARIO / "incrocio_test1.rou.xml").getroot()
    for node in original:
        if node.tag in ("vType", "route"):
            root.append(copy.deepcopy(node))
    police = copy.deepcopy(next(node for node in root if node.tag == "vType" and node.get("id") == "emergency"))
    police.set("id", "police")
    police.set("guiShape", "police")
    police.set("length", "5")
    police.set("color", "0,0,1")
    root.insert(2, police)
    return root


def write_routes(path, pairs, ordinary=50, spacing=2):
    root = definitions()
    source = ET.parse(SCENARIO / "incrocio_test1.rou.xml").getroot()
    car_routes = [node.get("route") for node in source if node.tag == "vehicle" and node.get("type") == "car"][:10]
    vehicles = [ET.Element("vehicle", id=f"car_{i}", type="car", route=car_routes[i % len(car_routes)],
                           depart=str(i * spacing)) for i in range(ordinary)]
    for pair in pairs:
        for vehicle_id, vehicle_type, departure in pair:
            vehicles.append(ET.Element("vehicle", id=vehicle_id, type=vehicle_type,
                                       route="route_emergency", depart=str(departure)))
    root.extend(sorted(vehicles, key=lambda node: (float(node.get("depart")), node.get("id"))))
    ET.indent(root)
    ET.ElementTree(root).write(path, encoding="UTF-8", xml_declaration=True)


def verify(directory, pairs, expected_arrivals):
    all_ids = [identity for pair in pairs for identity, _, _ in pair]
    samples = {identity: [] for identity in all_ids}
    for _, timestep in ET.iterparse(directory / "priority-fcd.xml", events=("end",)):
        if timestep.tag != "timestep":
            continue
        at = float(timestep.get("time"))
        for vehicle in timestep:
            identity = vehicle.get("id")
            if identity not in samples:
                raise AssertionError(f"unexpected FCD identity: {identity}")
            lane = vehicle.get("lane", "")
            edge = lane.rsplit("_", 1)[0]
            if edge in EDGES:
                samples[identity].append((at, EDGES.index(edge)))
        timestep.clear()
    crossings = {}
    for identity, trace in samples.items():
        assert trace, (identity, "never observed")
        assert all(right[1] >= left[1] for left, right in zip(trace, trace[1:])), identity
        crossings[identity] = {tl: min(at for at, progress in trace if progress > tl) for tl in range(3)}
    trips = ET.parse(directory / "tripinfo.xml").getroot().findall("tripinfo")
    assert len(trips) == expected_arrivals, (len(trips), expected_arrivals)
    assert set(all_ids) <= {trip.get("id") for trip in trips}, "missing priority arrival"
    with (directory / "commands.csv").open() as stream:
        commands = list(csv.DictReader(stream))
    priority_groups = {identity: pair for pair in pairs for identity, _, _ in pair}
    active = {}
    restorations = 0
    for command in commands:
        if not int(command["decision_deadline_ns"]):
            continue
        tl = int(command["tl_idx"])
        assert command["status"] in ("state_confirmed", "program_confirmed"), command
        if command["program"] == "emergency_we":
            active[tl] = priority_groups[command["origin_vehicle"]]
        else:
            assert tl in active, (tl, "restore without preemption")
            pair = active.pop(tl)
            both_clear = max(crossings[identity][tl] for identity, _, _ in pair)
            assert float(command["origin_sim_time_s"]) + 0.100001 >= both_clear, (tl, command, both_clear)
            restorations += 1
    assert not active, ("unrestored priority intersections", active)
    events = (directory / "events.csv").read_text()
    for identity in all_ids:
        assert f"DETECT vehicle={identity} " in events, identity
        for tl in range(1, 4):
            pattern = rf"ZONE_ENTER vehicle={re.escape(identity)} .*? tl=incrocio{tl} "
            assert re.search(pattern, events), (identity, tl, "missing approach observation")
    departures = {identity: samples[identity][0][0] for identity in all_ids}
    result = {"priority_arrivals": len(all_ids), "all_arrivals": len(trips),
              "restorations_after_both_clear": restorations,
              "observed_departures_s": departures,
              "crossings_s": crossings, "contract": check_contract(directory)}
    (directory / "convoy-check.json").write_text(json.dumps(result, indent=2) + "\n")
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, default=SCENARIO.parents[1] / "controller/build/greenlight_rt")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--time-scale", type=float, default=0.03)
    parser.add_argument("--seed", type=int, default=123)
    parser.add_argument("--cases", nargs="+", default=["police_5s", "ambulance_10s", "long"])
    parser.add_argument("--diagnose-io", action="store_true", help="Record optional SIMSTEP socket timing")
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    inputs = output / "inputs"
    inputs.mkdir()
    definitions_by_case = {
        "police_5s": ([[('ambulance_0', 'emergency', 40), ('police_0', 'police', 45)]], 50, 2, 600),
        "ambulance_10s": ([[('ambulance_0', 'emergency', 40), ('ambulance_1', 'emergency', 50)]], 50, 2, 600),
        "long": ([[('ambulance_0', 'emergency', 60), ('police_0', 'police', 65)],
                  [('ambulance_1', 'emergency', 240), ('ambulance_2', 'emergency', 250)]], 120, 3, 600),
    }
    metadata = {"platform": platform.platform(), "time_scale": args.time_scale, "seed": args.seed,
                "binary_sha256": hashlib.sha256(args.binary.read_bytes()).hexdigest(),
                "sumo": subprocess.check_output(["sumo","--version"],text=True).splitlines()[0],
                "purpose": "Convoy functional observations; no hard-real-time proof"}
    metadata["io_diagnostics"] = args.diagnose_io
    (output / "metadata.json").write_text(json.dumps(metadata, indent=2) + "\n")
    summaries = []
    for name in args.cases:
        pairs, count, spacing, duration = definitions_by_case[name]
        routes = inputs / f"{name}.rou.xml"
        write_routes(routes, pairs, count, spacing)
        ids = [identity for pair in pairs for identity, _, _ in pair]
        summary = case(args.binary.resolve(), output / name, "convoy", args.time_scale,
                       duration, routes, ids, args.seed,
                       controller_args=["--diagnose-io"] if args.diagnose_io else [])
        summary["case"] = name
        summary["convoy"] = verify(output / name, pairs, count + len(ids))
        if args.time_scale == 1:
            check_contract(output / name, nominal=True)
        summaries.append(summary)
        print(json.dumps(summary), flush=True)
        (output / "summary.json").write_text(json.dumps(summaries, indent=2) + "\n")


if __name__ == "__main__":
    main()
