"""Protocol regressions against the real C client and controlled TCP peers."""
import contextlib
import ctypes
import os
from pathlib import Path
import socket
import struct
import subprocess
import tempfile
import threading
import time
import unittest

ROOT = Path(os.environ.get("GREENLIGHT_SOURCE_ROOT", Path(__file__).resolve().parents[1]))


def integer(value):
    return struct.pack("!I", value)


def string(value):
    data = value.encode()
    return integer(len(data)) + data


def block(payload, extended=False):
    if extended or len(payload) + 1 > 255:
        return b"\0" + integer(len(payload) + 5) + payload
    return bytes([len(payload) + 1]) + payload


def status(command):
    return block(bytes([command, 0]) + integer(0))


def subscription(name, value, domain=0xE2, variable=0x28, extended=False):
    return block(bytes([domain]) + string(name) + bytes([1, variable, 0, 9])
                 + struct.pack("!i", value), extended)


class Result(ctypes.Structure):
    _fields_ = [("domain", ctypes.c_int), ("object_id", ctypes.c_char * 64),
                ("value", ctypes.c_int)]


class IOMeasure(ctypes.Structure):
    _fields_ = [("enabled", ctypes.c_bool)] + [(name, ctypes.c_uint64) for name in (
        'wait_ns', 'send_ns', 'receive_ns', 'bytes_sent', 'bytes_received',
        'wait_calls', 'send_calls', 'receive_calls')]


@contextlib.contextmanager
def peer(reply=None, drip=False, repeat=1, delay=0):
    stopped = threading.Event()
    errors = []
    with socket.socket() as server:
        server.bind(("127.0.0.1", 0))
        server.listen(1)
        server.settimeout(2)

        def serve():
            try:
                connection, _ = server.accept()
                with connection:
                    connection.settimeout(2)
                    for _ in range(repeat):
                        header = connection.recv(4)
                        if len(header) != 4:
                            return
                        needed = struct.unpack("!I", header)[0] - 4
                        while needed:
                            data = connection.recv(needed)
                            if not data:
                                return
                            needed -= len(data)
                        if reply is None:
                            stopped.wait(2)
                        else:
                            if stopped.wait(delay):
                                return
                            packet = integer(len(reply) + 4) + reply
                            if drip:
                                for byte in packet:
                                    if stopped.wait(0.02):
                                        return
                                    connection.sendall(bytes([byte]))
                            else:
                                connection.sendall(packet)
                    stopped.wait(2)
            except (BrokenPipeError, ConnectionResetError):
                pass
            except Exception as error:
                errors.append(error)

        thread = threading.Thread(target=serve, daemon=True)
        thread.start()
        try:
            yield server.getsockname()[1]
        finally:
            stopped.set()
            thread.join(3)
            if thread.is_alive():
                raise AssertionError("TCP fixture did not stop")
            if errors:
                raise errors[0]


class TraCITests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.directory = tempfile.TemporaryDirectory(prefix="greenlight-traci-")
        library = Path(cls.directory.name) / "traci.so"
        subprocess.run(["cc", "-shared", "-fPIC", "-std=c11", "-D_POSIX_C_SOURCE=200809L",
                        "-I" + str(ROOT / "controller/include"),
                        str(ROOT / "controller/src/traci.c"), "-o", str(library)], check=True)
        cls.lib = ctypes.CDLL(str(library))
        cls.lib.traci_connect_retry.argtypes = [ctypes.c_char_p, ctypes.c_int, ctypes.c_double]
        cls.lib.traci_connect_retry.restype = ctypes.c_void_p
        cls.lib.traci_close.argtypes = [ctypes.c_void_p]
        cls.lib.traci_begin_io_measurement.argtypes = [ctypes.c_void_p]
        cls.lib.traci_end_io_measurement.argtypes = [ctypes.c_void_p]
        cls.lib.traci_end_io_measurement.restype = IOMeasure
        cls.lib.traci_simulation_step_ex.argtypes = [ctypes.c_void_p, ctypes.c_double,
                                                    ctypes.POINTER(Result), ctypes.c_int,
                                                    ctypes.POINTER(ctypes.c_int)]
        cls.lib.traci_get_vehicle_ids.argtypes = [ctypes.c_void_p, ctypes.c_void_p,
                                                 ctypes.POINTER(ctypes.c_int)]
        cls.lib.traci_get_tl_state.argtypes = [ctypes.c_void_p, ctypes.c_char_p,
                                              ctypes.c_char_p, ctypes.c_size_t]
        if hasattr(cls.lib, "traci_set_timeout_ms"):
            cls.lib.traci_set_timeout_ms.argtypes = [ctypes.c_void_p, ctypes.c_uint]
        if hasattr(cls.lib, "traci_set_cycle_deadline"):
            cls.lib.traci_set_cycle_deadline.argtypes = [ctypes.c_void_p, ctypes.c_uint64]

    @classmethod
    def tearDownClass(cls):
        cls.directory.cleanup()

    @contextlib.contextmanager
    def connected(self, reply=None, drip=False, timeout_ms=60):
        with peer(reply, drip) as port:
            connection = self.lib.traci_connect_retry(b"127.0.0.1", port, 0.5)
            self.assertTrue(connection)
            if hasattr(self.lib, "traci_set_timeout_ms"):
                self.assertEqual(self.lib.traci_set_timeout_ms(connection, timeout_ms), 0)
            try:
                yield connection
            finally:
                self.lib.traci_close(connection)

    def step(self, reply, capacity=48):
        rows = (Result * 48)()
        count = ctypes.c_int(999)
        with self.connected(reply) as connection:
            result = self.lib.traci_simulation_step_ex(connection, 0.1, rows, capacity,
                                                        ctypes.byref(count))
        return result, [(rows[i].domain, rows[i].object_id.decode(), rows[i].value)
                        for i in range(count.value)]

    def test_two_results_short_framing(self):
        reply = status(2) + integer(2) + subscription("incrocio1", 2)
        reply += subscription("det_last", 7, 0xED, 0x10)
        self.assertEqual(self.step(reply), (0, [(1, "incrocio1", 2), (2, "det_last", 7)]))

    def test_last_extended_result_is_preserved(self):
        reply = status(2) + integer(2) + subscription("incrocio1", 0, extended=True)
        reply += subscription("det_last", 3, 0xED, 0x10, True)
        self.assertEqual(self.step(reply), (0, [(1, "incrocio1", 0), (2, "det_last", 3)]))

    def test_zero_subscriptions_has_explicit_count(self):
        self.assertEqual(self.step(status(2) + integer(0)), (0, []))

    def test_missing_count_is_not_success(self):
        self.assertEqual(self.step(status(2))[0], -1)

    def test_truncated_last_result_rejects_whole_sample(self):
        reply = status(2) + integer(2) + subscription("first", 0)
        reply += subscription("last", 1)[:-1]
        self.assertEqual(self.step(reply), (-1, []))

    def test_duplicate_object_is_not_complete_sensing(self):
        reply = status(2) + integer(2) + subscription("same", 0) + subscription("same", 1)
        self.assertEqual(self.step(reply), (-1, []))

    def test_wrong_variable_is_rejected(self):
        self.assertEqual(self.step(status(2) + integer(1)
                                   + subscription("wrong", 0, variable=0x10)), (-1, []))

    def test_result_capacity_is_not_silent_truncation(self):
        reply = status(2) + integer(2) + subscription("one", 0) + subscription("two", 0)
        self.assertEqual(self.step(reply, capacity=1), (-1, []))

    def test_error_subscription_remains_missing(self):
        error = block(b"\xed" + string("bad_detector") + bytes([1, 0x10, 0xFF, 0x0C])
                      + string("missing"))
        reply = status(2) + integer(2) + subscription("good", 1) + error
        self.assertEqual(self.step(reply), (0, [(1, "good", 1)]))

    def vehicle_ids(self, names):
        value = b"\x0e" + integer(len(names)) + b"".join(map(string, names))
        reply = status(0xA4) + block(b"\xb4\x00" + string("") + value)
        ids = ((ctypes.c_char * 64) * 128)()
        count = ctypes.c_int(0)
        with self.connected(reply) as connection:
            result = self.lib.traci_get_vehicle_ids(connection, ids, ctypes.byref(count))
        return result, count.value

    def test_vehicle_capacity_is_accepted_exactly(self):
        self.assertEqual(self.vehicle_ids([f"car_{i}" for i in range(128)]), (0, 128))

    def test_emergency_beyond_capacity_produces_error(self):
        self.assertEqual(self.vehicle_ids([f"car_{i}" for i in range(128)]
                                          + ["emergency_late"]), (-1, 0))

    def test_long_vehicle_id_is_not_truncated(self):
        self.assertEqual(self.vehicle_ids(["x" * 64]), (-1, 0))

    def test_wrong_get_object_is_rejected(self):
        reply = status(0xA2) + block(b"\xb2\x20" + string("wrong") + b"\x0c" + string("rr"))
        with self.connected(reply) as connection:
            value = ctypes.create_string_buffer(32)
            self.assertEqual(self.lib.traci_get_tl_state(connection, b"expected", value, 32), -1)

    def test_zero_output_capacity_is_rejected(self):
        reply = status(0xA2) + block(b"\xb2\x20" + string("light") + b"\x0c" + string("rr"))
        with self.connected(reply) as connection:
            value = ctypes.create_string_buffer(1)
            self.assertEqual(self.lib.traci_get_tl_state(connection, b"light", value, 0), -1)

    def test_silent_peer_has_bounded_failure(self):
        with self.connected() as connection:
            value = ctypes.create_string_buffer(32)
            started = time.monotonic()
            self.assertEqual(self.lib.traci_get_tl_state(connection, b"light", value, 32), -1)
            self.assertLess(time.monotonic() - started, 0.5)

    def test_partial_reply_does_not_restart_deadline(self):
        reply = status(0xA2) + block(b"\xb2\x20" + string("light") + b"\x0c" + string("rr"))
        with self.connected(reply, drip=True) as connection:
            value = ctypes.create_string_buffer(32)
            started = time.monotonic()
            self.assertEqual(self.lib.traci_get_tl_state(connection, b"light", value, 32), -1)
            self.assertLess(time.monotonic() - started, 0.5)

    def test_cycle_budget_is_shared_across_requests(self):
        reply = status(0xA2) + block(b"\xb2\x20" + string("light") + b"\x0c" + string("rr"))
        with peer(reply, repeat=2, delay=0.04) as port:
            connection = self.lib.traci_connect_retry(b"127.0.0.1", port, 0.5)
            self.assertTrue(connection)
            try:
                self.lib.traci_set_timeout_ms(connection, 500)
                self.lib.traci_set_cycle_deadline(connection,
                    time.clock_gettime_ns(time.CLOCK_MONOTONIC) + 60000000)
                value = ctypes.create_string_buffer(32)
                started = time.monotonic()
                self.assertEqual(self.lib.traci_get_tl_state(connection, b"light", value, 32), 0)
                self.assertEqual(self.lib.traci_get_tl_state(connection, b"light", value, 32), -1)
                self.assertLess(time.monotonic() - started, 0.2)
            finally:
                self.lib.traci_close(connection)


    def test_io_profile_distinguishes_delayed_reply_from_transfer(self):
        reply = status(2) + integer(0)
        with peer(reply, delay=.04) as port:
            connection = self.lib.traci_connect_retry(b'127.0.0.1', port, .5)
            self.assertTrue(connection)
            try:
                self.lib.traci_set_timeout_ms(connection, 500)
                self.lib.traci_begin_io_measurement(connection)
                rows = (Result * 48)(); count = ctypes.c_int()
                started = time.monotonic_ns()
                self.assertEqual(self.lib.traci_simulation_step_ex(connection,.1,rows,48,ctypes.byref(count)),0)
                elapsed = time.monotonic_ns()-started
                io = self.lib.traci_end_io_measurement(connection)
                self.assertTrue(io.enabled)
                self.assertEqual((io.bytes_sent,io.bytes_received),(14,len(reply)+4))
                self.assertGreater(io.wait_ns,15000000)
                self.assertLessEqual(io.wait_ns+io.send_ns+io.receive_ns,elapsed+1000000)
                self.assertGreaterEqual(io.wait_calls,io.send_calls+io.receive_calls)
            finally:
                self.lib.traci_close(connection)

    def test_disabled_io_profile_is_unmeasured(self):
        with self.connected(status(2)+integer(0)) as connection:
            rows = (Result * 48)(); count = ctypes.c_int()
            self.assertEqual(self.lib.traci_simulation_step_ex(connection,.1,rows,48,ctypes.byref(count)),0)
            io = self.lib.traci_end_io_measurement(connection)
            self.assertFalse(io.enabled)
            self.assertEqual(io.wait_ns+io.send_ns+io.receive_ns,0)

    def test_failed_exchange_retains_its_wait_measurement(self):
        with self.connected() as connection:
            self.lib.traci_begin_io_measurement(connection)
            rows = (Result * 48)(); count = ctypes.c_int()
            self.assertEqual(self.lib.traci_simulation_step_ex(connection,.1,rows,48,ctypes.byref(count)),-1)
            io = self.lib.traci_end_io_measurement(connection)
            self.assertTrue(io.enabled)
            self.assertGreater(io.wait_ns,30000000)
            self.assertEqual((io.bytes_sent,io.bytes_received),(14,0))

    def test_io_profiles_reset_between_exchanges(self):
        reply = status(2)+integer(0)
        with peer(reply,repeat=2) as port:
            connection = self.lib.traci_connect_retry(b'127.0.0.1',port,.5)
            self.assertTrue(connection)
            try:
                for _ in range(2):
                    self.lib.traci_begin_io_measurement(connection)
                    rows=(Result*48)();count=ctypes.c_int()
                    self.assertEqual(self.lib.traci_simulation_step_ex(connection,.1,rows,48,ctypes.byref(count)),0)
                    io=self.lib.traci_end_io_measurement(connection)
                    self.assertEqual((io.bytes_sent,io.bytes_received),(14,len(reply)+4))
                    self.assertFalse(self.lib.traci_end_io_measurement(connection).enabled)
            finally:
                self.lib.traci_close(connection)


if __name__ == "__main__":
    unittest.main()
