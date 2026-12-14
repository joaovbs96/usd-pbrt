# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""pbrt materials and textures become MaterialX open_pbr_surface networks."""

import os
import unittest

from pxr import Gf, Sdf, Usd, UsdGeom, UsdShade

import usd_scene_import_test as t


def shader_of(material):
    out = material.GetSurfaceOutput("mtlx")
    source = out.GetConnectedSource()
    return UsdShade.Shader(source[0].GetPrim())


def value(shader, name):
    shader_input = shader.GetInput(name)
    return shader_input.Get() if shader_input else None


def upstream(shader, name):
    shader_input = shader.GetInput(name)
    if not shader_input or not shader_input.HasConnectedSource():
        return None
    return UsdShade.Shader(shader_input.GetConnectedSource()[0].GetPrim())


class MaterialsTest(t.StageTestCase):
    @classmethod
    def setUpClass(cls):
        cls.path = t.data("material_gallery.pbrt")
        cls.stage = t.open_stage(cls.path)

    def material(self, shape):
        prim = self.stage.GetPrimAtPath("/Scene/Shapes/" + shape)
        self.assertTrue(prim, shape)
        bound = UsdShade.MaterialBindingAPI(prim).ComputeBoundMaterial()[0]
        self.assertTrue(bound, shape)
        return bound

    def surface(self, shape):
        shader = shader_of(self.material(shape))
        self.assertEqual(shader.GetIdAttr().Get(), "ND_open_pbr_surface_surfaceshader")
        return shader

    def test_named_materials_are_shared_and_named_after_their_pbrt_name(self):
        self.assertEqual(self.material("paper").GetPath(), "/Scene/Materials/paper")
        self.assertEqual(self.material("paper_1").GetPath(), "/Scene/Materials/paper")
        for name in ("painted", "varnish", "glass", "gold", "mirror", "leaf", "boundary"):
            self.assertEqual(self.material(name).GetPath(), "/Scene/Materials/" + name)

    def test_equal_inline_materials_share_one_usd_material(self):
        a, b, c = (self.material(n).GetPath() for n in ("sphere", "sphere_1", "sphere_2"))
        self.assertEqual(a, b)
        self.assertNotEqual(a, c)
        self.assertEqual(str(a), "/Scene/Materials/Inline_diffuse")

    def test_diffuse(self):
        s = self.surface("paper")
        self.assertEqual(value(s, "base_color"), Gf.Vec3f(0.8, 0.75, 0.7))
        self.assertEqual(value(s, "specular_weight"), 0.0)
        self.assertEqual(s.GetInput("base_color").GetAttr().GetColorSpace(), "lin_rec709")

    def test_coated_diffuse(self):
        s = self.surface("varnish")
        self.assertEqual(value(s, "coat_weight"), 1.0)
        self.assertAlmostEqual(value(s, "coat_ior"), 1.5, places=6)
        # alpha = sqrt(0.05) = 0.2236; OpenPBR roughness = sqrt(alpha)
        self.assertAlmostEqual(value(s, "coat_roughness"), 0.05 ** 0.25, places=5)
        base = value(s, "base_color")
        # The coat darkens and the matching compensates: the base is not the reflectance.
        self.assertNotEqual(base, Gf.Vec3f(0.4, 0.1, 0.05))
        self.assertTrue(all(0 <= c <= 1 for c in base))

    def test_dielectrics(self):
        glass = self.surface("glass")
        self.assertEqual(value(glass, "transmission_weight"), 1.0)
        self.assertAlmostEqual(value(glass, "specular_ior"), 1.5168, places=4)
        pane = self.surface("pane")
        self.assertTrue(value(pane, "geometry_thin_walled"))
        frosted = self.surface("frosted")
        node = upstream(frosted, "specular_roughness")
        self.assertEqual(node.GetIdAttr().Get(), "ND_power_float")

    def test_conductors(self):
        gold = self.surface("gold")
        self.assertEqual(value(gold, "base_metalness"), 1.0)
        base = value(gold, "base_color")
        self.assertGreater(base[0], base[2])  # gold is yellow-red
        # alphas sqrt(0.2) and sqrt(0.05): 1 - 0.2236 / 0.4472 = 0.5
        self.assertAlmostEqual(value(gold, "specular_roughness_anisotropy"), 0.5, places=5)
        mirror = self.surface("mirror")
        for c in value(mirror, "base_color"):
            self.assertAlmostEqual(c, 0.9, places=5)

    def test_coated_conductor(self):
        s = self.surface("lacquered")
        self.assertEqual(value(s, "base_metalness"), 1.0)
        self.assertEqual(value(s, "coat_weight"), 1.0)
        self.assertAlmostEqual(value(s, "coat_roughness"), 0.01 ** 0.25, places=5)
        # The coat roughens OpenPBR's metal to alpha^2 = r_spec^4 + 2 r_coat^4; the
        # specular roughness makes that pbrt's lobe width seen through the coat:
        # ((1.5 a_cond)^1.5 + (0.88 * 0.5 a_coat)^1.5)^(1/1.5) with a = sqrt(roughness).
        target = ((1.5 * 0.2 ** 0.5) ** 1.5 + (0.44 * 0.01 ** 0.5) ** 1.5) ** (1 / 1.5)
        rough = value(s, "specular_roughness") ** 4 + 2 * value(s, "coat_roughness") ** 4
        self.assertAlmostEqual(rough ** 0.5, target, places=5)

    def test_diffuse_transmission(self):
        s = self.surface("leaf")
        self.assertTrue(value(s, "geometry_thin_walled"))
        self.assertEqual(value(s, "subsurface_weight"), 1.0)
        # S = R + T per channel (OpenPBR's thin-walled mode): green 0.4 + 0.3 = 0.7
        self.assertAlmostEqual(value(s, "subsurface_color")[1], 0.7, places=5)

    def test_mix_is_a_mix_of_two_surfaces(self):
        material = self.material("halfglass")
        mix = shader_of(material)
        self.assertEqual(mix.GetIdAttr().Get(), "ND_mix_surfaceshader")
        self.assertAlmostEqual(value(mix, "mix"), 0.3, places=6)
        bg, fg = upstream(mix, "bg"), upstream(mix, "fg")
        self.assertEqual(value(bg, "base_color"), Gf.Vec3f(0.8, 0.75, 0.7))
        self.assertEqual(value(fg, "transmission_weight"), 1.0)

    def test_interface_is_invisible_and_unsupported_materials_are_grey(self):
        self.assertEqual(value(self.surface("boundary"), "geometry_opacity"), 0.0)
        fur = self.surface("fur")
        self.assertEqual(value(fur, "base_color"), Gf.Vec3f(0.5, 0.5, 0.5))

    def test_texture_graphs(self):
        s = self.surface("painted")
        mix = upstream(s, "base_color")
        self.assertEqual(mix.GetIdAttr().Get(), "ND_mix_color3")
        self.assertAlmostEqual(value(mix, "mix"), 0.5)
        checker = upstream(mix, "bg")
        self.assertEqual(checker.GetIdAttr().Get(), "ND_mix_color3")
        self.assertEqual(upstream(checker, "mix").GetIdAttr().Get(), "ND_modulo_float")
        scale = upstream(mix, "fg")
        self.assertEqual(scale.GetIdAttr().Get(), "ND_multiply_color3FA")
        self.assertAlmostEqual(value(scale, "in2"), 0.5)
        image = upstream(scale, "in1")
        self.assertEqual(image.GetIdAttr().Get(), "ND_image_color3")
        self.assertEqual(value(image, "uaddressmode"), "clamp")
        self.assertEqual(image.GetInput("file").GetAttr().GetColorSpace(), "srgb_texture")

    def test_the_float_map_is_read_as_linear_data(self):
        s = self.surface("frosted")
        image = None
        stack = [upstream(s, "specular_roughness")]
        while stack:
            node = stack.pop()
            if node.GetIdAttr().Get() == "ND_image_color3":
                image = node
                break
            for shader_input in node.GetInputs():
                if shader_input.HasConnectedSource():
                    stack.append(UsdShade.Shader(shader_input.GetConnectedSource()[0].GetPrim()))
        self.assertIsNotNone(image)
        self.assertEqual(image.GetInput("file").GetAttr().GetColorSpace(), "lin_rec709")

    def test_texture_files_resolve_to_existing_files(self):
        found = []
        for prim in self.stage.Traverse():
            if prim.IsA(UsdShade.Shader):
                shader_input = UsdShade.Shader(prim).GetInput("file")
                if shader_input:
                    found.append(shader_input.Get().path)
        self.assertEqual(len(found), 2)  # colors.png and mask.pfm, one image node each
        for path in found:
            self.assertTrue(os.path.isabs(path), path)
            self.assertTrue(os.path.isfile(path), path)
        self.assertEqual(sorted(set(os.path.basename(p) for p in found)),
                         ["colors.png", "mask.pfm"])

    def test_alpha_cutouts(self):
        constant = shader_of(self.material("paper_2"))
        self.assertEqual(value(constant, "geometry_opacity"), 0.5)
        self.assertEqual(self.material("paper_2").GetPath(), "/Scene/Materials/paper_Cutout")
        textured = shader_of(self.material("paper_3"))
        node = upstream(textured, "geometry_opacity")
        self.assertEqual(node.GetIdAttr().Get(), "ND_mix_float")

    def test_an_area_light_keeps_the_surface_of_its_material(self):
        s = self.surface("varnish_1")
        self.assertEqual(self.material("varnish_1").GetPath(), "/Scene/Materials/varnish_Emissive")
        self.assertEqual(value(s, "emission_color"), Gf.Vec3f(2, 2, 2))
        self.assertEqual(value(s, "coat_weight"), 1.0)
        self.assertEqual(value(s, "base_color"), value(self.surface("varnish"), "base_color"))

    def test_the_layer_note_lists_what_was_dropped_and_approximated(self):
        note = self.stage.GetRootLayer().customLayerData["pbrt"]
        dropped = " ".join(note["dropped"])
        self.assertIn("hair", dropped)
        approximated = " ".join(note["approximated"])
        self.assertIn("glass-BK7", approximated)
        self.assertIn("coateddiffuse", approximated)
        self.assertEqual(note["materials"], 18)

    def test_the_output_is_deterministic(self):
        a = t.flattened_usda(self.path)
        b = t.flattened_usda(self.path)
        self.assertEqual(a, b)

    def test_golden(self):
        # Texture files are absolute paths: assertGolden writes the data folder
        # as <DATA>.
        self.assertGolden(self.path, t.data("material_gallery.usda"))

    def test_usdchecker_passes(self):
        code, out, err = t.run_usdchecker(self.path)
        self.assertEqual(code, 0, out + err)


class NormalAndBumpMapsTest(t.StageTestCase):
    def open(self, name):
        path = t.data(name + ".pbrt")
        return path, t.open_stage(path)

    def surface(self, stage, material):
        shader = shader_of(UsdShade.Material(stage.GetPrimAtPath("/Scene/Materials/" + material)))
        self.assertEqual(shader.GetIdAttr().Get(), "ND_open_pbr_surface_surfaceshader")
        return shader

    def assertDataImage(self, image, name):
        path = image.GetInput("file").Get().path
        self.assertTrue(os.path.isabs(path), path)
        self.assertTrue(os.path.isfile(path), path)
        self.assertEqual(os.path.basename(path), name)

    def assertNoMapWarnings(self, stage):
        note = stage.GetRootLayer().customLayerData["pbrt"]
        for line in note.get("dropped", []):
            self.assertNotIn("normalmap", line)
            self.assertNotIn("displacement", line)

    def assertMatchesGolden(self, path):
        # Texture files are absolute paths: the data folder is written as <DATA>.
        folder = os.path.dirname(path).replace("\\", "/")
        text = t.flattened_usda(path).replace(folder, "<DATA>")
        golden = path[:-len(".pbrt")] + ".usda"
        if os.environ.get("USD_SCENE_IMPORT_UPDATE_GOLDEN"):
            with open(golden, "w", encoding="utf-8", newline="") as f:
                f.write(text)
        self.assertEqual(t.read_golden(golden), text)

    def test_a_normal_map_is_a_raw_image_through_normalmap(self):
        path, stage = self.open("normal_map")
        for material in ("dented", "dented_metal"):
            normal = upstream(self.surface(stage, material), "geometry_normal")
            self.assertEqual(normal.GetIdAttr().Get(), "ND_normalmap_float")
            self.assertEqual(value(normal, "scale"), 1.0)
            image = upstream(normal, "in")
            self.assertEqual(image.GetIdAttr().Get(), "ND_image_vector3")
            self.assertEqual(image.GetInput("file").GetAttr().GetColorSpace(), "raw")
            self.assertDataImage(image, "normal.png")
            # pbrt reads the map at the surface's own uv: no texture coordinate transform.
            texcoord = upstream(image, "texcoord")
            self.assertEqual(texcoord.GetIdAttr().Get(), "ND_geompropvalue_vector2")
            self.assertEqual(value(texcoord, "geomprop"), "st")
        self.assertNoMapWarnings(stage)
        self.assertMatchesGolden(path)

    def test_a_coated_material_applies_its_normal_map_to_the_coat(self):
        path, stage = self.open("coat_normal")
        for material in ("coated", "coated_metal"):
            surface = self.surface(stage, material)
            normal = upstream(surface, "geometry_normal")
            self.assertEqual(normal.GetIdAttr().Get(), "ND_normalmap_float")
            coat = upstream(surface, "geometry_coat_normal")
            self.assertIsNotNone(coat)
            self.assertEqual(coat.GetPath(), normal.GetPath())
        plain = self.surface(stage, "plain_coated")
        self.assertIsNone(upstream(plain, "geometry_normal"))
        self.assertIsNone(upstream(plain, "geometry_coat_normal"))
        self.assertMatchesGolden(path)

    def test_a_displacement_texture_is_a_bump_of_the_height_times_the_bump_scale(self):
        path, stage = self.open("bump_map")
        bump = upstream(self.surface(stage, "bumpy"), "geometry_normal")
        self.assertEqual(bump.GetIdAttr().Get(), "ND_bump_vector3")
        self.assertEqual(value(bump, "scale"), 1.0)
        height = upstream(bump, "height")
        self.assertEqual(height.GetIdAttr().Get(), "ND_multiply_float")
        stack, image, primvar = [height], None, None
        while stack:
            node = stack.pop()
            node_id = node.GetIdAttr().Get()
            if node_id.startswith("ND_image_"):
                image = node
            if node_id == "ND_geompropvalue_float":
                primvar = node
            for shader_input in node.GetInputs():
                if shader_input.HasConnectedSource():
                    stack.append(UsdShade.Shader(shader_input.GetConnectedSource()[0].GetPrim()))
        self.assertIsNotNone(primvar)
        self.assertEqual(value(primvar, "geomprop"), "pbrtBumpScale")
        self.assertIsNotNone(image)
        self.assertDataImage(image, "height.png")
        self.assertEqual(image.GetInput("file").GetAttr().GetColorSpace(), "lin_rec709")
        self.assertNoMapWarnings(stage)
        self.assertMatchesGolden(path)

    def test_bumped_meshes_carry_pbrts_slope_scale_per_face(self):
        # pbrt tilts the normal by the height's slope over |dp/du| (world units),
        # MaterialX's bump by the slope / 16: the scale is 16 / |dp/du|.
        _, stage = self.open("bump_map")
        expected = {
            "bumpy": 16 / 2.0,  # no normals: 16 / sqrt(|dp/du| |dp/dv|) = 16 / 2
            "bumpy_1": 16 / 6.0,  # normals, stretched 3x along u: |dp/du| = 6
            "half": 16 / 2.0,  # a mix that keeps a bump
        }
        for name, scale in expected.items():
            with self.subTest(mesh=name):
                prim = stage.GetPrimAtPath("/Scene/Shapes/" + name)
                self.assertTrue(prim, name)
                primvar = UsdGeom.PrimvarsAPI(prim).GetPrimvar("pbrtBumpScale")
                self.assertTrue(primvar, name)
                self.assertEqual(primvar.GetInterpolation(), UsdGeom.Tokens.uniform)
                values = list(primvar.Get())
                self.assertEqual(len(values), 2)
                for v in values:
                    self.assertAlmostEqual(v, scale, places=4)

    def test_a_mix_keeps_the_bump_of_the_material_it_mixes(self):
        _, stage = self.open("bump_map")
        prim = stage.GetPrimAtPath("/Scene/Materials/half")
        out = UsdShade.Material(prim).GetSurfaceOutput("mtlx").GetConnectedSource()[0]
        mix = UsdShade.Shader(out.GetPrim())
        self.assertEqual(mix.GetIdAttr().Get(), "ND_mix_surfaceshader")
        bumped = [upstream(upstream(mix, side), "geometry_normal") for side in ("bg", "fg")]
        self.assertEqual(bumped[0].GetIdAttr().Get(), "ND_bump_vector3")
        self.assertIsNone(bumped[1])

    def test_usdchecker_passes(self):
        for name in ("normal_map", "bump_map"):
            with self.subTest(fixture=name):
                code, out, err = t.run_usdchecker(t.data(name + ".pbrt"))
                self.assertEqual(code, 0, out + err)


class InvalidValuesTest(t.StageTestCase):
    def test_drop_keeps_going_and_refuse_refuses(self):
        path = t.data("material_gallery.pbrt")
        ok, err = t.open_in_subprocess(path + ":SDF_FORMAT_ARGS:invalidValues=drop")
        self.assertTrue(ok, err)
        ok, err = t.open_in_subprocess(path + ":SDF_FORMAT_ARGS:invalidValues=refuse")
        self.assertFalse(ok)
        self.assertIn("invalidValues=refuse", err)

    def test_a_missing_texture_file_is_dropped_or_refused(self):
        import tempfile
        with tempfile.TemporaryDirectory() as folder:
            scene = os.path.join(folder, "missing.pbrt")
            with open(scene, "w") as f:
                f.write('WorldBegin\n'
                        'Texture "t" "spectrum" "imagemap" "string filename" "gone.png"\n'
                        'Material "diffuse" "texture reflectance" "t"\n'
                        'Shape "sphere"\n')
            stage = t.open_stage(scene)
            note = stage.GetRootLayer().customLayerData["pbrt"]
            self.assertIn("not found", " ".join(note["dropped"]))
            surface = shader_of(UsdShade.MaterialBindingAPI(
                stage.GetPrimAtPath("/Scene/Shapes/sphere")).ComputeBoundMaterial()[0])
            self.assertEqual(value(surface, "base_color"), Gf.Vec3f(0.5, 0.5, 0.5))
            ok, err = t.open_in_subprocess(scene + ":SDF_FORMAT_ARGS:invalidValues=refuse")
            self.assertFalse(ok)


if __name__ == "__main__":
    t.run()
