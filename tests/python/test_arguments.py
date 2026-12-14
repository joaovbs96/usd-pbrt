# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""The invalidValues file format argument and the colour space tag on colour
constants."""

import os
import tempfile
import unittest

from pxr import Tf, UsdShade

import usd_scene_import_test as t

# RGB values in Rec. 2020: the material's are tagged, the light's converted.
REC2020_LIGHT = """Camera "perspective"
ColorSpace "rec2020"
WorldBegin
LightSource "point" "rgb I" [ 1 1 1 ]
Material "diffuse" "rgb reflectance" [ 0.1 0.8 0.2 ]
Shape "sphere"
"""


class InvalidValuesTest(t.StageTestCase):
    def test_drop_is_the_default_and_keeps_the_rest(self):
        for args in ({}, {"invalidValues": "drop"}, {"invalidValues": "DROP"}):
            with self.subTest(args=args):
                stage = t.open_stage(t.data("unsupported.pbrt"), **args)
                shapes = [p.GetName() for p in stage.GetPrimAtPath("/Scene/Shapes").GetChildren()]
                self.assertTrue(any(name.startswith("sphere") for name in shapes), shapes)
                dropped = stage.GetRootLayer().customLayerData["pbrt"]["dropped"]
                self.assertGreater(len(dropped), 0)

    def test_refuse_refuses_a_file_with_a_dropped_element(self):
        for value in ("refuse", "Refuse"):
            with self.subTest(value=value):
                with self.assertRaises(Tf.ErrorException) as context:
                    t.open_stage(t.data("unsupported.pbrt"), invalidValues=value)
                self.assertIn("refused", str(context.exception))

    def test_refuse_opens_a_file_with_nothing_to_drop(self):
        stage = t.open_stage(t.data("minimal.pbrt"), invalidValues="refuse")
        self.assertEqual(stage.GetDefaultPrim().GetPath(), "/Scene")
        self.assertTrue(stage.GetPrimAtPath("/Scene/Shapes"))

    def test_an_unknown_value_is_an_error_that_does_not_echo_it(self):
        for value in ("zzmarker", "warn", "error", ""):
            with self.subTest(value=value):
                with self.assertRaises(Tf.ErrorException) as context:
                    t.open_stage(t.data("minimal.pbrt"), invalidValues=value)
                # USD adds its own line with the whole path; the plugin's line
                # names the argument and not the value.
                ours = [line for line in str(context.exception).splitlines()
                        if "must be drop or refuse" in line]
                self.assertEqual(len(ours), 1)
                self.assertIn("invalidValues", ours[0])
                self.assertNotIn("zzmarker", ours[0])

    def test_refuse_in_a_subprocess_names_the_argument(self):
        ok, err = t.open_in_subprocess(
            t.data("unsupported.pbrt") + ":SDF_FORMAT_ARGS:invalidValues=refuse")
        self.assertFalse(ok)
        self.assertIn("invalidValues=refuse", err)


class ColourSpaceTest(t.StageTestCase):
    def constants(self, stage):
        found = []
        for prim in stage.Traverse():
            if prim.GetPath().HasPrefix("/Scene/Materials") and prim.IsA(UsdShade.Shader):
                for shader_input in UsdShade.Shader(prim).GetInputs():
                    attr = shader_input.GetAttr()
                    if str(attr.GetTypeName()) == "color3f" and not shader_input.HasConnectedSource():
                        found.append(attr)
        return found

    def test_colour_constants_are_tagged_linear_rec709(self):
        stage = t.open_stage(t.data("lights.pbrt"))
        found = self.constants(stage)
        self.assertGreaterEqual(len(found), 3)  # base_color and the emission colours
        for attr in found:
            self.assertEqual(attr.GetColorSpace(), "lin_rec709", attr.GetPath())

    def test_the_default_base_color_is_tagged(self):
        stage = t.open_stage(t.data("minimal.pbrt"))
        names = {a.GetName(): a for a in self.constants(stage)}
        self.assertEqual(names["inputs:base_color"].GetColorSpace(), "lin_rec709")

    def test_a_colour_space_other_than_srgb_tags_material_colours(self):
        with tempfile.TemporaryDirectory() as folder:
            path = os.path.join(folder, "rec2020.pbrt")
            with open(path, "w", newline="") as f:
                f.write(REC2020_LIGHT)
            stage = t.open_stage(path)
            names = {a.GetName(): a for a in self.constants(stage)}
            base = names["inputs:base_color"]
            self.assertEqual(base.GetColorSpace(), "lin_rec2020")
            self.assertVecClose(base.Get(), (0.1, 0.8, 0.2))
            # Nothing is dropped: the file opens with invalidValues=refuse.
            t.open_stage(path, invalidValues="refuse")


if __name__ == "__main__":
    t.run()
