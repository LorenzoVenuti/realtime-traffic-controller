#!/usr/bin/env python3
"""Run an isolated, buffered Linux FIFO wake-up measurement.

Temporary FIFO capability is opt-in and removed in a finally block. This is a
platform diagnostic, not controller acceptance or a hard-real-time proof.
Runner exit zero means evidence collection completed; metadata retains the C
probe's exit 2 and its actual misses. Use nominal validation for acceptance.
"""
import argparse
import csv
import hashlib
import json
import os
from pathlib import Path
import platform
import resource
import signal
import subprocess
import sys
import time
from timing_capture import PerfCapture

ROOT = Path(__file__).resolve().parents[1]


def interrupt(signum, _frame):
    raise InterruptedError("experiment interrupted by signal "+str(signum))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--samples", type=int, default=12000)
    parser.add_argument("--period-ms", type=int, default=50)
    parser.add_argument("--cpu", type=int, default=0)
    parser.add_argument("--mode", choices=["isolated","runtime-one","runtime-four"],default="isolated")
    parser.add_argument("--grant-fifo", action="store_true",
                        help="Authorize temporary cap_sys_nice on this run's binary")
    parser.add_argument("--trace",action="store_true",help="Authorize bounded sudo perf capture on the selected CPU")
    parser.add_argument("--background-load",action="store_true",help="Diagnostic only: bounded SCHED_OTHER load on the same guest CPU")
    args = parser.parse_args()
    for signum in (signal.SIGTERM,signal.SIGHUP):signal.signal(signum,interrupt)
    if platform.system() != "Linux":
        parser.error("Linux is required; macOS timing is not equivalent")
    if not 1 <= args.samples <= 1000000 or not 1 <= args.period_ms <= 60000 or args.cpu < 0:
        parser.error("invalid sample count, period or CPU")
    runtime = args.mode != "isolated"
    if runtime and (args.period_ms != 50 or args.samples > 150000):
        parser.error("runtime measurement requires 50 ms and at most 150000 samples")
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    source = ROOT / ("scripts/probe_runtime.c" if runtime else "scripts/probe_wakeup.c")
    binary = out / "probe_wakeup"
    metadata = {"kind": "runtime" if runtime else "probe", "mode":args.mode,"kernel": platform.release(),
                "samples_requested": args.samples, "period_ms": args.period_ms,
                "cpu": args.cpu, "priority": 94, "policy": "SCHED_FIFO",
                "source_sha256": hashlib.sha256(source.read_bytes()).hexdigest(),
                "memlock_limit_bytes": resource.getrlimit(resource.RLIMIT_MEMLOCK),
                "completed": False, "hard_rt_proven": False}
    metadata["background_load"] = args.background_load
    compile_args = ["cc", "-O2", "-g", "-std=c11", "-Wall", "-Wextra", "-Werror"]
    if runtime:
        compile_args += ["-D_GNU_SOURCE","-D_POSIX_C_SOURCE=200809L",
                         "-I"+str(ROOT/"controller/include"),"-I"+str(ROOT/"common")]
        compile_args += [str(ROOT/"controller/src"/name) for name in ("rt_task.c","logbuf.c","telemetry.c")]
    subprocess.run(compile_args + [str(source), "-lpthread", "-o", str(binary)],check=True)
    metadata["binary_sha256"] = hashlib.sha256(binary.read_bytes()).hexdigest()
    granted = False
    recorder = None
    load = None
    started = time.monotonic()
    try:
        if args.grant_fifo:
            subprocess.run(["sudo", "-n", "setcap", "cap_sys_nice+ep", str(binary)], check=True)
            granted = True
        if args.background_load:
            duration=args.samples*args.period_ms/1000+80
            code=("import os,time\n"
                  "os.sched_setscheduler(0,os.SCHED_OTHER,os.sched_param(0))\n"
                  f"os.sched_setaffinity(0,{{{args.cpu}}})\n"
                  f"finish=time.monotonic()+{duration!r}\n"
                  "while time.monotonic()<finish: pass\n")
            with (out/"background-load.log").open("w") as log:
                load=subprocess.Popen([sys.executable,"-c",code],stdout=subprocess.DEVNULL,stderr=log)
            until=time.monotonic()+5
            while time.monotonic()<until:
                if load.poll() is not None:raise RuntimeError("background load failed to start")
                if os.sched_getscheduler(load.pid)==os.SCHED_OTHER and os.sched_getaffinity(load.pid)=={args.cpu}:break
                time.sleep(.01)
            else:raise RuntimeError("background load scheduling readback failed")
            metadata["background_load_policy"]="SCHED_OTHER"
        if args.trace:
            recorder = PerfCapture(out/"scheduler.data",args.cpu,args.samples*args.period_ms/1000+60)
            recorder.start()
            metadata["perf_ready_ns"] = recorder.ready_at_ns
        with (out / "probe.csv").open("w") as output, (out / "run.log").open("w") as log:
            command = [str(binary),str(args.samples),"4" if args.mode=="runtime-four" else "1",str(out/"jobs.csv"),str(args.cpu)] if runtime else [str(binary),str(args.samples),str(args.period_ms),str(args.cpu)]
            metadata["measurement_launch_monotonic_ns"] = time.monotonic_ns()
            metadata["measurement_launch_wall_ns"] = time.time_ns()
            result = subprocess.run(command,
                                    stdout=output, stderr=log,
                                    timeout=args.samples * args.period_ms / 1000 + 60)
        metadata["exit"] = result.returncode
        metadata["elapsed_s"] = time.monotonic() - started
        if runtime:
            (out/"probe.csv").unlink()
        with (out / ("jobs.csv" if runtime else "probe.csv")).open() as stream:
            rows = list(csv.DictReader(stream))
        metadata["samples_collected"] = sum(row["task"]=="emergency_handler" for row in rows) if runtime else len(rows)
        metadata["completed"] = result.returncode in ((0,2) if runtime else (0,)) and metadata["samples_collected"] == args.samples
        if rows and not runtime:
            metadata["max_wake_ms"] = max(int(row["lateness_ns"]) for row in rows) / 1e6
            metadata["wake_over_100ms"] = sum(int(row["lateness_ns"]) > 100000000 for row in rows)
            metadata["late_sleep_entries"] = sum(int(row["armed_ns"]) > int(row["target_ns"]) for row in rows)
    finally:
        if load is not None and load.poll() is None:
            load.terminate()
            try:load.wait(timeout=5)
            except subprocess.TimeoutExpired:load.kill();load.wait(timeout=3)
        trace_error = None
        if recorder and recorder.process is not None:
            if recorder.process.poll() is not None:
                trace_error="perf exited before measurement completion"
            try:metadata["perf_exit"]=recorder.stop()
            except (OSError,subprocess.SubprocessError) as error:
                trace_error=str(error)
        if trace_error:
            metadata["trace_error"]=trace_error
            metadata["completed"]=False
        if granted:
            removal = subprocess.run(["sudo", "-n", "setcap", "-r", str(binary)], capture_output=True, text=True)
            metadata["capability_removal_exit"] = removal.returncode
            if removal.returncode:
                metadata["completed"] = False
                metadata["cleanup_error"] = removal.stderr.strip()
        (out / "metadata.json").write_text(json.dumps(metadata, indent=2) + "\n")
        print(json.dumps(metadata), flush=True)
    return 0 if metadata["completed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
