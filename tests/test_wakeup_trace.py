"""A trace must support the claimed timer/dispatch boundary and retain loss."""
import csv
import importlib.util
from pathlib import Path
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[1]
spec=importlib.util.spec_from_file_location('wakeup_trace',ROOT/'scripts/analyze_wakeup_trace.py')
trace=importlib.util.module_from_spec(spec);spec.loader.exec_module(trace)


class WakeupTraceTests(unittest.TestCase):
    def run_trace(self,extra=''):
        with tempfile.TemporaryDirectory() as directory:
            root=Path(directory)
            row={'task':'emergency_handler','job_seq':1,'release_ns':1000000000,
                 'start_ns':1127000000,'miss':1,'sleep_enter_ns':951000000}
            with (root/'jobs.csv').open('w') as stream:
                writer=csv.DictWriter(stream,fieldnames=row);writer.writeheader();writer.writerow(row)
            text='''# clockid: monotonic (1)
swapper 0 [000] 0.949900000: timer:hrtimer_expire_entry: hrtimer=0x123 function=hrtimer_wakeup now=949900000
emergency_handl 8 [000] 0.951500000: timer:hrtimer_start: hrtimer=0x123 function=hrtimer_wakeup expires=1000000000 softexpires=1000000000
swapper 0 [000] 1.126800000: timer:hrtimer_expire_entry: hrtimer=0x123 function=hrtimer_wakeup now=1126800000
swapper 0 [000] 1.126850000: sched:sched_wakeup: comm=emergency_handl pid=8 prio=5 target_cpu=000
swapper 0 [000] 1.126900000: sched:sched_switch: prev_comm=swapper prev_pid=0 prev_state=R ==> next_comm=emergency_handl next_pid=8
'''
            (root/'scheduler.txt').write_text(text+extra)
            return trace.analyze(root/'jobs.csv',root/'scheduler.txt')

    def test_late_timer_is_separate_from_ready_queue_wait(self):
        result=self.run_trace()['misses'][0]
        self.assertEqual(result['classification'],'timer_delivery')
        self.assertAlmostEqual(result['timer_delay_ms'],126.8)
        self.assertAlmostEqual(result['runnable_to_switch_ms'],.05)
        self.assertAlmostEqual(result['switch_to_start_ms'],.1)

    def test_lost_events_prevent_complete_causal_attribution(self):
        result=self.run_trace('PERF_RECORD_LOST 12 events\n')
        self.assertGreater(result['lost_event_records'],0)
        self.assertEqual(result['misses'][0]['classification'],'trace_incomplete')

    def test_missing_trace_does_not_invent_zero_timer_latency(self):
        with tempfile.TemporaryDirectory() as directory:
            root=Path(directory)
            (root/'jobs.csv').write_text('task,job_seq,release_ns,start_ns,miss\nemergency_handler,1,1000000000,1127000000,1\n')
            (root/'scheduler.txt').write_text('')
            result=trace.analyze(root/'jobs.csv',root/'scheduler.txt')['misses'][0]
        self.assertIsNone(result['timer_delay_ms'])
        self.assertEqual(result['classification'],'unresolved')

    def test_miss_before_first_trace_event_exposes_coverage_gap(self):
        with tempfile.TemporaryDirectory() as directory:
            root=Path(directory)
            (root/'jobs.csv').write_text('task,job_seq,release_ns,start_ns,miss,sleep_enter_ns\nemergency_handler,1,1000000000,1127000000,1,951000000\n')
            (root/'scheduler.txt').write_text('# clockid: monotonic (1)\nswapper 0 [000] 1.300000000: irq:irq_handler_entry: irq=10 name=arch_timer\n')
            result=trace.analyze(root/'jobs.csv',root/'scheduler.txt')
        self.assertEqual(result['first_event_ns'],1300000000)
        self.assertEqual(result['misses'][0]['classification'],'trace_outside_coverage')
        self.assertIsNone(result['misses'][0]['timer_delay_ms'])
