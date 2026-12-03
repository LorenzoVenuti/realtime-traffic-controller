"""Prevent a live but unready recorder from missing the first activations."""
import importlib.util
import os
from pathlib import Path
import threading
import tempfile
import time
import unittest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('timing_capture', ROOT/'scripts/timing_capture.py')
capture = importlib.util.module_from_spec(spec)
spec.loader.exec_module(capture)


class RecorderProcess:
    def __init__(self, exit_code=None):
        self.exit_code = exit_code

    def poll(self):
        return self.exit_code


class CaptureReadinessTests(unittest.TestCase):
    def setUp(self):
        self.reader, self.writer = os.pipe()

    def tearDown(self):
        os.close(self.reader)
        os.close(self.writer)

    def test_running_without_ack_is_not_ready(self):
        with self.assertRaises(TimeoutError):
            capture.wait_for_enable_ack(RecorderProcess(), self.reader, timeout=.03)

    def test_waits_until_events_are_acknowledged(self):
        def acknowledge():
            time.sleep(.03)
            os.write(self.writer, b'ack\n')
        thread = threading.Thread(target=acknowledge)
        started = time.monotonic_ns()
        thread.start()
        try:
            ready = capture.wait_for_enable_ack(RecorderProcess(), self.reader, timeout=3)
        finally:
            thread.join(timeout=3)
        self.assertGreaterEqual(ready-started, 20000000)

    def test_failed_recorder_cannot_become_ready(self):
        with self.assertRaisesRegex(RuntimeError, 'exited'):
            capture.wait_for_enable_ack(RecorderProcess(1), self.reader)

    def test_unexpected_acknowledgement_is_rejected(self):
        os.write(self.writer, b'not-ready\n')
        with self.assertRaisesRegex(RuntimeError, 'unexpected'):
            capture.wait_for_enable_ack(RecorderProcess(), self.reader)

    def test_existing_control_file_is_preserved_on_start_failure(self):
        with tempfile.TemporaryDirectory() as directory:
            recorder = capture.PerfCapture(Path(directory)/'scheduler.data', 0, 1)
            existing = recorder.control_paths[0]
            existing.write_text('existing evidence')
            with self.assertRaises(FileExistsError):
                recorder.start()
            self.assertEqual(existing.read_text(), 'existing evidence')
