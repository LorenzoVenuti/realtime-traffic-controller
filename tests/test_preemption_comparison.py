"""Verify guest-wide configuration restoration without changing this machine."""
import importlib.util
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[1]
spec=importlib.util.spec_from_file_location('preemption',ROOT/'scripts/run_preemption_comparison.py')
comparison=importlib.util.module_from_spec(spec);spec.loader.exec_module(comparison)


class PreemptionComparisonTests(unittest.TestCase):
    def test_reads_actual_kernel_selector_format(self):
        self.assertEqual(comparison.selected_mode('none (voluntary) full'),'voluntary')
        with self.assertRaises(ValueError):comparison.selected_mode('mode unavailable')

    def test_restores_original_mode_after_failed_probe(self):
        state={'mode':'voluntary'};writes=[]
        def write(mode):state['mode']=mode;writes.append(mode)
        with self.assertRaisesRegex(RuntimeError,'probe failed'):
            with comparison.temporary_mode('full',read=lambda:state['mode'],write=write):
                self.assertEqual(state['mode'],'full')
                raise RuntimeError('probe failed')
        self.assertEqual(state['mode'],'voluntary')
        self.assertEqual(writes,['full','voluntary'])

    def test_does_not_overwrite_an_external_configuration_change(self):
        state={'mode':'voluntary'};writes=[]
        def write(mode):state['mode']=mode;writes.append(mode)
        with self.assertRaisesRegex(RuntimeError,'changed externally'):
            with comparison.temporary_mode('full',read=lambda:state['mode'],write=write):
                state['mode']='none'
        self.assertEqual(writes,['full'])

    def test_timed_out_probe_receives_cleanup_signal_before_returning(self):
        with tempfile.TemporaryDirectory() as directory:
            marker=Path(directory)/'cleaned'
            code=('import signal,time,pathlib,sys\n'
                  'def finish(*args):\n'
                  ' pathlib.Path(sys.argv[1]).write_text("cleaned");sys.exit(0)\n'
                  'signal.signal(signal.SIGTERM,finish)\n'
                  'while True:time.sleep(.01)\n')
            with self.assertRaises(subprocess.TimeoutExpired):
                comparison.run_probe([sys.executable,'-c',code,str(marker)],timeout=.5)
            self.assertEqual(marker.read_text(),'cleaned')
