# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""The image of an `infinite` light is a lat-long image served from memory.

The dome light names `scene.pbrt[<source>.latlong.hdr]`; the package resolver
registered for the .pbrt extension resolves that name and opens the Radiance
image made from the equal-area source, without writing a file."""

import math
import os
import shutil
import tempfile
import unittest

from pxr import Ar, Gf, Sdf, Usd, UsdGeom, UsdLux

import hdr_util
import usd_scene_import_test as t

SCENE = """LookAt 0 1 5  0 0 0  0 1 0
Camera "perspective"
WorldBegin
AttributeBegin
  Rotate -90 1 0 0
  LightSource "infinite" "string filename" "maps/sky.pfm" "float scale" 2
AttributeEnd
Shape "sphere"
"""

# The same light under a camera that already swaps handedness, so the scene is
# not mirrored.
SCENE_UNMIRRORED = SCENE.replace("LookAt", "Scale -1 1 1\nLookAt")

LOBE = (0.3, 0.4, 0.866)  # the bright direction of the map, in the light's frame


def the_files(folder):
    found = []
    for root, _dirs, files in os.walk(folder):
        for name in files:
            found.append(os.path.relpath(os.path.join(root, name), folder).replace("\\", "/"))
    return sorted(found)


class EnvironmentCase(t.StageTestCase):
    def setUp(self):
        self.folder = tempfile.mkdtemp(prefix="usd_pbrt_env_")
        self.addCleanup(shutil.rmtree, self.folder, ignore_errors=True)
        os.makedirs(os.path.join(self.folder, "maps"))
        self.pfm = os.path.join(self.folder, "maps", "sky.pfm")
        hdr_util.write_pfm(self.pfm, hdr_util.lobe_map(32, LOBE))

    def scene(self, text=SCENE, name="scene.pbrt"):
        path = os.path.join(self.folder, name)
        with open(path, "w", newline="\n") as f:
            f.write(text)
        return path

    def dome(self, stage):
        return UsdLux.DomeLight(stage.GetPrimAtPath("/Scene/Lights/Dome"))

    def scene_path(self):
        return self.folder.replace("\\", "/") + "/scene.pbrt"

    def asset_path(self, stage):
        return self.dome(stage).GetTextureFileAttr().Get()

    def open_hdr(self, stage):
        asset = Ar.GetResolver().OpenAsset(Ar.ResolvedPath(self.asset_path(stage).resolvedPath))
        self.assertTrue(asset)
        return hdr_util.Hdr(asset.GetBuffer())


class StageTest(EnvironmentCase):
    def test_the_dome_names_a_package_path_of_the_scene_file(self):
        stage = t.open_stage(self.scene())
        dome = self.dome(stage)
        self.assertEqual(self.asset_path(stage).path, self.scene_path() + "[maps/sky.pfm.zflip.latlong.hdr]")
        self.assertEqual(dome.GetTextureFormatAttr().Get(), "latlong")
        self.assertEqual(dome.GetColorAttr().Get(), Gf.Vec3f(1, 1, 1))
        self.assertAlmostEqual(dome.GetIntensityAttr().Get(), 2.0)
        self.assertFalse(dome.GetNormalizeAttr().Get())
        # The path is built with the standard helper.
        self.assertEqual(Ar.JoinPackageRelativePath([self.scene_path(), "maps/sky.pfm.zflip.latlong.hdr"]),
                         self.asset_path(stage).path)
        self.assertEqual(Ar.SplitPackageRelativePathOuter(self.asset_path(stage).path),
                         (self.scene_path(), "maps/sky.pfm.zflip.latlong.hdr"))
        note = stage.GetRootLayer().customLayerData["pbrt"]
        self.assertNotIn("dropped", note)

    def test_lights_that_differ_only_by_their_portal_are_one_dome(self):
        light = 'LightSource "infinite" "rgb L" [ 1 1 1 ] "float scale" %g%s\n'
        portals = [' "point3 portal" [ %d 0 0 %d 0 0 %d 1 0 %d 1 0 ]' % (x, x + 1, x + 1, x)
                   for x in (0, 5)]
        cases = (((light % (2, portals[0])) + (light % (2, portals[1])), 1),
                 ((light % (2, portals[0])) + (light % (3, portals[1])), 2),
                 ((light % (2, "")) * 2, 2))
        for i, (lights, domes) in enumerate(cases):
            with self.subTest(i=i):
                stage = t.open_stage(self.scene("WorldBegin\n" + lights, "portal_%d.pbrt" % i))
                lights_prim = stage.GetPrimAtPath("/Scene/Lights")
                self.assertEqual(len(lights_prim.GetChildren()), domes)

    def test_a_scene_that_is_not_mirrored_needs_no_flip(self):
        stage = t.open_stage(self.scene(SCENE_UNMIRRORED))
        self.assertEqual(self.asset_path(stage).path, self.scene_path() + "[maps/sky.pfm.latlong.hdr]")

    def test_the_dome_world_transform_is_always_a_rotation(self):
        for i, (text, args) in enumerate(((SCENE, {}), (SCENE_UNMIRRORED, {}),
                                          (SCENE, {"convertCoordinates": "0"}))):
            # (a layer is opened once per file name: each case has its own file)
            stage = t.open_stage(self.scene(text, "scene_%d.pbrt" % i), **args)
            world = UsdGeom.XformCache().GetLocalToWorldTransform(self.dome(stage).GetPrim())
            self.assertAlmostEqual(world.GetDeterminant3(), 1.0, places=9)
            for a in range(3):
                for b in range(3):
                    dot = sum(world[a][k] * world[b][k] for k in range(3))
                    self.assertAlmostEqual(dot, 1.0 if a == b else 0.0, places=9)

    def test_a_stage_exported_to_another_folder_keeps_its_dome(self):
        stage = t.open_stage(self.scene())
        with tempfile.TemporaryDirectory() as other:
            path = os.path.join(other, "moved.usda")
            self.assertTrue(stage.GetRootLayer().Export(path))
            moved = Usd.Stage.Open(path)
            hdr = self.open_hdr(moved)
            self.assertEqual((hdr.width, hdr.height), (hdr.height * 2, hdr.height))
            del moved

    def test_usdcat_flatten_keeps_the_path(self):
        code, out, err = t.run_tool("usdcat", "--flatten", self.scene())
        self.assertEqual(code, 0, err)
        # The package form stays.
        folder = self.folder.replace("\\", "/")
        self.assertIn("@%s/scene.pbrt[maps/sky.pfm.zflip.latlong.hdr]@" % folder, out)
        self.assertIn('token inputs:texture:format = "latlong"', out)

    def test_usdchecker_is_clean(self):
        code, out, err = t.run_usdchecker(self.scene())
        self.assertEqual(code, 0, out + err)

    def test_the_golden_file_matches(self):
        # The flattened path is absolute: assertGolden writes the data folder as
        # <DATA>.
        self.assertGolden(t.data("environment.pbrt"), t.data("environment.usda"))


class AssetTest(EnvironmentCase):
    def test_the_path_resolves_and_opens_as_a_radiance_image(self):
        stage = t.open_stage(self.scene())
        resolved = self.asset_path(stage).resolvedPath
        self.assertTrue(resolved.endswith("scene.pbrt[maps/sky.pfm.zflip.latlong.hdr]"), resolved)
        self.assertEqual(Ar.GetResolver().Resolve(resolved), resolved)
        self.assertEqual(Ar.GetResolver().GetExtension(resolved), "hdr")
        hdr = self.open_hdr(stage)
        # 32 x 32 map: 1024 x 512, the smallest size.
        self.assertEqual((hdr.width, hdr.height), (1024, 512))

    def test_nothing_is_written_next_to_the_scene(self):
        path = self.scene()
        before = the_files(self.folder)
        stage = t.open_stage(path)
        self.open_hdr(stage)
        self.assertEqual(the_files(self.folder), before)
        self.assertEqual(before, ["maps/sky.pfm", "scene.pbrt"])

    def test_the_lobe_is_where_pbrt_shows_it(self):
        # pbrt looks the map up at the light's frame direction; the light turns
        # the map by Rotate -90 about x, and the scene (when it is left-handed)
        # is mirrored in z. A renderer reads the image at the dome's frame, so
        # the lobe seen in the world must be at (mirror) * rotation * lobe.
        rotated = (LOBE[0], LOBE[2], -LOBE[1])  # Rotate -90 1 0 0 applied to the lobe
        cases = (
            (SCENE, {}, (rotated[0], rotated[1], -rotated[2])),
            (SCENE_UNMIRRORED, {}, rotated),
            (SCENE, {"convertCoordinates": "0"}, rotated),
        )
        for i, (text, args, want) in enumerate(cases):
            with self.subTest(args=args, unmirrored=text is SCENE_UNMIRRORED):
                stage = t.open_stage(self.scene(text, "scene_%d.pbrt" % i), **args)
                hdr = self.open_hdr(stage)
                x, y = hdr.argmax()
                local = hdr_util.latlong_direction(x, y, hdr.width, hdr.height)
                world = UsdGeom.XformCache().GetLocalToWorldTransform(self.dome(stage).GetPrim())
                got = world.TransformDir(Gf.Vec3d(*local))
                want = hdr_util.normalize(want)
                self.assertLess(math.acos(min(1.0, sum(g * w for g, w in zip(got, want)))), 0.05,
                                "%s vs %s" % (got, want))

    def test_the_mean_matches_the_source(self):
        stage = t.open_stage(self.scene())
        mean = self.open_hdr(stage).sphere_mean()
        source = hdr_util.read_pfm_mean(self.pfm)
        for c in range(3):
            self.assertAlmostEqual(mean[c] / source[c], 1.0, delta=0.01)

    def test_a_flip_gives_the_mirrored_image(self):
        a = self.open_hdr(t.open_stage(self.scene(SCENE, "a.pbrt")))
        b = self.open_hdr(t.open_stage(self.scene(SCENE_UNMIRRORED, "b.pbrt")))
        x, y = b.argmax()
        # The unflipped lobe is at the direction with z of the flipped one negated.
        da = hdr_util.latlong_direction(*a.argmax(), a.width, a.height)
        db = hdr_util.latlong_direction(x, y, b.width, b.height)
        self.assertLess(math.dist((da[0], da[1], -da[2]), db), 0.05)

    def test_a_changed_source_gives_a_new_image(self):
        stage = t.open_stage(self.scene())
        first = self.open_hdr(stage).pixel(10, 10)
        hdr_util.write_pfm(self.pfm, hdr_util.lobe_map(40, LOBE, floor=0.5))
        second = self.open_hdr(stage).pixel(10, 10)
        self.assertGreater(second[0], first[0] * 3)

    def test_a_source_with_a_scale_in_its_header_is_multiplied(self):
        hdr_util.write_pfm(self.pfm, hdr_util.lobe_map(32, LOBE), scale=-2.0)
        mean = self.open_hdr(t.open_stage(self.scene())).sphere_mean()
        source = hdr_util.read_pfm_mean(self.pfm)
        self.assertAlmostEqual(mean[0] / source[0], 1.0, delta=0.01)


class RefusalTest(EnvironmentCase):
    def test_paths_outside_the_form_do_not_resolve_or_open(self):
        scene = self.scene()
        shutil.copy(self.pfm, os.path.join(self.folder, "maps", "sky.png"))
        outside = os.path.join(os.path.dirname(self.folder), "outside_%s.pfm" % os.path.basename(self.folder))
        shutil.copy(self.pfm, outside)
        self.addCleanup(os.remove, outside)
        good = scene + "[maps/sky.pfm.latlong.hdr]"
        self.assertEqual(Ar.GetResolver().Resolve(good), good)
        # A relative name may climb out of the folder, as pbrt's can.
        climbing = scene + "[../%s.latlong.hdr]" % os.path.basename(outside)
        self.assertEqual(Ar.GetResolver().Resolve(climbing), climbing)
        self.assertTrue(Ar.GetResolver().OpenAsset(Ar.ResolvedPath(climbing)))
        bad = [
            "[../maps/../%s.latlong.hdr]" % os.path.basename(outside),
            "[maps/../maps/sky.pfm.latlong.hdr]",
            "[%s.latlong.hdr]" % outside.replace("\\", "/"),
            "[/maps/sky.pfm.latlong.hdr]",
            "[maps\\sky.pfm.latlong.hdr]",
            "[maps/sky.pfm.hdr]",
            "[maps/sky.pfm.latlong.png]",
            "[maps/sky.png.latlong.hdr]",
            "[maps/sky.pfm.LATLONG.HDR]",
            "[maps/missing.pfm.latlong.hdr]",
            "[maps.latlong.hdr]",
            "[maps/sky.pfm.zflip.zflip.latlong.hdr]",
        ]
        for suffix in bad:
            with self.subTest(path=suffix):
                path = scene + suffix
                self.assertEqual(Ar.GetResolver().Resolve(path), "")
                self.assertFalse(Ar.GetResolver().OpenAsset(Ar.ResolvedPath(path)))

    def test_the_resolver_never_reads_a_png_even_when_asked_directly(self):
        scene = self.scene()
        shutil.copy(self.pfm, os.path.join(self.folder, "maps", "sky.png"))
        self.assertFalse(Ar.GetResolver().OpenAsset(
            Ar.ResolvedPath(scene + "[maps/sky.png.latlong.hdr]")))


class ArgumentTest(EnvironmentCase):
    def test_uniform_gives_the_mean_colour_dome(self):
        stage = t.open_stage(self.scene(), environmentMap="uniform")
        dome = self.dome(stage)
        self.assertFalse(dome.GetTextureFileAttr().HasAuthoredValue())
        mean = hdr_util.read_pfm_mean(self.pfm)
        for c in range(3):
            self.assertAlmostEqual(dome.GetColorAttr().Get()[c], mean[c], delta=mean[c] * 1e-4)
        self.assertAlmostEqual(dome.GetIntensityAttr().Get(), 2.0)
        self.assertFalse(UsdGeom.Xformable(dome.GetPrim()).GetOrderedXformOps())
        note = stage.GetRootLayer().customLayerData["pbrt"]
        self.assertTrue(any("mean radiance" in line for line in note["dropped"]))

    def test_image_is_the_default_and_can_be_named(self):
        stage = t.open_stage(self.scene(), environmentMap="image")
        self.assertTrue(self.dome(stage).GetTextureFileAttr().HasAuthoredValue())
        stage = t.open_stage(self.scene(), environmentMap="IMAGE")
        self.assertTrue(self.dome(stage).GetTextureFileAttr().HasAuthoredValue())

    def test_an_unknown_value_is_an_error(self):
        path = self.scene()
        ok, err = t.open_in_subprocess(path + ":SDF_FORMAT_ARGS:environmentMap=bogus")
        self.assertFalse(ok)
        # The plugin's own message names the argument and does not echo the value.
        self.assertIn("the file format argument environmentMap must be image or uniform", err)

    def test_a_missing_image_gives_a_white_uniform_dome_and_a_warning(self):
        os.remove(self.pfm)
        stage = t.open_stage(self.scene())
        dome = self.dome(stage)
        self.assertFalse(dome.GetTextureFileAttr().HasAuthoredValue())
        self.assertEqual(dome.GetColorAttr().Get(), Gf.Vec3f(1, 1, 1))
        note = stage.GetRootLayer().customLayerData["pbrt"]
        self.assertTrue(any("not read" in line for line in note["dropped"]))

    def test_a_map_that_is_not_square_gives_the_mean_and_a_warning(self):
        hdr_util.write_pfm(self.pfm, [[(1.0, 2.0, 3.0)] * 8] * 4)
        stage = t.open_stage(self.scene())
        dome = self.dome(stage)
        self.assertFalse(dome.GetTextureFileAttr().HasAuthoredValue())
        self.assertAlmostEqual(dome.GetColorAttr().Get()[1], 2.0, places=5)
        note = stage.GetRootLayer().customLayerData["pbrt"]
        self.assertTrue(any("not square" in line for line in note["dropped"]))

    def test_refuse_refuses_a_map_that_cannot_be_used(self):
        hdr_util.write_pfm(self.pfm, [[(1.0, 2.0, 3.0)] * 8] * 4)
        path = self.scene()
        ok, _ = t.open_in_subprocess(path + ":SDF_FORMAT_ARGS:invalidValues=refuse")
        self.assertFalse(ok)
        # A usable map is accepted under refuse.
        hdr_util.write_pfm(self.pfm, hdr_util.lobe_map(16, LOBE))
        ok, err = t.open_in_subprocess(path + ":SDF_FORMAT_ARGS:invalidValues=refuse")
        self.assertTrue(ok, err)

    def test_a_map_outside_the_scene_folder_is_used_as_an_image(self):
        sub = os.path.join(self.folder, "scenes")
        os.makedirs(sub)
        text = SCENE.replace("maps/sky.pfm", "../maps/sky.pfm")
        stage = t.open_stage(self.scene(text, "scenes/scene.pbrt"))
        dome = self.dome(stage)
        texture = dome.GetTextureFileAttr().Get()
        self.assertTrue(texture.path.endswith("scenes/scene.pbrt[../maps/sky.pfm.zflip.latlong.hdr]"))
        self.assertTrue(texture.resolvedPath)
        self.assertEqual(dome.GetColorAttr().Get(), (1, 1, 1))
        note = stage.GetRootLayer().customLayerData.get("pbrt", {})
        self.assertFalse(any("mean" in line for line in note.get("dropped", [])))

    def test_a_missing_map_outside_the_scene_folder_gives_a_warning_and_no_mean(self):
        os.makedirs(os.path.join(self.folder, "scenes"))
        text = SCENE.replace("maps/sky.pfm", "../maps/nope.pfm")
        stage = t.open_stage(self.scene(text, "scenes/scene.pbrt"))
        dome = self.dome(stage)
        self.assertFalse(dome.GetTextureFileAttr().HasAuthoredValue())
        self.assertEqual(dome.GetColorAttr().Get(), (1, 1, 1))
        note = stage.GetRootLayer().customLayerData["pbrt"]
        self.assertTrue(any("not read" in line for line in note["dropped"]))
        self.assertFalse(any("mean" in line for line in note["dropped"]))

    def test_an_illuminance_scales_the_intensity_by_pbrts_sum(self):
        text = SCENE.replace('"float scale" 2', '"float illuminance" 5')
        stage = t.open_stage(self.scene(text))
        # pbrt: scale = E / sum, the sum over the upper hemisphere of the map.
        n = 32
        total = 0.0
        for y in range(n):
            for x in range(n):
                d = hdr_util.square_to_sphere((x + 0.5) / n, (y + 0.5) / n)
                if d[2] > 0:
                    v = 0.05 + max(0.0, sum(a * b for a, b in zip(d, hdr_util.normalize(LOBE)))) ** 30
                    total += (0.2126 + 0.7152 * 0.5 + 0.0722 * 0.25) * v * d[2]
        total *= 2 * math.pi / (n * n)
        self.assertAlmostEqual(self.dome(stage).GetIntensityAttr().Get(), 5 / total, delta=5 / total * 1e-4)


if __name__ == "__main__":
    t.run()
