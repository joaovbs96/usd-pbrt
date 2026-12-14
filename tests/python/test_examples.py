# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""The example scripts in examples/ run and print what the documentation says.

Each script runs in a temporary copy of examples/, so nothing is written to the
source tree.
"""

import os
import shutil
import subprocess
import sys
import tempfile
import unittest

import usd_scene_import_test as t

EXAMPLES = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                         "..", "..", "examples"))


class ExamplesTest(t.StageTestCase):
    def setUp(self):
        self._folder = tempfile.TemporaryDirectory()
        self.folder = os.path.join(self._folder.name, "examples")
        shutil.copytree(EXAMPLES, self.folder)

    def tearDown(self):
        self._folder.cleanup()

    def run_example(self, script, *args):
        p = subprocess.run([sys.executable, "-B", script] + list(args), cwd=self.folder,
                           capture_output=True, text=True)
        self.assertEqual(p.returncode, 0, p.stderr)
        return p.stdout

    def test_open_stage_lists_the_prims(self):
        out = self.run_example("open_stage.py")
        lines = out.splitlines()
        for expected in ["/Scene Xform", "/Scene/Cameras/Camera Camera",
                         "/Scene/Shapes/Glass Sphere", "/Scene/Shapes/Gold Sphere",
                         "/Scene/Shapes/Floor Mesh", "/Scene/Lights/Dome DomeLight",
                         "/Scene/Materials/Gold Material", "/Scene/Render/Settings RenderSettings"]:
            self.assertIn(expected, lines)

    def test_open_stage_takes_a_path(self):
        out = self.run_example("open_stage.py", os.path.join(self.folder, "scene.pbrt"))
        self.assertIn("/Scene Xform", out.splitlines())

    def test_format_arguments(self):
        out = self.run_example("format_arguments.py")
        self.assertEqual(out.splitlines()[:2], ["/Scene", "True"])
        self.assertIn("/World/Imported/Lights", out.splitlines()[2])
        self.assertNotIn("invalid null prim", out)

    def test_the_example_scene_converts_without_drops(self):
        stage = t.open_stage(os.path.join(self.folder, "scene.pbrt"))
        note = stage.GetRootLayer().customLayerData["pbrt"]
        self.assertEqual(list(note.get("dropped", [])), [])
        self.assertEqual(note["maxDepth"], 9)


if __name__ == "__main__":
    t.run()
