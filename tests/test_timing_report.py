"""Evidence presentation must retain failures, provenance and missing data."""
import csv
import importlib.util
import json
from pathlib import Path
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("timing_report", ROOT/"scripts/timing_report.py")
report = importlib.util.module_from_spec(spec)
spec.loader.exec_module(report)


class TimingReportTests(unittest.TestCase):
    def write_io_fixture(self, root, wait_ns=140000000, io_end=1170000000):
        (root/'jobs.csv').write_text(
            'task,job_seq,release_ns,start_ns,end_ns,response_ns,miss,period_ns,deadline_ns,simstep_roundtrip_ns\n'
            'traci_gateway,0,1000000000,1010000000,1180000000,180000000,1,50000000,100000000,150000000\n')
        (root/'metadata.json').write_text(json.dumps({'kind':'runtime','completed':True}))
        (root/'gateway_io.csv').write_text(
            'sim_time_s,start_ns,end_ns,result,wait_ns,send_ns,receive_ns,bytes_sent,bytes_received,wait_calls,send_calls,receive_calls\n'
            f'.1,1020000000,{io_end},0,{wait_ns},1000000,2000000,14,100,3,1,2\n')

    def test_io_breakdown_is_matched_without_adding_it_to_response(self):
        with tempfile.TemporaryDirectory() as directory:
            root=Path(directory);self.write_io_fixture(root)
            result=report.load_run('I/O fixture',root)
        job=result['tasks'][0]['worst']
        self.assertEqual(result['state'],'fail')
        self.assertEqual(job['response'],180)
        self.assertEqual(job['simstep'],150)
        self.assertEqual(job['io']['wait'],140)
        self.assertEqual(job['io']['other'],7)

    def test_inconsistent_io_components_cannot_be_accepted(self):
        with tempfile.TemporaryDirectory() as directory:
            root=Path(directory);self.write_io_fixture(root,wait_ns=200000000)
            result=report.load_run('Invalid I/O fixture',root)
        self.assertEqual(result['state'],'incomplete')
        self.assertTrue(any('I/O incoerenti' in issue for issue in result['issues']))

    def test_io_outside_job_interval_is_not_attributed_to_it(self):
        with tempfile.TemporaryDirectory() as directory:
            root=Path(directory);self.write_io_fixture(root,io_end=1210000000)
            result=report.load_run('Unmatched I/O fixture',root)
        self.assertEqual(result['state'],'incomplete')
        self.assertIsNone(result['tasks'][0]['worst']['io'])

    def test_failed_io_cannot_be_green_even_without_job_misses(self):
        with tempfile.TemporaryDirectory() as directory:
            root=Path(directory);self.write_io_fixture(root,wait_ns=40000000,io_end=1070000000)
            jobs=(root/'jobs.csv').read_text().replace('1180000000,180000000,1','1080000000,80000000,0')
            (root/'jobs.csv').write_text(jobs)
            io=(root/'gateway_io.csv').read_text().replace('1070000000,0,','1070000000,-1,')
            (root/'gateway_io.csv').write_text(io)
            (root/'metadata.json').write_text(json.dumps({'kind':'controller','completed':True}))
            (root/'validation.json').write_text(json.dumps({'passed':True}))
            result=report.load_run('Failed exchange',root)
        self.assertEqual(result['tasks'][0]['misses'],0)
        self.assertEqual(result['state'],'fail')

    def test_published_failure_is_not_green_or_smoothed_away(self):
        result = report.load_run("Historical",ROOT/"results/convoy_validation/nominal")
        self.assertEqual(result["state"],"fail")
        tasks = {item["name"]:item for item in result["tasks"]}
        self.assertEqual(tasks["emergency_handler"]["misses"],3)
        self.assertEqual(tasks["emergency_handler"]["cancelled"],8)
        self.assertEqual(tasks["traci_gateway"]["misses"],6)
        self.assertEqual(tasks["traci_gateway"]["skips"],22)
        self.assertAlmostEqual(max(point["response"] for point in tasks["emergency_handler"]["series"]),132.256113)
        self.assertIsNone(tasks["emergency_handler"]["worst"]["tail"])
        self.assertFalse(result["hard_rt_proven"])

    def test_missing_data_never_means_zero_misses_and_pass(self):
        with tempfile.TemporaryDirectory() as directory:
            result = report.load_run("Missing",directory)
        self.assertEqual(result["state"],"incomplete")
        self.assertEqual(result["tasks"],[])

    def test_lost_release_is_exposed_even_when_miss_flags_are_zero(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            fields = ["task","job_seq","release_ns","start_ns","end_ns","response_ns","miss"]
            with (root/"jobs.csv").open("w") as stream:
                writer = csv.DictWriter(stream,fieldnames=fields);writer.writeheader()
                for sequence,release in enumerate([1000000000,1100000000]):
                    writer.writerow(dict(task="emergency_handler",job_seq=sequence,release_ns=release,
                                         start_ns=release+1000,end_ns=release+2000,response_ns=2000,miss=0))
            (root/"metadata.json").write_text(json.dumps({"completed":True}))
            (root/"validation.json").write_text(json.dumps({"passed":True}))
            result = report.load_run("Lost activation",root)
        self.assertEqual(result["state"],"incomplete")
        self.assertTrue(any("Release mancanti" in issue for issue in result["issues"]))

    def test_incomplete_probe_cannot_become_a_successful_measurement(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root/"probe.csv").write_text("sample,target_ns,woke_ns,lateness_ns,armed_ns\n0,1000000000,1130000000,130000000,990000000\n")
            (root/"metadata.json").write_text(json.dumps({"completed":False,"period_ms":50}))
            result = report.load_run("Probe",root)
        self.assertEqual(result["state"],"incomplete")
        self.assertEqual(result["tasks"][0]["reference_overruns"],1)
        self.assertEqual(result["tasks"][0]["misses"],0)

    def test_html_escapes_embedded_data_and_handles_corrupt_runs(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root/"metadata.json").write_text("invalid JSON")
            output = root/"report.html"
            data = report.build_report([("</script><script>bad()</script>",root)],output)
            html = output.read_text()
        self.assertEqual(data["runs"][0]["state"],"incomplete")
        self.assertNotIn("</script><script>bad()",html)
        self.assertNotIn("__REPORT_DATA__",html)

    def test_trace_export_recovery_is_diagnostic_and_never_nominal_acceptance(self):
        with tempfile.TemporaryDirectory() as directory:
            root=Path(directory)
            (root/'jobs.csv').write_text('task,job_seq,release_ns,start_ns,end_ns,response_ns,miss\nemergency_handler,0,1000000000,1000001000,1000002000,2000,0\n')
            metadata={'kind':'runtime','completed':False,'samples_collected':1,'samples_requested':1}
            (root/'metadata.json').write_text(json.dumps(metadata))
            (root/'trace-recovery.json').write_text(json.dumps({'exit':0,'measurement_complete':True}))
            self.assertEqual(report.load_run('Recovered',root)['state'],'diagnostic')
            metadata['kind']='controller'
            (root/'metadata.json').write_text(json.dumps(metadata))
            (root/'validation.json').write_text(json.dumps({'passed':True}))
            self.assertNotEqual(report.load_run('Controller',root)['state'],'pass')


if __name__ == "__main__":
    unittest.main()
