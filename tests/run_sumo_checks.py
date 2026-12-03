#!/usr/bin/env python3
"""Headless functional acceptance, with isolated files and controlled TraCI faults.

Accelerated macOS/Linux runs are functional checks, never hard-RT validation.
"""
import argparse
import csv
import hashlib
import json
from pathlib import Path
import socket
import struct
import subprocess
import threading
import tempfile
import time
import xml.etree.ElementTree as ET
from check_emergency_contract import check as check_contract

ROOT = Path(__file__).resolve().parents[1]
SCENARIO = ROOT / "scenarios/test1_4"


def free_port():
    with socket.socket() as endpoint:
        endpoint.bind(("127.0.0.1", 0))
        return endpoint.getsockname()[1]


def receive(connection, length):
    data = b""
    while len(data) < length:
        chunk = connection.recv(length - len(data))
        if not chunk:
            raise EOFError
        data += chunk
    return data


def frame(connection):
    size = struct.unpack("!I", receive(connection, 4))[0]
    if not 4 <= size <= 1048576:
        raise ValueError("invalid frame length")
    return receive(connection, size - 4)


def send(connection, payload):
    connection.sendall(struct.pack("!I", len(payload) + 4) + payload)


class FaultProxy:
    def __init__(self, target_port, mode):
        self.target = target_port
        self.mode = mode
        self.injected = False
        self.stop = threading.Event()
        self.errors = []
        self.server = socket.socket()
        self.server.bind(("127.0.0.1", 0))
        self.server.listen(1)
        self.server.settimeout(3)
        self.port = self.server.getsockname()[1]
        self.thread = threading.Thread(target=self.run, daemon=True)
        self.thread.start()

    def run(self):
        try:
            client, _ = self.server.accept()
            with client:
                client.settimeout(10)
                target = None
                for _ in range(60):
                    try:
                        target = socket.create_connection(("127.0.0.1", self.target), 1)
                        break
                    except ConnectionRefusedError:
                        time.sleep(0.05)
                if target is None:
                    raise RuntimeError("SUMO did not start")
                with target:
                    target.settimeout(10)
                    steps = 0
                    while not self.stop.is_set():
                        request = frame(client)
                        command = request[1] if request[0] else request[5]
                        if self.mode == "reject" and command == 0xC2 and b"emergency_we" in request:
                            text = b"injected program rejection"
                            reply = bytes([7 + len(text), command, 0xFF]) + struct.pack("!I", len(text)) + text
                            send(client, reply)
                            self.injected = True
                            continue
                        if self.mode == "transition_fault" and command == 0xC2 and request[2] == 0x20 and b"y" in request:
                            self.injected = True
                        send(target, request)
                        if command == 0x7F:
                            return
                        reply = frame(target)
                        if command == 2:
                            steps += 1
                            if steps >= 20 and self.mode == "stall":
                                self.injected = True
                                self.stop.wait(1)
                                return
                            if (steps >= 20 and self.mode == "missing") or (self.mode == "transition_fault" and self.injected):
                                offset = reply[0]
                                count = struct.unpack("!I", reply[offset:offset + 4])[0]
                                cursor = offset + 4
                                starts = []
                                for _ in range(count):
                                    starts.append(cursor)
                                    size = reply[cursor]
                                    if size == 0:
                                        size = struct.unpack("!I", reply[cursor + 1:cursor + 5])[0]
                                    cursor += size
                                reply = reply[:offset] + struct.pack("!I", count - 1) + reply[offset + 4:starts[-1]]
                                self.injected = True
                        if steps >= 20 and self.mode == "overflow" and command == 0xA4 and request[2] == 0:
                            names = [f"car_{i}" for i in range(128)] + ["emergency_late"]
                            value = b"\x0e" + struct.pack("!I", len(names))
                            for name in names:
                                value += struct.pack("!I", len(name)) + name.encode()
                            body = b"\xb4\x00" + struct.pack("!I", 0) + value
                            reply = b"\x07\xa4\x00" + struct.pack("!I", 0)
                            reply += b"\x00" + struct.pack("!I", len(body) + 5) + body
                            self.injected = True
                        send(client, reply)
        except (EOFError, BrokenPipeError, ConnectionResetError):
            pass
        except Exception as error:
            self.errors.append(str(error))

    def close(self):
        self.stop.set()
        self.thread.join(3)
        self.server.close()
        if self.thread.is_alive() or self.errors:
            raise AssertionError(f"fault proxy failed: {self.errors}")


def case(binary, out, mode, scale, duration, route_file=None, priority_ids=(), seed=123, controller_args=(), sumo_cpus=None):
    out.mkdir()
    if mode == "shutdown":
        duration = 48
    detectors = ET.parse(SCENARIO / "detectors.add.xml")
    for item in detectors.getroot():
        if "file" in item.attrib:
            item.set("file", str(out / "detectors.xml"))
    detectors.write(out / "detectors.add.xml")
    sumo_port = free_port()
    proxy = FaultProxy(sumo_port, mode) if mode in ("missing", "reject", "stall", "overflow", "transition_fault") else None
    port = proxy.port if proxy else sumo_port
    with (out / "sumo.log").open("w") as sumo_log, (out / "run.log").open("w") as controller_log:
        sumo_args = [
            "sumo", "--net-file", str(SCENARIO / "incrocio_test1.net.xml"),
            "--route-files", str(route_file or SCENARIO / "incrocio_test1.rou.xml"),
            "--additional-files", f"{SCENARIO / 'tllogic_static.add.xml'},{out / 'detectors.add.xml'}",
            "--step-length", "0.1", "--remote-port", str(sumo_port),
            "--tripinfo-output", str(out / "tripinfo.xml"), "--no-step-log", "true",
            "--time-to-teleport", "-1", "--seed", str(seed)]
        if priority_ids:
            sumo_args += ["--fcd-output",str(out / "priority-fcd.xml"),
                          "--device.fcd.probability","0",
                          "--device.fcd.explicit",",".join(priority_ids)]
        if sumo_cpus is not None:
            sumo_args = ["taskset","-c",sumo_cpus] + sumo_args
        sumo = subprocess.Popen(sumo_args,
            cwd=out, stdin=subprocess.DEVNULL, stdout=sumo_log, stderr=subprocess.STDOUT)
        started = time.monotonic()
        try:
            args = [str(binary), "--traci-port", str(port), "--time-scale", str(scale),
                    "--sim-end", str(duration), "--log-dir", str(out)]
            args += list(controller_args)
            if mode == "freeze":
                args += ["--freeze-task", "phase_planner@0.5"]
            result = subprocess.run(args, cwd=out, stdin=subprocess.DEVNULL,
                                    stdout=controller_log, stderr=subprocess.STDOUT, timeout=max(30, duration * scale * 2 + 5))
            elapsed = time.monotonic() - started
        finally:
            if proxy:
                proxy.close()
            try:
                sumo.wait(3)
            except subprocess.TimeoutExpired:
                sumo.terminate()
                try:
                    sumo.wait(2)
                except subprocess.TimeoutExpired:
                    sumo.kill()
                    sumo.wait()
    with (out / "commands.csv").open() as stream:
        commands = list(csv.DictReader(stream))
    with (out / "jobs.csv").open() as stream:
        jobs = list(csv.DictReader(stream))
    events = (out / "events.csv").read_text()
    red = [row for row in commands if row["type"] == "2" and row["status"] == "state_confirmed"]
    emergency = [row for row in commands if row["origin_vehicle"] and row["status"] == "state_confirmed"]
    contract = check_contract(out, nominal=mode == "timing")
    summary = {"contract": contract, "mode": mode, "exit": result.returncode, "elapsed_s": round(elapsed, 3),
               "confirmed_all_red": len(red), "confirmed_emergency": len(emergency), "jobs": len(jobs)}
    if mode in ("normal", "timing", "convoy"):
        assert result.returncode == 0, summary
        assert "FAILSAFE " not in events, summary
        if mode != "convoy":
            assert len(emergency) == 3, summary
        for intersection in range(1, 5):
            assert f"PHASE_REQUEST tl=incrocio{intersection} " in events, intersection
        arrivals = len(ET.parse(out / "tripinfo.xml").getroot().findall("tripinfo"))
        summary["arrivals"] = arrivals
        if mode == "normal":
            assert arrivals == 51, summary
    elif mode == "shutdown":
        assert result.returncode == 2, summary
        assert any(row["status"] == "cancelled_on_shutdown" and int(row["decision_deadline_ns"]) for row in commands), summary
    elif mode == "stall":
        assert result.returncode == 2 and elapsed < 5, summary
        assert proxy.injected, summary
    else:
        assert result.returncode == 2 and {row["tl_idx"] for row in red} == {"0", "1", "2", "3"}, summary
        if proxy:
            assert proxy.injected, summary
        if mode == "transition_fault":
            cancelled = {row["id"] for row in commands if row["status"] == "cancelled_by_failsafe"}
            stages = list(csv.DictReader((out / "signal_stages.csv").open()))
            assert any(row["id"] in cancelled and row["stage"] == "yellow" for row in stages), summary
            assert not any(row["id"] in cancelled and row["stage"] == "final" for row in stages), summary
        if mode == "reject":
            assert len(emergency) == 0, summary
    assert len({row["task"] for row in jobs}) == 4, summary
    for row in jobs:
        assert int(row["end_ns"]) >= int(row["body_end_ns"]) >= int(row["start_ns"])
    return summary


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--binary", type=Path)
    parser.add_argument("--time-scale", type=float, default=0.03)
    parser.add_argument("--sim-end", type=float, default=600)
    parser.add_argument("--cases", nargs="+", default=["normal", "missing", "reject", "stall", "freeze", "overflow", "transition_fault", "shutdown"])
    parser.add_argument("--diagnose-io", action="store_true", help="Record optional SIMSTEP socket timing")
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    build_directory = tempfile.TemporaryDirectory(prefix="greenlight-build-") if args.binary is None else None
    build_path = Path(build_directory.name) if build_directory else None
    binary = args.binary.resolve() if args.binary else build_path / "greenlight_rt"
    if args.binary is None:
        subprocess.run(["make", "-s", "-C", str(ROOT / "controller"), f"BLD_DIR={build_path}"], check=True)
    meta = {"platform": subprocess.check_output(["uname", "-srm"], text=True).strip(),
            "sumo": subprocess.check_output(["sumo", "--version"], text=True).splitlines()[0],
            "time_scale": args.time_scale, "purpose": "runtime observations; not hard-RT validation",
            "binary_sha256": hashlib.sha256(binary.read_bytes()).hexdigest()}
    meta["io_diagnostics"] = args.diagnose_io
    (out / "metadata.json").write_text(json.dumps(meta, indent=2) + "\n")
    summaries = []
    for mode in args.cases:
        summary = case(binary, out / mode, mode, args.time_scale, args.sim_end,
                       controller_args=["--diagnose-io"] if args.diagnose_io else [])
        summaries.append(summary)
        print(json.dumps(summary), flush=True)
        (out / "summary.json").write_text(json.dumps(summaries, indent=2) + "\n")


if __name__ == "__main__":
    main()
