#!/usr/bin/env python3
"""Nominal Linux convoy validation with explicit failures and optional tracing.

Run as the normal user. --grant-fifo authorizes a temporary capability on a
fresh private build. No system scheduler settings or services are changed.
"""
import argparse
import csv
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import signal
import subprocess
import sys
import time
from timing_capture import PerfCapture

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/"tests"))
from run_sumo_checks import case
from run_convoy_checks import write_routes, verify
from check_emergency_contract import check


def interrupt(signum, _frame):
    raise InterruptedError("experiment interrupted by signal "+str(signum))


def run_one(binary,output,args,duration,long_case=False):
    pairs = [[('ambulance_0','emergency',60),('police_0','police',65)],
             [('ambulance_1','emergency',240),('ambulance_2','emergency',250)]]
    ordinary,spacing = 120,3
    if long_case:
        pairs = []
        for index,departure in enumerate(range(60,int(duration)-120,300)):
            pairs.append([(f'ambulance_{index}_a','emergency',departure),
                          (f'priority_{index}_b','police' if index%2==0 else 'emergency',departure+(5 if index%2==0 else 10))])
        ordinary,spacing = int((duration-600)/2.5),2.5
    routes = output.parent/(output.name+".rou.xml")
    write_routes(routes,pairs,ordinary,spacing)
    metadata = {"kind":"controller","kernel":platform.release(),"time_scale":1,
                "cpu":args.cpu,"sumo_cpus":args.sumo_cpus,"duration_sim_s":duration,
                "binary_sha256":hashlib.sha256(binary.read_bytes()).hexdigest(),
                "completed":False,"hard_rt_proven":False,"traced":args.trace}
    metadata["io_diagnostics"] = args.diagnose_io
    validation = {"passed":False,"errors":[]}
    recorder = None
    if args.trace:
        recorder = PerfCapture(output.parent/(output.name+"-scheduler.data"),args.cpu,duration*2)
        recorder.start()
        metadata["perf_ready_ns"] = recorder.ready_at_ns
    try:
        ids = [identity for pair in pairs for identity,_,_ in pair]
        metadata["measurement_launch_monotonic_ns"] = time.monotonic_ns()
        metadata["measurement_launch_wall_ns"] = time.time_ns()
        summary = case(binary,output,"convoy",1,duration,routes,ids,args.seed,
                       controller_args=["--require-fifo","--rt-cpu",str(args.cpu)]+
                                       (["--diagnose-io"] if args.diagnose_io else []),sumo_cpus=args.sumo_cpus)
        validation["functional"] = verify(output,pairs,ordinary+len(ids))
        validation["contract"] = check(output,nominal=True)
        with (output/"jobs.csv").open() as stream:rows=list(csv.DictReader(stream))
        for task in ("emergency_handler","watchdog","traci_gateway"):
            task_rows = [row for row in rows if row["task"]==task]
            assert task_rows and all(int(row["miss"])==0 for row in task_rows),task+" deadline miss"
        startup = (output/"run.log").read_text()
        actual = re.findall(r"task '([^']+)'.*policy=(\w+), actual_prio=(\d+), actual_cpu=(-?\d+)",startup)
        expected = {"watchdog":95,"emergency_handler":94,"traci_gateway":93,"phase_planner":90}
        assert len(actual)==4 and {item[0] for item in actual}==set(expected),"missing scheduling readback"
        assert all(policy=="SCHED_FIFO" and int(priority)==expected[name] and int(cpu)==args.cpu
                   for name,policy,priority,cpu in actual),"scheduling readback differs"
        metadata["actual_scheduling"] = actual
        validation["summary"] = summary
        validation["passed"] = True
    except (AssertionError,subprocess.TimeoutExpired,OSError,ValueError) as error:
        validation["errors"].append(str(error) or type(error).__name__)
    finally:
        metadata["measurement_end_monotonic_ns"] = time.monotonic_ns()
        if recorder is not None:
            try:metadata["perf_exit"]=recorder.stop()
            except (OSError,subprocess.SubprocessError) as error:
                validation["passed"]=False
                validation["errors"].append("Trace cleanup/export failed: "+str(error))
        output.mkdir(exist_ok=True)
        metadata["completed"] = (output/"jobs.csv").is_file()
        (output/"metadata.json").write_text(json.dumps(metadata,indent=2)+"\n")
        (output/"validation.json").write_text(json.dumps(validation,indent=2)+"\n")
    print(json.dumps({"run":output.name,"passed":validation["passed"],"errors":validation["errors"]}),flush=True)
    return validation


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output",type=Path,required=True)
    parser.add_argument("--cpu",type=int,default=0)
    parser.add_argument("--sumo-cpus",help="Optional Linux CPU list for SUMO only")
    parser.add_argument("--repeats",type=int,default=3)
    parser.add_argument("--seed",type=int,default=123)
    parser.add_argument("--long-seconds",type=int,default=0)
    parser.add_argument("--grant-fifo",action="store_true")
    parser.add_argument("--trace",action="store_true",help="Authorize sudo perf on the selected guest CPU")
    parser.add_argument("--diagnose-io",action="store_true",help="Record optional SIMSTEP socket elapsed-time breakdown")
    args = parser.parse_args()
    for signum in (signal.SIGTERM,signal.SIGHUP):signal.signal(signum,interrupt)
    if platform.system()!="Linux" or os.geteuid()==0:
        parser.error("run as the normal user on Linux")
    if args.cpu not in os.sched_getaffinity(0) or not 1<=args.repeats<=20 or args.long_seconds not in (0,3600):
        parser.error("invalid CPU, repeats or long duration")
    output = args.output.resolve();output.mkdir(parents=True,exist_ok=False)
    sources = {str(path.relative_to(ROOT)):hashlib.sha256(path.read_bytes()).hexdigest()
               for folder in ("controller","common","tests","scripts") for path in (ROOT/folder).rglob("*")
               if path.is_file() and path.suffix in (".c",".h",".py") and "build" not in path.parts}
    (output/"source-hashes.json").write_text(json.dumps(sources,indent=2)+"\n")
    subprocess.run(["make","-C",str(ROOT/"controller"),"BLD_DIR="+str(output/"build")],check=True)
    binary = output/"build/greenlight_rt"
    granted = False
    results = []
    cleanup = None
    try:
        if args.grant_fifo:
            subprocess.run(["sudo","-n","setcap","cap_sys_nice+ep",str(binary)],check=True);granted=True
        for repetition in range(args.repeats):
            results.append(run_one(binary,output/f"nominal-{repetition+1}",args,600))
            if not results[-1]["passed"]:break
        if args.long_seconds and len(results)==args.repeats and all(row["passed"] for row in results):
            results.append(run_one(binary,output/"sustained-3600s",args,args.long_seconds,True))
    finally:
        if granted:
            cleanup = subprocess.run(["sudo","-n","setcap","-r",str(binary)],capture_output=True,text=True).returncode
        summary = {"runs":len(results),"requested_nominal_runs":args.repeats,
                   "long_requested":bool(args.long_seconds),"capability_removal_exit":cleanup,
                   "passed":len(results)==args.repeats+bool(args.long_seconds) and all(row["passed"] for row in results) and cleanup in (None,0)}
        (output/"campaign.json").write_text(json.dumps(summary,indent=2)+"\n")
        print(json.dumps(summary),flush=True)
    return 0 if summary["passed"] else 1


if __name__=="__main__":
    raise SystemExit(main())
