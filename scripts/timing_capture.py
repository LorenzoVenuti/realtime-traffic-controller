"""Bounded, opt-in perf capture for isolated Linux timing experiments."""
import os
from pathlib import Path
import select
import subprocess
import time


def wait_for_enable_ack(process, descriptor, timeout=30):
    """An alive perf process is insufficient: wait until it enables events."""
    deadline = time.monotonic() + timeout
    received = b""
    while True:
        if process.poll() is not None:
            raise RuntimeError("perf exited before acknowledging capture readiness")
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise TimeoutError("perf did not acknowledge capture readiness")
        if not select.select([descriptor], [], [], min(.1, remaining))[0]:
            continue
        chunk = os.read(descriptor, 64)
        if not chunk:
            raise RuntimeError("perf control acknowledgement channel closed")
        received += chunk
        if b"\n" in received:
            if received.partition(b"\n")[0] != b"ack":
                raise RuntimeError("unexpected perf control acknowledgement")
            return time.monotonic_ns()
        if len(received) > 64:
            raise RuntimeError("invalid perf control acknowledgement")


class PerfCapture:
    def __init__(self, path, cpu, duration):
        self.path = Path(path)
        self.cpu = cpu
        self.duration = duration
        self.process = None
        self.log = None
        self.exit_code = None
        self.ready_at_ns = None
        self.control_paths = [self.path.with_suffix(".control"), self.path.with_suffix(".ack")]
        self.created_control_paths = []
        self.control_descriptors = []

    def _release_control(self):
        for descriptor in self.control_descriptors:
            os.close(descriptor)
        self.control_descriptors.clear()
        for path in self.created_control_paths:
            path.unlink(missing_ok=True)
        self.created_control_paths.clear()

    def _stop_process(self):
        if self.process.poll() is None:
            subprocess.run(["sudo","-n","kill","-INT","--",str(-self.process.pid)],check=True)
        try:
            return self.process.wait(timeout=15)
        except subprocess.TimeoutExpired:
            subprocess.run(["sudo","-n","kill","-TERM","--",str(-self.process.pid)],check=True)
            try:
                return self.process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                subprocess.run(["sudo","-n","kill","-KILL","--",str(-self.process.pid)],check=True)
                return self.process.wait(timeout=3)

    def start(self):
        self.log = self.path.with_suffix(".log").open("w")
        command = ["sudo","-n","perf","record","-a","-C",str(self.cpu),"-k","mono",
                   "-o",str(self.path),"--delay=-1",
                   "--control=fifo:"+','.join(str(path) for path in self.control_paths)]
        for event in ("sched:sched_switch","sched:sched_wakeup","timer:hrtimer_start",
                      "timer:hrtimer_expire_entry","timer:hrtimer_expire_exit",
                      "irq:irq_handler_entry","irq:irq_handler_exit"):
            command += ["-e",event]
        command += ["--","sleep",str(int(self.duration)+30)]
        try:
            for path in self.control_paths:
                os.mkfifo(path, 0o600)
                self.created_control_paths.append(path)
                self.control_descriptors.append(os.open(path, os.O_RDWR | os.O_NONBLOCK))
            self.process = subprocess.Popen(command,stdout=subprocess.DEVNULL,stderr=self.log,start_new_session=True)
            os.write(self.control_descriptors[0], b"enable\n")
            self.ready_at_ns = wait_for_enable_ack(self.process, self.control_descriptors[1])
        except BaseException:
            try:
                if self.process is not None:
                    self._stop_process()
            finally:
                self.process = None
                self.log.close()
                self._release_control()
            raise

    def stop(self):
        try:
            self.exit_code = self._stop_process()
        finally:
            self.log.close()
            self._release_control()
        if self.path.is_file():
            subprocess.run(["sudo","-n","chown",f"{os.getuid()}:{os.getgid()}",str(self.path)],check=True)
            with self.path.with_suffix(".txt").open("w") as output:
                subprocess.run(["perf","script","--ns","--header","-i",str(self.path)],
                               stdout=output,check=True)
        return self.exit_code
