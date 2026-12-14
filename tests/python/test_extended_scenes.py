# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""The scene folders of the pbrt-v4-scenes repository (downloaded separately, see
docs/building.md; skipped when they are not there) open with their shapes and a camera, finite bounds, and pass usdchecker."""

import math
import os
import unittest

from pxr import Usd, UsdGeom

import scene_sources
import usd_scene_import_test as t

# Files of those folders that are included by the scenes, not scenes.
INCLUDED = {"geometry.pbrt", "materials.pbrt"}
SCENES = [p for p in scene_sources.pbrt_v4_scenes_files()
          if os.path.basename(p) not in INCLUDED and not os.path.basename(p).startswith("camera-")]
name_of = scene_sources.name_of


@unittest.skipUnless(SCENES, "no downloaded pbrt-v4-scenes folders (set USD_SCENE_IMPORT_TEST_SCENES or PRISM_TEST_DATA_CACHE)")
class ExtendedScenesTest(t.StageTestCase):
    def test_every_scene_opens_with_shapes_a_camera_and_finite_bounds(self):
        for path in SCENES:
            with self.subTest(scene=name_of(path)):
                stage = t.open_stage(path)
                self.assertEqual(stage.GetDefaultPrim().GetPath(), "/Scene")
                shapes = stage.GetPrimAtPath("/Scene/Shapes").GetChildren()
                self.assertGreater(len(shapes), 0)
                self.assertGreaterEqual(len(stage.GetPrimAtPath("/Scene/Cameras").GetChildren()), 1)
                cache = UsdGeom.BBoxCache(Usd.TimeCode.Default(), [UsdGeom.Tokens.default_], True)
                box = cache.ComputeWorldBound(stage.GetDefaultPrim()).ComputeAlignedRange()
                self.assertFalse(box.IsEmpty())
                for v in list(box.GetMin()) + list(box.GetMax()):
                    self.assertTrue(math.isfinite(v))

    def test_every_scene_passes_usdchecker(self):
        for path in SCENES:
            with self.subTest(scene=name_of(path)):
                code, out, err = t.run_usdchecker(path)
                self.assertEqual(code, 0, out + err)


if __name__ == "__main__":
    t.run()
