#!/usr/bin/env python3
"""Correlate missed jobs with monotonic perf scheduler/timer evidence.

A late timer callback identifies a guest-visible boundary, not the physical
cause in the host or hypervisor. Missing/lost events never imply zero latency.
"""
import argparse
import csv
import json
from pathlib import Path
import re

EVENT = re.compile(r"(?P<seconds>\d+)\.(?P<fraction>\d+):\s+(?P<event>[\w:]+):\s*(?P<details>.*)$")
TIMER = re.compile(r"hrtimer=((?:0x)?[0-9a-fA-F]+)")
EXPIRES = re.compile(r"(?<!soft)expires=(\d+)")


def analyze(jobs_path,trace_path,include_worst=0,capture_ready_ns=None):
    with Path(jobs_path).open() as stream:
        eligible = [row for row in csv.DictReader(stream) if row["task"] in ("emergency_handler","watchdog")]
    selected = {(row["task"],row["job_seq"]):row for row in eligible if int(row["miss"])}
    for row in sorted(eligible,key=lambda item:int(item["start_ns"])-int(item["release_ns"]),reverse=True)[:include_worst]:
        selected[(row["task"],row["job_seq"])]=row
    jobs = list(selected.values())
    windows = []
    for row in jobs:
        armed = int(row.get("sleep_enter_ns") or 0) or int(row["release_ns"])
        windows.append({"row":row,"begin":armed-3000000,"end":int(row["start_ns"])+3000000,"events":[]})
    lost = 0
    clock_verified = False
    first_event = last_event = None
    with Path(trace_path).open(errors="replace") as stream:
        for line in stream:
            if line.startswith("# clockid:"):
                clock_verified = "monotonic (1)" in line
            if re.search(r"\b(?:PERF_RECORD_LOST|LOST\s+\d+|\d+\s+lost)\b",line,re.I):lost+=1
            match = EVENT.search(line)
            if not match:continue
            at = int(match["seconds"])*1000000000+int(match["fraction"][:9].ljust(9,"0"))
            first_event = at if first_event is None else min(first_event,at)
            last_event = at if last_event is None else max(last_event,at)
            for window in windows:
                if window["begin"]<=at<=window["end"]:
                    window["events"].append({"at_ns":at,"event":match["event"],"details":match["details"],"prefix":line[:match.start()].strip()})
    results = []
    for window in windows:
        row,events = window["row"],window["events"]
        release,start = int(row["release_ns"]),int(row["start_ns"])
        name = row["task"][:15]
        timer = None
        timer_started = None
        for event in events:
            expiration = EXPIRES.search(event["details"])
            pointer = TIMER.search(event["details"])
            if event["event"].endswith("hrtimer_start") and name in event["prefix"] and expiration and pointer and abs(int(expiration[1])-release)<=1000000:
                timer = pointer[1]
                timer_started = event["at_ns"]
        expiry = next((event for event in events if timer and event["event"].endswith("hrtimer_expire_entry") and
                       event["at_ns"]>=max(timer_started,release-1000) and
                       TIMER.search(event["details"]) and TIMER.search(event["details"])[1]==timer),None)
        ready = next((event for event in events if event["event"].endswith("sched_wakeup") and
                      ("comm="+name+" " in event["details"] or re.search(r"\b"+re.escape(name)+r":\d+\s+\[",event["details"])) and
                      (expiry["at_ns"] if expiry else release)<=event["at_ns"]<=start),None)
        switched = next((event for event in events if event["event"].endswith("sched_switch") and
                         ("next_comm="+name+" " in event["details"] or re.search(r"==>\s+"+re.escape(name)+r":\d+\s+\[",event["details"])) and
                         (ready["at_ns"] if ready else release)<=event["at_ns"]<=start),None)
        timer_delay = (expiry["at_ns"]-release)/1e6 if expiry else None
        dispatch = (switched["at_ns"]-ready["at_ns"])/1e6 if switched and ready else None
        after_dispatch = (start-switched["at_ns"])/1e6 if switched else None
        wake = (start-release)/1e6
        classification = "unresolved"
        if int(row.get("sleep_enter_ns") or 0)>release:classification="late_sleep_entry"
        elif timer_delay is not None and timer_delay>max(1,wake*.8):classification="timer_delivery"
        elif dispatch is not None and dispatch>max(1,wake*.8):classification="dispatch"
        elif after_dispatch is not None and after_dispatch>max(1,wake*.8):classification="after_dispatch"
        needed_start = int(row.get('sleep_enter_ns') or 0) or release
        # Sample timestamps do not prove the recorder's exact start/stop time.
        # An interval wholly outside them has no corresponding trace evidence.
        outside = capture_ready_ns is not None and needed_start < capture_ready_ns
        if first_event is not None:
            outside = outside or start < first_event or needed_start > last_event
        if outside:
            classification = 'trace_outside_coverage'
        if lost:classification="trace_incomplete"
        if not clock_verified:
            if events:classification="clock_unverified"
            timer_delay=dispatch=after_dispatch=None
            timer_started=None
        results.append({"task":row["task"],"job":int(row["job_seq"]),"wake_ms":wake,
                        "recorded_miss":bool(int(row["miss"])),
                        "timer_armed_before_release_ms":(release-timer_started)/1e6 if timer_started is not None else None,
                        "timer_delay_ms":timer_delay,"runnable_to_switch_ms":dispatch,
                        "switch_to_start_ms":after_dispatch,"classification":classification,
                        "matched_timer":timer is not None and clock_verified,"events_in_window":len(events),
                        "evidence":events})
    return {"clock":"CLOCK_MONOTONIC" if clock_verified else "UNVERIFIED","lost_event_records":lost,
            "capture_ready_ns":capture_ready_ns,"first_event_ns":first_event,"last_event_ns":last_event,"activations":results,
            "misses":[row for row in results if row["recorded_miss"]],
            "boundary":"Guest timer/dispatch observations do not identify a host or hypervisor root cause."}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory",type=Path)
    parser.add_argument("--include-worst",type=int,default=1,help="Also inspect this many late starts, including timely jobs")
    args = parser.parse_args()
    if not 0<=args.include_worst<=20:parser.error("include-worst must be between 0 and 20")
    metadata_path = args.directory/'metadata.json'
    metadata = json.loads(metadata_path.read_text()) if metadata_path.is_file() else {}
    result = analyze(args.directory/"jobs.csv",args.directory/"scheduler.txt",args.include_worst,metadata.get('perf_ready_ns'))
    (args.directory/"trace-analysis.json").write_text(json.dumps(result,indent=2)+"\n")
    print(json.dumps({"lost_event_records":result["lost_event_records"],"activations":[{key:value for key,value in row.items() if key!="evidence"} for row in result["activations"]]},indent=2))


if __name__=="__main__":main()
