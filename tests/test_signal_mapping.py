"""Check compiled planner directions against SUMO's actual controlled links."""
import csv
from pathlib import Path
import re
import subprocess
import tempfile
import unittest
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
SCENARIO = ROOT / "scenarios/test1_4"


class SignalMappingTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.directory = tempfile.TemporaryDirectory(prefix="greenlight-signal-mapping-")
        out = Path(cls.directory.name)
        probe = out / "mapping.c"
        probe.write_text('''#include <stdio.h>
#include "tl_config.h"
int main(void)
{
    for (int i = 0; i < GL_NUM_INTERSECTIONS; ++i) {
        const gl_tl_config_t *cfg = gl_tl_cfg(i);
        for (int p = 0; p < 2; ++p) {
            const gl_direction_t *dirs = p ? cfg->dirs_phase2 : cfg->dirs_phase0;
            int count = p ? cfg->n_dirs_phase2 : cfg->n_dirs_phase0;
            for (int j = 0; j < count; ++j)
                printf("%s,%d,%s\\n", GL_TL_IDS[i], p ? 2 : 0, GL_DIR_NAMES[dirs[j]]);
        }
    }
    return 0;
}
''')
        binary = out / "mapping"
        subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Wpedantic",
                        "-I" + str(ROOT / "controller/include"),
                        "-I" + str(ROOT / "common"), str(probe),
                        str(ROOT / "controller/src/tl_config.c"),
                        "-o", str(binary)], check=True, timeout=30)
        output = subprocess.check_output([str(binary)], text=True, timeout=3)
        cls.mapping = list(csv.reader(output.splitlines()))

    @classmethod
    def tearDownClass(cls):
        cls.directory.cleanup()

    def test_planner_directions_match_controlled_signal_links(self):
        network = ET.parse(SCENARIO / "incrocio_test1.net.xml").getroot()
        lane_edges = {lane.get("id"): edge.get("id")
                      for edge in network.findall("edge") for lane in edge.findall("lane")}
        approaches = {}
        for detector in ET.parse(SCENARIO / "detectors.add.xml").getroot():
            if detector.tag != "laneAreaDetector":
                continue
            match = re.fullmatch(r"det_(incrocio\d+)_([WENS])_\d+", detector.get("id", ""))
            self.assertIsNotNone(match, detector.attrib)
            key = match.groups()
            approaches.setdefault(key, set()).add(lane_edges[detector.get("lane")])
        programs = {tl.get("id"): [phase.get("state") for phase in tl.findall("phase")]
                    for tl in ET.parse(SCENARIO / "tllogic_static.add.xml").getroot()
                    if tl.tag == "tlLogic" and tl.get("programID") == "static_rt"}
        configured = [(tl, direction) for tl, _, direction in self.mapping]
        self.assertEqual(len(configured), len(set(configured)), "An approach belongs to both green groups")
        self.assertEqual(set(configured), set(approaches), "Planner and detector approaches differ")
        for tl, phase_text, direction in self.mapping:
            with self.subTest(intersection=tl, direction=direction):
                phase = int(phase_text)
                edges = approaches[(tl, direction)]
                links = {int(connection.get("linkIndex"))
                         for connection in network.findall("connection")
                         if connection.get("tl") == tl and connection.get("from") in edges}
                self.assertTrue(links, (tl, direction, "No controlled links"))
                exclusive_phases = set()
                for index in links:
                    greens = {p for p in (0, 2) if programs[tl][p][index] in "gG"}
                    # A right turn can remain green in both main phases; it
                    # does not determine the queue's main service group.
                    if len(greens) == 1:
                        exclusive_phases.update(greens)
                self.assertEqual(exclusive_phases, {phase},
                                 f"{tl}/{direction}: planner phase {phase}, "
                                 f"SUMO service phases {sorted(exclusive_phases)}")


if __name__ == "__main__":
    unittest.main()
