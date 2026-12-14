# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""The plugin opens pbrt-v4 scenes as USD stages."""

import os
import unittest

from pxr import Sdf, Tf, Usd, UsdGeom

import usd_scene_import_test as t


class OpenTest(t.StageTestCase):
    def test_fixture_opens_with_the_stage(self):
        stage = t.open_stage(t.data("minimal.pbrt"))
        prim = stage.GetDefaultPrim()
        self.assertTrue(prim)
        self.assertEqual(prim.GetPath(), "/Scene")
        self.assertEqual(prim.GetTypeName(), "Xform")
        self.assertEqual(UsdGeom.GetStageUpAxis(stage), "Y")
        self.assertEqual(UsdGeom.GetStageMetersPerUnit(stage), 1.0)
        self.assertEqual(stage.GetRootLayer().customLayerData["pbrt"]["version"], "v4")

    def test_include_and_import_files_are_listed(self):
        stage = t.open_stage(t.data("with_include.pbrt"))
        note = stage.GetRootLayer().customLayerData["pbrt"]
        self.assertEqual(list(note["includes"]),
                         ["camera_extra.pbrt", "materials.pbrt", "geometry/shapes.pbrt"])

    def test_the_format_is_the_pbrt_one(self):
        fmt = Sdf.FileFormat.FindByExtension("pbrt")
        self.assertTrue(fmt)
        self.assertEqual(fmt.formatId, "pbrt")
        self.assertEqual(fmt.target, "usd")

    def test_flattened_stage_matches_the_golden_files(self):
        self.assertGolden(t.data("minimal.pbrt"), t.data("minimal.usda"))
        self.assertGolden(t.data("with_include.pbrt"), t.data("with_include.usda"))

    def test_usdcat_flattens(self):
        code, out, err = t.run_tool("usdcat", "--flatten", t.data("minimal.pbrt"))
        self.assertEqual(code, 0, err)
        self.assertIn('def Xform "Scene"', out)
        self.assertIn("upAxis", out)

    def test_usdcat_writes_a_usda_file_from_the_pbrt_file(self):
        import tempfile
        with tempfile.TemporaryDirectory() as folder:
            target = os.path.join(folder, "scene.usda")
            code, out, err = t.run_tool("usdcat", t.data("minimal.pbrt"), "-o", target)
            self.assertEqual(code, 0, err)
            stage = Usd.Stage.Open(target)
            self.assertEqual(stage.GetDefaultPrim().GetPath(), "/Scene")

    def test_it_can_be_referenced_from_a_usd_file(self):
        stage = Usd.Stage.CreateInMemory()
        prim = stage.DefinePrim("/World/Imported", "Xform")
        prim.GetReferences().AddReference(t.data("minimal.pbrt"))
        self.assertTrue(stage.GetPrimAtPath("/World/Imported"))
        self.assertEqual(prim.GetTypeName(), "Xform")


class RejectedFilesTest(t.StageTestCase):
    def assertRejected(self, name, fragment):
        ok, err = t.open_in_subprocess(t.data(name))
        self.assertFalse(ok, "%s opened" % name)
        self.assertIn(fragment, err)
        return err

    def test_no_world_begin_is_an_error(self):
        self.assertRejected("no_world.pbrt", "no WorldBegin")

    def test_empty_file_is_an_error(self):
        self.assertRejected("empty.pbrt", "no WorldBegin")

    def test_unterminated_string_is_an_error_with_a_line(self):
        err = self.assertRejected("bad_string.pbrt", "unterminated string")
        self.assertIn("line 2", err)
        self.assertNotIn("unterminated.ply", err)

    def test_bad_number_is_an_error_with_a_line(self):
        err = self.assertRejected("bad_number.pbrt", "invalid number")
        self.assertIn("line 2", err)

    def test_include_without_a_name_is_an_error(self):
        self.assertRejected("include_no_name.pbrt", "no file name")

    def test_in_process_open_raises(self):
        with self.assertRaises(Tf.ErrorException) as context:
            Usd.Stage.Open(t.data("no_world.pbrt"))
        self.assertIn("no WorldBegin", str(context.exception))


if __name__ == "__main__":
    t.run()
