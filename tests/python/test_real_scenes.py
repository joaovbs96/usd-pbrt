# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""The plugin opens real pbrt-v4 scenes (downloaded separately, see the README;
skipped when they are not there): shapes, camera, bounding box, usdchecker and
the framing against the reference render each archive ships.

The framing landmarks are pixel positions read from the archive's reference
render (TungstenRender.png) of the same scene; materials and lighting differ
between that render and a grey-material stage, but the geometry does not, so
landmarks such as the back wall corners of the Cornell box or the centres of
the Veach spheres must project to the same pixels. A mirrored or mis-framed
camera moves them far outside the tolerance."""

import math
import os
import unittest

from pxr import Ar, Gf, Usd, UsdGeom, UsdLux, UsdRender, UsdShade

import hdr_util
import scene_sources
import usd_scene_import_test as t

SCENES = scene_sources.resource_scenes()


def world_point(stage, path, local=(0, 0, 0)):
    prim = stage.GetPrimAtPath(path)
    return UsdGeom.XformCache().GetLocalToWorldTransform(prim).Transform(Gf.Vec3d(*local))


def project(stage, point, size):
    camera = UsdGeom.Camera(stage.GetPrimAtPath("/Scene/Cameras/Camera")).GetCamera(
        Usd.TimeCode.Default())
    frustum = camera.frustum
    clip = Gf.Vec4d(point[0], point[1], point[2], 1) * frustum.ComputeViewMatrix() * \
        frustum.ComputeProjectionMatrix()
    return ((clip[0] / clip[3] * 0.5 + 0.5) * size[0], (1 - (clip[1] / clip[3] * 0.5 + 0.5)) * size[1])


def counts(stage):
    result = {}
    for prim in stage.GetPrimAtPath("/Scene/Shapes").GetChildren():
        result[prim.GetTypeName()] = result.get(prim.GetTypeName(), 0) + 1
    return result


def world_box(stage, path="/Scene"):
    cache = UsdGeom.BBoxCache(Usd.TimeCode.Default(), [UsdGeom.Tokens.default_], True)
    return cache.ComputeWorldBound(stage.GetPrimAtPath(path)).ComputeAlignedRange()


@unittest.skipUnless(SCENES, "no downloaded pbrt-v4 scenes (set USD_SCENE_IMPORT_TEST_SCENES or PRISM_TEST_DATA_CACHE)")
class RealScenesTest(t.StageTestCase):
    # name: (meshes, spheres, image size, fov in degrees on the shorter axis)
    EXPECTED = {
        "cornell-box": (8, 0, (1024, 1024), 19.5),
        "veach-mis": (6, 3, (1280, 720), 20.114292),
        "material-testball": (4, 0, (1280, 720), 20.114292),
    }

    def stage(self, name):
        if name not in SCENES:
            self.skipTest("scene %s is not downloaded" % name)
        return t.open_stage(SCENES[name])

    def test_every_scene_opens_with_its_shapes_and_a_camera(self):
        for name, (meshes, spheres, size, fov) in self.EXPECTED.items():
            if name not in SCENES:
                continue
            with self.subTest(scene=name):
                stage = self.stage(name)
                self.assertEqual(stage.GetDefaultPrim().GetPath(), "/Scene")
                self.assertEqual(stage.GetRootLayer().customLayerData["pbrt"]["version"], "v4")
                got = counts(stage)
                self.assertEqual(got.get("Mesh", 0), meshes)
                self.assertEqual(got.get("Sphere", 0), spheres)
                self.assertEqual(sum(got.values()), meshes + spheres)
                camera = UsdGeom.Camera(stage.GetPrimAtPath("/Scene/Cameras/Camera"))
                self.assertTrue(camera)
                focal = camera.GetFocalLengthAttr().Get()
                vertical = 2 * math.atan(camera.GetVerticalApertureAttr().Get() / 2 / focal)
                horizontal = 2 * math.atan(camera.GetHorizontalApertureAttr().Get() / 2 / focal)
                self.assertAlmostEqual(math.degrees(min(vertical, horizontal)), fov, places=3)
                settings = UsdRender.Settings(stage.GetPrimAtPath("/Scene/Render/Settings"))
                self.assertEqual(settings.GetResolutionAttr().Get(), Gf.Vec2i(*size))

    def test_the_bounding_boxes_are_sane(self):
        expected = {  # (min, max) of the whole scene, with a tolerance
            "cornell-box": ((-1, 0, -1), (1, 2, 1), 1e-3),
            "material-testball": ((-4.56, 0, -4.58), (3.14, 1.34, 3.12), 1e-2),
        }
        for name, (low, high, tolerance) in expected.items():
            if name not in SCENES:
                continue
            with self.subTest(scene=name):
                box = world_box(self.stage(name))
                for axis in range(3):
                    self.assertAlmostEqual(box.GetMin()[axis], low[axis], delta=tolerance + 1e-5)
                    self.assertAlmostEqual(box.GetMax()[axis], high[axis], delta=tolerance + 1e-5)
        if "veach-mis" in SCENES:
            box = world_box(self.stage("veach-mis"))
            self.assertFalse(box.IsEmpty())
            for axis in range(3):
                size = box.GetMax()[axis] - box.GetMin()[axis]
                self.assertTrue(math.isfinite(size))
                self.assertTrue(1 < size < 100, size)

    def test_usdchecker_passes(self):
        for name, path in SCENES.items():
            with self.subTest(scene=name):
                code, out, err = t.run_usdchecker(path)
                self.assertEqual(code, 0, out + err)

    def test_the_scenes_need_no_handedness_mirror(self):
        # All three archives were written with a camera transform that flips
        # handedness (the exporter's convention), so no mirror goes on the root.
        for name in self.EXPECTED:
            if name in SCENES:
                with self.subTest(scene=name):
                    stage = self.stage(name)
                    ops = UsdGeom.Xformable(stage.GetDefaultPrim()).GetOrderedXformOps()
                    self.assertEqual(ops, [])

    def test_every_shape_is_bound_to_a_material_of_the_scene(self):
        for name in self.EXPECTED:
            if name in SCENES:
                with self.subTest(scene=name):
                    stage = self.stage(name)
                    for prim in stage.GetPrimAtPath("/Scene/Shapes").GetChildren():
                        bound = UsdShade.MaterialBindingAPI(prim).ComputeBoundMaterial()[0]
                        self.assertTrue(bound, prim.GetPath())
                        self.assertTrue(str(bound.GetPath()).startswith("/Scene/Materials/"))
                        surface = bound.GetSurfaceOutput("mtlx")
                        self.assertTrue(surface.HasConnectedSource(), bound.GetPath())

    # --- framing: landmarks read from each archive's reference render ----------

    def test_cornell_box_framing(self):
        stage = self.stage("cornell-box")
        # Back wall corners; the reference shows them at x = 130 and 893, y = 128
        # and 893 of 1024.
        corners = {(-1, 0, -1): (130, 893), (-1, 2, -1): (130, 128),
                   (1, 2, -1): (893, 128), (1, 0, -1): (893, 893)}
        for point, pixel in corners.items():
            x, y = project(stage, point, (1024, 1024))
            self.assertAlmostEqual(x, pixel[0], delta=3, msg=str(point))
            self.assertAlmostEqual(y, pixel[1], delta=3, msg=str(point))
        # The camera sits in front of the open side (+z) looking at the back wall.
        self.assertTrue(Gf.IsClose(world_point(stage, "/Scene/Cameras/Camera"), Gf.Vec3d(0, 1, 6.8), 1e-6))
        # The tall box stands on the left of the image, the short one on the right.
        tall = project(stage, world_box(stage, "/Scene/Shapes/TallBox").GetMidpoint(), (1024, 1024))
        short = project(stage, world_box(stage, "/Scene/Shapes/ShortBox").GetMidpoint(), (1024, 1024))
        self.assertLess(tall[0], 512)
        self.assertGreater(short[0], 512)

    def test_veach_spheres_framing(self):
        stage = self.stage("veach-mis")
        # The three light spheres (radius 1, 0.5, 0.05) at z = -2.8, 0, 2.7: in the
        # reference render at x = 841, 640 and 446 (of 1280), y = 144 (of 720).
        spheres = {"Null": 841, "Null_1": 640, "Null_2": 446}
        for name, x_ref in spheres.items():
            x, y = project(stage, world_point(stage, "/Scene/Shapes/" + name), (1280, 720))
            self.assertAlmostEqual(x, x_ref, delta=3, msg=name)
            self.assertAlmostEqual(y, 144, delta=3, msg=name)

    def test_material_testball_framing(self):
        stage = self.stage("material-testball")
        # Mesh002 is the ball; its centre is at about (650, 255) of 1280 x 720 in
        # the reference render.
        x, y = project(stage, world_box(stage, "/Scene/Shapes/Mesh002").GetMidpoint(), (1280, 720))
        self.assertAlmostEqual(x, 650, delta=6)
        self.assertAlmostEqual(y, 255, delta=6)
        # The stand's mesh centre is lower in the image than the ball's.
        _, y_stand = project(stage, world_box(stage, "/Scene/Shapes/Mesh001").GetMidpoint(), (1280, 720))
        self.assertGreater(y_stand, y)

    def test_what_each_scene_drops(self):
        # Materials, textures and the ball scene's image infinite light (a lat-long
        # image served from memory) are all carried over: nothing is dropped.
        for name in self.EXPECTED:
            if name not in SCENES:
                continue
            with self.subTest(scene=name):
                stage = self.stage(name)
                note = stage.GetRootLayer().customLayerData["pbrt"]
                self.assertNotIn("dropped", note)

    def emission(self, stage, path):
        shader = UsdShade.Shader(stage.GetPrimAtPath(path + "/Surface"))
        return (shader.GetInput("emission_color").Get(), shader.GetInput("emission_luminance").Get())

    def test_the_lights_of_each_scene(self):
        if "cornell-box" in SCENES:
            stage = self.stage("cornell-box")
            self.assertFalse(stage.GetPrimAtPath("/Scene/Lights"))
            note = stage.GetRootLayer().customLayerData["pbrt"]
            self.assertEqual(note["areaLightShapes"], 1)
            # The panel's own material has reflectance 0: only the emission shows.
            self.assertEqual(self.emission(stage, "/Scene/Materials/Light_Emissive"),
                             (Gf.Vec3f(17, 12, 4), 1.0))
        if "veach-mis" in SCENES:
            stage = self.stage("veach-mis")
            self.assertFalse(stage.GetPrimAtPath("/Scene/Lights"))
            self.assertEqual(stage.GetRootLayer().customLayerData["pbrt"]["areaLightShapes"], 3)
            values = [self.emission(stage, "/Scene/Materials/" + n)[0][0]
                      for n in ("Null_Emissive", "Null_Emissive_1", "Null_Emissive_2")]
            for got, want in zip(values, (7.599088, 30.396353, 3039.6353)):
                self.assertAlmostEqual(got, want, delta=want * 1e-6)
            spheres = [p for p in stage.GetPrimAtPath("/Scene/Shapes").GetChildren()
                       if p.GetTypeName() == "Sphere"]
            self.assertEqual(len(spheres), 3)
            for prim in spheres:
                bound = UsdShade.MaterialBindingAPI(prim).ComputeBoundMaterial()[0].GetPath()
                self.assertTrue(str(bound).startswith("/Scene/Materials/Null_Emissive"), bound)
        if "material-testball" in SCENES:
            stage = self.stage("material-testball")
            names = [c.GetName() for c in stage.GetPrimAtPath("/Scene/Lights").GetChildren()]
            self.assertEqual(names, ["Dome"])
            dome = UsdLux.DomeLight(stage.GetPrimAtPath("/Scene/Lights/Dome"))
            self.assertEqual(dome.GetIntensityAttr().Get(), 1.0)
            self.assertFalse(dome.GetNormalizeAttr().Get())
            # The dome has the equal-area map as a lat-long image, served from memory.
            texture = dome.GetTextureFileAttr().Get()
            self.assertTrue(texture.path.endswith("/scene-v4.pbrt[textures/envmap.pfm.zflip.latlong.hdr]"))
            self.assertEqual(dome.GetTextureFormatAttr().Get(), "latlong")
            asset = Ar.GetResolver().OpenAsset(Ar.ResolvedPath(texture.resolvedPath))
            self.assertTrue(asset)
            hdr = hdr_util.Hdr(asset.GetBuffer())
            self.assertEqual((hdr.width, hdr.height), (2048, 1024))
            # Its mean over the sphere is the mean of the map, within 1 %
            # (resampling and the 8-bit mantissas of the format).
            pfm = os.path.join(os.path.dirname(SCENES["material-testball"]), "textures", "envmap.pfm")
            mean = hdr_util.read_pfm_mean(pfm)
            got = hdr.sphere_mean(step=4)
            for c in range(3):
                self.assertAlmostEqual(got[c] / mean[c], 1.0, delta=0.01)
            # The light's transform turns the map's +z (its zenith) to the world's
            # +y. The map's +z is the image's -z when the image is read mirrored.
            world = UsdGeom.XformCache().GetLocalToWorldTransform(dome.GetPrim())
            zenith = Gf.Vec3d(0, 0, -1 if ".zflip." in texture.path else 1)
            self.assertGreater(world.TransformDir(zenith)[1], 0.999)


if __name__ == "__main__":
    t.run()
