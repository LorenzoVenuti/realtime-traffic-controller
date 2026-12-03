#!/usr/bin/env python3
"""Opt-in, temporary PREEMPT_DYNAMIC comparison in a dedicated Linux guest.

This changes a guest-wide kernel setting. Review and authorize it explicitly.
It is not PREEMPT_RT and does not reserve a physical host CPU. The prior mode
is restored on normal exit and handled interruptions; SIGKILL cannot run
Python cleanup. No boot files, services or host settings are modified.
"""
import argparse
from contextlib import contextmanager
import json
import os
from pathlib import Path
import platform
import re
import signal
import subprocess
import sys

CONTROL = "/sys/kernel/debug/sched/preempt"


def selected_mode(text):
    match=re.search(r"\((none|voluntary|full)\)",text)
    if not match:raise ValueError("kernel did not report an active PREEMPT_DYNAMIC mode")
    return match[1]


def read_mode():
    result=subprocess.run(["sudo","-n","cat",CONTROL],capture_output=True,text=True,check=True)
    return selected_mode(result.stdout)


def write_mode(mode):
    if mode not in ("none","voluntary","full"):raise ValueError("unsupported mode")
    subprocess.run(["sudo","-n","tee",CONTROL],input=mode+"\n",capture_output=True,text=True,check=True)


@contextmanager
def temporary_mode(requested,read=read_mode,write=write_mode):
    if requested not in ("voluntary","full"):raise ValueError("unsupported comparison")
    original=read()
    changed=requested!=original
    try:
        if changed:
            write(requested)
            if read()!=requested:raise RuntimeError("kernel mode readback failed")
        yield original
    finally:
        if changed:
            current=read()
            if current==requested:
                write(original)
                if read()!=original:raise RuntimeError("kernel mode restoration failed")
            elif current!=original:
                raise RuntimeError("kernel mode changed externally; refusing to overwrite it")


def interrupt(signum,_frame):
    raise InterruptedError("comparison interrupted by signal "+str(signum))


def run_probe(command, timeout):
    """Let the probe remove its capability before restoring the kernel mode."""
    child = subprocess.Popen(command, start_new_session=True)
    try:
        return child.wait(timeout=timeout)
    except BaseException:
        if child.poll() is None:
            child.terminate()
        try:
            child.wait(timeout=20)
        except subprocess.TimeoutExpired:
            os.killpg(child.pid, signal.SIGKILL)
            child.wait(timeout=5)
        raise


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output",type=Path,required=True)
    parser.add_argument("--mode",choices=["full","voluntary"],default="full")
    parser.add_argument("--cpu",type=int,default=3)
    parser.add_argument("--samples",type=int,default=12000)
    parser.add_argument("--repeats",type=int,default=1)
    parser.add_argument("--confirm-kernel-change",action="store_true")
    args=parser.parse_args()
    if not args.confirm_kernel_change:parser.error("explicit authorization via --confirm-kernel-change is required")
    if platform.system()!="Linux" or os.geteuid()==0:parser.error("run as the normal user on Linux")
    if not 1<=args.repeats<=3 or not 1<=args.samples<=150000:parser.error("invalid repeats or samples")
    if args.cpu not in os.sched_getaffinity(0):parser.error("requested CPU is unavailable")
    for signum in (signal.SIGTERM,signal.SIGHUP):signal.signal(signum,interrupt)
    output=args.output.resolve();output.mkdir(parents=True,exist_ok=False)
    before=read_mode()
    metadata={"kind":"preemption_comparison","original_mode":before,"requested_mode":args.mode,
              "restored":False,"completed":False,"hard_rt_proven":False,"runs":[]}
    try:
        with temporary_mode(args.mode):
            for index in range(args.repeats):
                destination=output/f"runtime-{index+1}"
                command=[sys.executable,str(Path(__file__).with_name("run_wakeup_probe.py")),
                         "--output",str(destination),"--mode","runtime-one","--cpu",str(args.cpu),
                         "--samples",str(args.samples),"--grant-fifo"]
                result=run_probe(command,timeout=args.samples*.05+100)
                run=json.loads((destination/"metadata.json").read_text())
                metadata["runs"].append({"directory":destination.name,"runner_exit":result,"probe_exit":run.get("exit"),"completed":run.get("completed")})
                if result or not run.get("completed"):break
            metadata["completed"]=len(metadata["runs"])==args.repeats and all(row["completed"] for row in metadata["runs"])
    finally:
        metadata["mode_after"]=read_mode()
        metadata["restored"]=metadata["mode_after"]==before
        (output/"comparison.json").write_text(json.dumps(metadata,indent=2)+"\n")
        print(json.dumps(metadata),flush=True)
    return 0 if metadata["completed"] and metadata["restored"] else 1


if __name__=="__main__":raise SystemExit(main())
