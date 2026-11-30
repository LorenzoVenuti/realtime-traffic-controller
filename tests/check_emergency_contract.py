#!/usr/bin/env python3
"""Independent CSV checks for request coverage, clearance and observed deadlines.

Passing observations do not prove WCET, input progress, jitter or schedulability.
"""
import argparse
import csv
import json
from pathlib import Path


def records(directory, name):
    with (Path(directory) / name).open() as stream:
        return list(csv.DictReader(stream))


def check(directory, nominal=False):
    commands = records(directory, "commands.csv")
    stages = records(directory, "signal_stages.csv")
    jobs = records(directory, "jobs.csv")
    ids = [int(row["id"]) for row in commands]
    assert ids == list(range(1, len(ids) + 1)), "missing/duplicate command identities"
    by_id = {row["id"]: row for row in commands}
    for row in commands:
        assert row["status"] not in ("queued", "unknown"), (row["id"], "unterminated command")
    traces = {}
    for row in stages:
        assert row["id"] in by_id, "orphan signal trace"
        assert int(row["at_ns"]) >= int(row["ack_ns"]) > 0
        traces.setdefault(row["id"], []).append(row)
    critical = [row for row in commands if int(row["decision_deadline_ns"]) > 0]
    confirmed = 0
    maximum_wall_ms = 0.0
    maximum_sim_s = 0.0
    for row in critical:
        identity = row["id"]
        assert int(row["origin_wall_ns"]) <= int(row["enqueue_ns"]) <= int(row["decision_deadline_ns"]), identity
        trace = traces.get(identity, [])
        names = [item["stage"] for item in trace]
        assert names in ([], ["yellow"], ["yellow", "all_red"], ["yellow", "all_red", "final"],
                         ["all_red"], ["all_red", "final"], ["final"]), (identity, names)
        if "yellow" in names and "all_red" in names:
            yellow, red = trace[names.index("yellow")], trace[names.index("all_red")]
            assert float(red["sim_time_s"]) - float(yellow["sim_time_s"]) >= 3 - 1e-9, identity
            assert set(yellow["state"]) <= set("ry"), identity
        if "all_red" in names:
            red = trace[names.index("all_red")]
            assert set(red["state"]) == {"r"}, identity
            if "final" in names:
                final = trace[-1]
                assert float(final["sim_time_s"]) - float(red["sim_time_s"]) >= 1 - 1e-9, identity
        if row["status"] in ("state_confirmed", "program_confirmed"):
            confirmed += 1
            assert trace and names[-1] == "final", identity
            assert int(row["first_state_ns"]) == int(trace[0]["at_ns"]), identity
            assert 0 < int(row["first_state_ns"]) <= int(row["start_deadline_ns"]), identity
            assert 0 < int(row["observed_ns"]) <= int(row["deadline_ns"]), identity
            assert float(row["observed_sim_time_s"]) <= float(row["deadline_sim"]) + 1e-9, identity
            maximum_wall_ms = max(maximum_wall_ms, (int(row["observed_ns"]) - int(row["origin_wall_ns"])) / 1e6)
            maximum_sim_s = max(maximum_sim_s, float(row["observed_sim_time_s"]) - float(row["origin_sim_time_s"]))
    if nominal:
        for task in ("emergency_handler", "watchdog"):
            rows = [row for row in jobs if row["task"] == task]
            assert rows, task
            assert all(int(row["miss"]) == 0 and int(row["resynced_releases"]) == 0 and
                       int(row["cancelled_releases"]) == 0 for row in rows), (task, "critical timing violation")
            period = 50000000 if task == "emergency_handler" else 200000000
            releases = [int(row["release_ns"]) for row in rows]
            assert all(right - left == period for left, right in zip(releases, releases[1:])), task
        assert all(row["status"] in ("state_confirmed", "program_confirmed") for row in critical)
        assert "FAILSAFE " not in (Path(directory) / "events.csv").read_text()
    return {"critical_requests": len(critical), "confirmed_transitions": confirmed,
            "signal_records": len(stages), "max_origin_to_final_ms": round(maximum_wall_ms, 3),
            "max_origin_to_final_sim_s": round(maximum_sim_s, 3)}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--nominal", action="store_true")
    args = parser.parse_args()
    print(json.dumps(check(args.directory, args.nominal), sort_keys=True))
