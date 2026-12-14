# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""Scenes with many object instances."""

import os
import tempfile
import time
import unittest

from pxr import UsdGeom

import usd_scene_import_test as t

COUNT = 20000


class ManyInstancesTest(t.StageTestCase):
    def test_every_instance_is_authored_in_linear_time(self):
        text = 'WorldBegin\nObjectBegin "leaf"\nShape "sphere"\nObjectEnd\n'
        text += "".join('Translate 1 0 0\nObjectInstance "leaf"\n' for _ in range(COUNT))
        with tempfile.TemporaryDirectory() as directory:
            path = os.path.join(directory, "many.pbrt")
            with open(path, "w") as scene:
                scene.write(text)
            start = time.monotonic()
            stage = t.open_stage(path)
            seconds = time.monotonic() - start
            shapes = stage.GetPrimAtPath("/Scene/Shapes").GetChildren()
            self.assertEqual(len(shapes), COUNT)
            for prim in (shapes[0], shapes[-1]):
                self.assertTrue(prim.IsInstanceable() and prim.HasAuthoredReferences())
            last = UsdGeom.Xformable(shapes[-1]).GetLocalTransformation()
            self.assertEqual(last.ExtractTranslation()[0], COUNT)
            # Generous: defining each prim through the stage took far longer.
            self.assertLess(seconds, 60)


if __name__ == "__main__":
    unittest.main()
