"""Compile small C checks using the real queue, watchdog and timing modules."""
import csv
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class ControlTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.directory = tempfile.TemporaryDirectory(prefix="greenlight-control-")
        cls.out = Path(cls.directory.name)
        common = ["cc", "-std=c11", "-Wall", "-Wextra", "-Wpedantic",
                  "-D_POSIX_C_SOURCE=200809L", "-D_GNU_SOURCE",
                  "-I" + str(ROOT / "controller/include"), "-I" + str(ROOT / "common")]
        groups = {
            "control_checks": ["cmdq.c", "measurement.c", "eventlog.c", "tl_config.c"],
            "timing_checks": ["rt_task.c", "logbuf.c", "telemetry.c"],
            "release_checks": ["rt_task.c", "logbuf.c", "telemetry.c"],
            "data_checks": ["snapshot.c"],
            "signal_checks": ["signal_transition.c", "tl_config.c"],
            "emergency_core_checks": ["emergency_core.c", "tl_config.c"],
        }
        for name, sources in groups.items():
            subprocess.run(common + [str(ROOT / "tests" / (name + ".c"))]
                           + [str(ROOT / "controller/src" / source) for source in sources]
                           + ["-lpthread", "-o", str(cls.out / name)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.directory.cleanup()

    def check_case(self, name):
        subprocess.run([str(self.out / "control_checks"), name], check=True,
                       capture_output=True, text=True, timeout=3)

    def test_failsafe_admission_under_saturation(self):
        self.check_case("saturation")

    def test_batch_rejection_is_atomic(self):
        self.check_case("batch")

    def test_program_transition_cancels_old_phase_requests(self):
        self.check_case("program")

    def test_first_job_stall_is_detected(self):
        self.check_case("startup")

    def test_priority_and_fifo_order(self):
        self.check_case("priority")

    def test_critical_capacity_is_reserved_until_completion(self): self.check_case("reserved")
    def test_late_confirmation_cannot_become_success(self): self.check_case("late")
    def test_queue_contention_and_shutdown_complete(self): self.check_case("contention")

    def test_completion_and_release_grid(self):
        path = self.out / "jobs.csv"
        subprocess.run([str(self.out / "timing_checks"), str(path)], check=True,
                       capture_output=True, text=True, timeout=3)
        with path.open() as stream:
            rows = list(csv.DictReader(stream))
        self.assertEqual(len(rows), 1)
        row = rows[0]
        self.assertGreaterEqual(int(row["end_ns"]), int(row["body_end_ns"]))
        self.assertGreater(int(row["resynced_releases"]), 0)
        self.assertEqual(int(row["response_ns"]), int(row["end_ns"]) - int(row["release_ns"]))

    def test_new_publication_does_not_hide_old_sample(self):
        subprocess.run([str(self.out / "data_checks")], check=True, timeout=3)

    def test_emergency_core_state_and_deadlines(self):
        subprocess.run([str(self.out / "emergency_core_checks")], check=True, timeout=3)

    def test_convoy_holds_shared_green_until_follower_passes(self):
        subprocess.run([str(self.out / "emergency_core_checks"), "convoy"],check=True,timeout=3)

    def test_convoy_preserves_internal_junction_ownership(self):
        subprocess.run([str(self.out / "emergency_core_checks"), "internal"],check=True,timeout=3)

    def test_convoy_rejects_excess_duplicate_and_invalid_inputs(self):
        subprocess.run([str(self.out / "emergency_core_checks"), "scope"],check=True,timeout=3)

    def test_convoy_hold_timeout_fails_instead_of_restoring_under_follower(self):
        subprocess.run([str(self.out / "emergency_core_checks"), "hold"],check=True,timeout=3)

    def test_timed_signal_transitions_and_restoration(self):
        subprocess.run([str(self.out / "signal_checks")],check=True,timeout=3)

    def check_release(self, mode):
        path = self.out / (mode + ".csv")
        subprocess.run([str(self.out / "release_checks"), mode, str(path)],
                       check=True, capture_output=True, text=True, timeout=3)
        with path.open() as stream:
            rows = list(csv.DictReader(stream))
        if mode == "overload":
            self.assertEqual(sum(int(row["miss"]) for row in rows), 1)
            self.assertGreater(sum(int(row["cancelled_releases"]) for row in rows), 0)
        else:
            self.assertEqual(len(rows), 4)
            self.assertEqual([int(row["release_ns"]) - int(rows[0]["release_ns"]) for row in rows],
                             [0, 50000000, 100000000, 150000000])
            self.assertTrue(all(row["resynced_releases"] == "0" for row in rows))
            self.assertTrue(all(row["cancelled_releases"] == "0" for row in rows))

    def test_critical_late_wake_recovers_original_release(self): self.check_release("late")
    def test_critical_body_overrun_recovers_original_release(self): self.check_release("body")
    def test_critical_overload_fault_is_explicit(self): self.check_release("overload")

    def test_strict_fifo_does_not_accept_ordinary_policy(self):
        subprocess.run([str(self.out / "timing_checks"), "strict"], check=True, timeout=3)


if __name__ == "__main__":
    unittest.main()
