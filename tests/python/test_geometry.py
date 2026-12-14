# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""Geometry, instancing, cameras and the stage structure the plugin authors for
small pbrt-v4 fixtures (tests/data)."""

import math
import os
import unittest

from pxr import Gf, Sdf, Usd, UsdGeom, UsdLux, UsdRender, UsdShade

import usd_scene_import_test as t

HAVE_ZLIB = os.environ.get("USD_SCENE_IMPORT_HAVE_ZLIB") == "1"


def world_matrix(prim):
    return UsdGeom.XformCache().GetLocalToWorldTransform(prim)


def world_point(stage, path, local=(0, 0, 0)):
    return world_matrix(stage.GetPrimAtPath(path)).Transform(Gf.Vec3d(*local))


def project(stage, camera_path, point, size):
    """Pixel position (x right, y down) of a world point seen by a USD camera."""
    camera = UsdGeom.Camera(stage.GetPrimAtPath(camera_path)).GetCamera(Usd.TimeCode.Default())
    frustum = camera.frustum
    clip = Gf.Vec4d(point[0], point[1], point[2], 1) * frustum.ComputeViewMatrix() * \
        frustum.ComputeProjectionMatrix()
    ndc_x, ndc_y = clip[0] / clip[3], clip[1] / clip[3]
    return ((ndc_x * 0.5 + 0.5) * size[0], (1 - (ndc_y * 0.5 + 0.5)) * size[1])


def dropped(stage):
    note = stage.GetRootLayer().customLayerData["pbrt"]
    return list(note["dropped"]) if "dropped" in note else []


class ShapesTest(t.StageTestCase):
    @classmethod
    def setUpClass(cls):
        cls.stage = t.open_stage(t.data("shapes.pbrt"))

    def prim(self, name):
        prim = self.stage.GetPrimAtPath("/Scene/Shapes/" + name)
        self.assertTrue(prim, name)
        return prim

    def test_structure_and_types(self):
        names = [(p.GetName(), p.GetTypeName()) for p in self.stage.GetPrimAtPath("/Scene/Shapes").GetChildren()]
        self.assertEqual(names, [
            ("trianglemesh", "Mesh"), ("trianglemesh_1", "Mesh"), ("bilinearmesh", "Mesh"),
            ("loopsubdiv", "Mesh"), ("sphere", "Sphere"), ("sphere_1", "Mesh"),
            ("cylinder", "Mesh"), ("disk", "Mesh"), ("curve", "BasisCurves")])
        for name in ("Cameras", "Materials", "Render"):
            self.assertTrue(self.stage.GetPrimAtPath("/Scene/" + name), name)
        self.assertEqual(self.stage.GetDefaultPrim().GetPath(), "/Scene")

    def test_shapes_without_a_material_use_pbrts_default(self):
        # pbrt's default is a diffuse material of reflectance 0.5: no specular layer.
        material = UsdShade.Material(self.stage.GetPrimAtPath("/Scene/Materials/Default"))
        self.assertTrue(material)
        shader = UsdShade.Shader(self.stage.GetPrimAtPath("/Scene/Materials/Default/Surface"))
        self.assertEqual(shader.GetIdAttr().Get(), "ND_open_pbr_surface_surfaceshader")
        self.assertEqual(shader.GetInput("base_color").Get(), Gf.Vec3f(0.5, 0.5, 0.5))
        self.assertEqual(shader.GetInput("specular_weight").Get(), 0.0)
        for child in self.stage.GetPrimAtPath("/Scene/Shapes").GetChildren():
            bound = UsdShade.MaterialBindingAPI(child).ComputeBoundMaterial()[0]
            self.assertEqual(bound.GetPath(), "/Scene/Materials/Default", child.GetName())

    def test_triangle_mesh_data(self):
        mesh = UsdGeom.Mesh(self.prim("trianglemesh"))
        self.assertEqual(list(mesh.GetFaceVertexCountsAttr().Get()), [3, 3])
        self.assertEqual(list(mesh.GetFaceVertexIndicesAttr().Get()), [0, 1, 2, 0, 2, 3])
        self.assertEqual(len(mesh.GetPointsAttr().Get()), 4)
        self.assertEqual(mesh.GetNormalsInterpolation(), "vertex")
        self.assertEqual(len(mesh.GetNormalsAttr().Get()), 4)
        st = UsdGeom.PrimvarsAPI(mesh).GetPrimvar("st")
        self.assertEqual(st.GetInterpolation(), "vertex")
        self.assertEqual(list(st.Get())[2], Gf.Vec2f(1, 1))
        self.assertTrue(mesh.GetDoubleSidedAttr().Get())
        self.assertEqual(mesh.GetOrientationAttr().Get(), "rightHanded")
        self.assertEqual(mesh.GetSubdivisionSchemeAttr().Get(), "none")
        self.assertEqual(list(mesh.GetExtentAttr().Get()), [Gf.Vec3f(0, 0, 0), Gf.Vec3f(2, 2, 0)])

    def test_reverse_orientation_makes_the_mesh_left_handed(self):
        self.assertEqual(UsdGeom.Mesh(self.prim("trianglemesh_1")).GetOrientationAttr().Get(),
                         "leftHanded")
        # The ReverseOrientation did not leak out of its AttributeBegin.
        self.assertEqual(UsdGeom.Mesh(self.prim("bilinearmesh")).GetOrientationAttr().Get(),
                         "rightHanded")

    def test_transforms_stay_local_on_the_shape(self):
        shape = self.prim("trianglemesh_1")
        matrix = UsdGeom.Xformable(shape).GetLocalTransformation()
        self.assertEqual(matrix, Gf.Matrix4d(1).SetTranslate(Gf.Vec3d(3, 0, 0)))
        self.assertEqual(list(UsdGeom.Mesh(shape).GetPointsAttr().Get())[1], Gf.Vec3f(1, 0, 0))
        sphere = self.prim("sphere")
        expected = Gf.Matrix4d(1).SetScale(Gf.Vec3d(1, 2, 1)) * Gf.Matrix4d(1).SetTranslate(Gf.Vec3d(-3, 1, 0))
        self.assertEqual(UsdGeom.Xformable(sphere).GetLocalTransformation(), expected)
        # No axis conversion is needed for this scene (its camera flips handedness).
        self.assertEqual(UsdGeom.Xformable(self.stage.GetDefaultPrim()).GetOrderedXformOps(), [])

    def test_bilinear_patch_is_one_quad_in_perimeter_order(self):
        mesh = UsdGeom.Mesh(self.prim("bilinearmesh"))
        self.assertEqual(list(mesh.GetFaceVertexCountsAttr().Get()), [4])
        self.assertEqual(list(mesh.GetFaceVertexIndicesAttr().Get()), [0, 1, 3, 2])

    def test_loop_subdivision_scheme(self):
        mesh = UsdGeom.Mesh(self.prim("loopsubdiv"))
        self.assertEqual(mesh.GetSubdivisionSchemeAttr().Get(), "loop")
        self.assertEqual(mesh.GetInterpolateBoundaryAttr().Get(), "edgeOnly")

    def test_a_full_sphere_is_a_gprim_and_a_partial_one_a_mesh(self):
        sphere = UsdGeom.Sphere(self.prim("sphere"))
        self.assertEqual(sphere.GetRadiusAttr().Get(), 1.5)
        partial = UsdGeom.Mesh(self.prim("sphere_1"))
        points = partial.GetPointsAttr().Get()
        self.assertTrue(all(p[2] <= 1e-6 for p in points))
        self.assertTrue(all(p[0] >= -1e-6 and p[1] >= -1e-6 for p in points))
        self.assertEqual(len(partial.GetNormalsAttr().Get()), len(points))

    def test_cylinder_and_disk_are_tessellated(self):
        cylinder = UsdGeom.Mesh(self.prim("cylinder"))
        self.assertEqual(len(cylinder.GetFaceVertexCountsAttr().Get()), 16)
        disk = UsdGeom.Mesh(self.prim("disk"))
        self.assertEqual(len(disk.GetFaceVertexCountsAttr().Get()), 16)
        self.assertTrue(all(abs(p[2] - 1) < 1e-6 for p in disk.GetPointsAttr().Get()))

    def test_curve(self):
        curve = UsdGeom.BasisCurves(self.prim("curve"))
        self.assertEqual(curve.GetTypeAttr().Get(), "cubic")
        self.assertEqual(curve.GetBasisAttr().Get(), "bezier")
        self.assertEqual(curve.GetWrapAttr().Get(), "nonperiodic")
        self.assertEqual(list(curve.GetCurveVertexCountsAttr().Get()), [4])
        self.assertEqual(curve.GetWidthsInterpolation(), "varying")
        widths = list(curve.GetWidthsAttr().Get())
        self.assertAlmostEqual(widths[0], 0.2, places=6)
        self.assertAlmostEqual(widths[1], 0.1, places=6)

    def test_render_settings_hold_the_film_resolution(self):
        settings = UsdRender.Settings(self.stage.GetPrimAtPath("/Scene/Render/Settings"))
        self.assertEqual(settings.GetResolutionAttr().Get(), Gf.Vec2i(400, 300))
        self.assertEqual([str(p) for p in settings.GetCameraRel().GetTargets()],
                         ["/Scene/Cameras/Camera"])
        product = UsdRender.Product(self.stage.GetPrimAtPath("/Scene/Render/Products/Main"))
        self.assertEqual(product.GetResolutionAttr().Get(), Gf.Vec2i(400, 300))
        self.assertEqual(self.stage.GetMetadata("renderSettingsPrimPath"), "/Scene/Render/Settings")
        self.assertEqual(UsdRender.Settings.GetStageRenderSettings(self.stage).GetPath(),
                         "/Scene/Render/Settings")

    def test_nothing_is_dropped_in_this_fixture(self):
        self.assertEqual(len(dropped(self.stage)), 0)


class InstancingTest(t.StageTestCase):
    @classmethod
    def setUpClass(cls):
        cls.stage = t.open_stage(t.data("instances.pbrt"))

    def test_instances_share_one_prototype(self):
        posts = [self.stage.GetPrimAtPath("/Scene/Shapes/" + n) for n in ("post", "post_1", "post_2")]
        for prim in posts:
            self.assertTrue(prim.IsInstance(), prim.GetPath())
            self.assertTrue(prim.IsInstanceable())
        protos = {p.GetPrototype().GetPath() for p in posts}
        self.assertEqual(len(protos), 1)
        self.assertEqual(len(self.stage.GetPrototypes()), 1)
        proxies = posts[0].GetFilteredChildren(Usd.TraverseInstanceProxies())
        self.assertEqual([c.GetName() for c in proxies], ["trianglemesh", "sphere"])

    def test_instance_transforms_compose_with_the_shape_transforms(self):
        # post_1: Translate 8, Rotate 90 about y, Scale 2; the sphere inside the
        # object sits at z = 2 in the object. pbrt world = T * R * S * (0, 0, 2).
        proxies = self.stage.GetPrimAtPath("/Scene/Shapes/post_1").GetFilteredChildren(
            Usd.TraverseInstanceProxies())
        child = [c for c in proxies if c.GetName() == "sphere"][0]
        got = world_matrix(child).Transform(Gf.Vec3d(0, 0, 0))
        # After R(90, y): (0, 0, 4) -> (4, 0, 0); plus the translation of 8.
        # The root mirrors z (this scene's camera is a proper frame): z = -0.
        self.assertTrue(Gf.IsClose(got, Gf.Vec3d(12, 0, 0), 1e-9), got)

    def test_the_prototypes_are_not_drawn_in_place(self):
        protos = self.stage.GetPrimAtPath("/Scene/Prototypes")
        self.assertEqual(UsdGeom.Imageable(protos).ComputeVisibility(), "invisible")
        post = self.stage.GetPrimAtPath("/Scene/Prototypes/post")
        self.assertTrue(post)
        self.assertEqual(UsdGeom.Imageable(post).ComputeVisibility(), "invisible")
        inst = self.stage.GetPrimAtPath("/Scene/Shapes/post")
        self.assertEqual(UsdGeom.Imageable(inst).ComputeVisibility(), "inherited")

    def test_empty_and_unknown_objects_are_dropped_with_a_note(self):
        self.assertIsNone(self.stage.GetPrimAtPath("/Scene/Prototypes/empty") or None)
        self.assertEqual(len(dropped(self.stage)), 2)  # ObjectInstance "empty" and "nothere"
        shapes = [c.GetName() for c in self.stage.GetPrimAtPath("/Scene/Shapes").GetChildren()]
        self.assertEqual(shapes, ["sphere", "post", "post_1", "post_2"])

    def test_the_bounding_box_covers_the_instances(self):
        cache = UsdGeom.BBoxCache(Usd.TimeCode.Default(), [UsdGeom.Tokens.default_], True)
        box = cache.ComputeWorldBound(self.stage.GetDefaultPrim()).ComputeAlignedRange()
        self.assertGreater(box.GetMax()[0], 11.9)
        self.assertGreater(box.GetMax()[2], 4.9)  # post_2 at pbrt z = -5 is at z = 5 after the mirror
        self.assertFalse(box.IsEmpty())


class HandednessTest(t.StageTestCase):
    SIZE = (200, 100)

    def test_a_proper_pbrt_camera_gets_one_mirror_on_the_root(self):
        stage = t.open_stage(t.data("left_handed.pbrt"))
        ops = UsdGeom.Xformable(stage.GetDefaultPrim()).GetOrderedXformOps()
        self.assertEqual(len(ops), 1)
        self.assertEqual(ops[0].GetOpName(), "xformOp:scale")
        self.assertEqual(ops[0].Get(), Gf.Vec3f(1, 1, -1))

    def test_the_camera_is_proper_in_the_world(self):
        stage = t.open_stage(t.data("left_handed.pbrt"))
        matrix = world_matrix(stage.GetPrimAtPath("/Scene/Cameras/Camera"))
        self.assertAlmostEqual(matrix.GetDeterminant3(), 1.0, places=9)

    def test_the_image_is_not_mirrored(self):
        # pbrt's LookAt camera at +z sees world +x on the image LEFT. The big
        # sphere is at x = +2 and the small one at x = -2.
        stage = t.open_stage(t.data("left_handed.pbrt"))
        big = project(stage, "/Scene/Cameras/Camera", world_point(stage, "/Scene/Shapes/sphere"), self.SIZE)
        small = project(stage, "/Scene/Cameras/Camera", world_point(stage, "/Scene/Shapes/sphere_1"), self.SIZE)
        self.assertLess(big[0], self.SIZE[0] / 2)
        self.assertGreater(small[0], self.SIZE[0] / 2)
        # Exact pixel columns from pbrt's perspective camera (fov 30 on the
        # shorter, vertical, axis; 200 x 100): x_ndc = x_cam / (z_cam tan(15 deg) * 2).
        scale = 1 / (5 * math.tan(math.radians(15)) * 2)
        # The camera's right axis is world -x, so x_cam = -2 for the big sphere.
        self.assertAlmostEqual(big[0], 100 * (1 - 2 * scale), delta=0.01)
        self.assertAlmostEqual(small[0], 100 * (1 + 2 * scale), delta=0.01)

    def test_the_triangle_behind_the_spheres_is_farther(self):
        stage = t.open_stage(t.data("left_handed.pbrt"))
        camera = world_point(stage, "/Scene/Cameras/Camera")
        sphere = world_point(stage, "/Scene/Shapes/sphere")
        tri = world_point(stage, "/Scene/Shapes/trianglemesh", (0, 0, -1))
        self.assertGreater((tri - camera).GetLength(), (sphere - camera).GetLength())

    def test_a_camera_that_already_flips_needs_no_mirror(self):
        stage = t.open_stage(t.data("shapes.pbrt"))
        self.assertEqual(UsdGeom.Xformable(stage.GetDefaultPrim()).GetOrderedXformOps(), [])
        matrix = world_matrix(stage.GetPrimAtPath("/Scene/Cameras/Camera"))
        self.assertAlmostEqual(matrix.GetDeterminant3(), 1.0, places=9)

    def test_the_conversion_can_be_turned_off(self):
        stage = t.open_stage(t.data("left_handed.pbrt"), convertCoordinates="0")
        self.assertEqual(UsdGeom.Xformable(stage.GetDefaultPrim()).GetOrderedXformOps(), [])
        camera = world_matrix(stage.GetPrimAtPath("/Scene/Cameras/Camera"))
        self.assertAlmostEqual(camera.GetDeterminant3(), 1.0, places=9)  # still a proper camera
        # The geometry is as written, and the image is mirrored horizontally.
        self.assertEqual(world_point(stage, "/Scene/Shapes/sphere"), Gf.Vec3d(2, 0, 0))
        big = project(stage, "/Scene/Cameras/Camera", world_point(stage, "/Scene/Shapes/sphere"), self.SIZE)
        self.assertGreater(big[0], self.SIZE[0] / 2)

    def test_an_invalid_argument_value_keeps_the_default(self):
        ok, err = t.open_in_subprocess(t.data("left_handed.pbrt") + ":SDF_FORMAT_ARGS:convertCoordinates=maybe")
        self.assertTrue(ok, err)
        self.assertIn("convertCoordinates", err)


class CameraTest(t.StageTestCase):
    def test_lens_window_and_depth_of_field(self):
        stage = t.open_stage(t.data("camera_lens.pbrt"))
        camera = UsdGeom.Camera(stage.GetPrimAtPath("/Scene/Cameras/Camera"))
        # fov 60 on a window of 2 x 3 (screenwindow [-1 1 -1.5 1.5]), film 600 x 900.
        self.assertAlmostEqual(camera.GetFocalLengthAttr().Get(), 36 / (2 * math.tan(math.radians(30))), places=4)
        self.assertAlmostEqual(camera.GetHorizontalApertureAttr().Get(), 36, places=5)
        self.assertAlmostEqual(camera.GetVerticalApertureAttr().Get(), 54, places=5)
        # f-stop: focal length over the lens diameter (0.2 units = 2 in USD's tenths).
        self.assertAlmostEqual(camera.GetFStopAttr().Get(), camera.GetFocalLengthAttr().Get() / 2, places=4)
        self.assertEqual(camera.GetFocusDistanceAttr().Get(), 3)
        self.assertEqual(camera.GetProjectionAttr().Get(), "perspective")
        self.assertEqual(camera.GetClippingRangeAttr().Get(), Gf.Vec2f(0.01, 100000))
        settings = UsdRender.Settings(stage.GetPrimAtPath("/Scene/Render/Settings"))
        self.assertEqual(settings.GetResolutionAttr().Get(), Gf.Vec2i(600, 900))
        # The 2:3 window on a 2:3 film: square pixels.
        self.assertEqual(settings.GetPixelAspectRatioAttr().Get(), 1.0)

    def test_the_sphere_in_front_of_the_camera_is_centred(self):
        stage = t.open_stage(t.data("camera_lens.pbrt"))
        x, y = project(stage, "/Scene/Cameras/Camera", world_point(stage, "/Scene/Shapes/sphere"), (600, 900))
        self.assertAlmostEqual(x, 300, delta=1e-6)
        self.assertAlmostEqual(y, 450, delta=1e-6)

    def test_fov_spans_the_shorter_axis_in_a_landscape_image(self):
        stage = t.open_stage(t.data("left_handed.pbrt"))  # fov 30, 200 x 100
        camera = UsdGeom.Camera(stage.GetPrimAtPath("/Scene/Cameras/Camera"))
        vertical = 2 * math.atan(camera.GetVerticalApertureAttr().Get() / 2 / camera.GetFocalLengthAttr().Get())
        self.assertAlmostEqual(math.degrees(vertical), 30, places=4)

    def test_other_camera_types_are_dropped(self):
        stage = t.open_stage(t.data("unsupported.pbrt"))
        self.assertFalse(stage.GetPrimAtPath("/Scene/Cameras/Camera"))
        settings = UsdRender.Settings(stage.GetPrimAtPath("/Scene/Render/Settings"))
        self.assertEqual(settings.GetResolutionAttr().Get(), Gf.Vec2i(64, 64))
        self.assertEqual(len(settings.GetCameraRel().GetTargets()), 0)

    def test_the_default_camera_is_pbrts(self):
        stage = t.open_stage(t.data("instances.pbrt"))
        camera = UsdGeom.Camera(stage.GetPrimAtPath("/Scene/Cameras/Camera"))
        self.assertAlmostEqual(camera.GetFocalLengthAttr().Get(), 10.125, places=4)  # fov 90, 16:9


class DroppedTest(t.StageTestCase):
    def test_unsupported_content_is_recorded_not_fatal(self):
        stage = t.open_stage(t.data("unsupported.pbrt"))
        names = [c.GetName() for c in stage.GetPrimAtPath("/Scene/Shapes").GetChildren()]
        self.assertEqual(names, ["sphere", "trianglemesh"])
        notes = dropped(stage)
        joined = "\n".join(notes)
        for fragment in ("end time", "unknown directive", "cone", "unknown type", "degree 2",
                         "whitebalance", "spherical"):
            self.assertIn(fragment, joined)
        # Messages never quote the file's content.
        self.assertNotIn("SecretDirective", joined)
        self.assertNotIn("do not quote me", joined)
        self.assertNotIn("madeup", joined)
        note = stage.GetRootLayer().customLayerData["pbrt"]
        self.assertEqual(list(note["ignored"]), ["Sampler"])
        self.assertTrue(note["motionDropped"])

    def test_no_camera_means_no_render_product(self):
        # The spherical camera is not authored, so no product names a camera
        # that is not there; the render settings keep the film resolution.
        stage = t.open_stage(t.data("unsupported.pbrt"))
        self.assertFalse(stage.GetPrimAtPath("/Scene/Cameras/Camera"))
        self.assertFalse(stage.GetPrimAtPath("/Scene/Render/Products/Main"))
        settings = UsdRender.Settings(stage.GetPrimAtPath("/Scene/Render/Settings"))
        self.assertEqual(settings.GetProductsRel().GetTargets(), [])
        self.assertEqual(tuple(settings.GetResolutionAttr().Get()), (64, 64))

    def test_the_warnings_reach_stderr_without_quoting(self):
        ok, err = t.open_in_subprocess(t.data("unsupported.pbrt"))
        self.assertTrue(ok)
        self.assertIn("cone", err)
        self.assertNotIn("SecretDirective", err)
        self.assertNotIn("do not quote me", err)


class LightsTest(t.StageTestCase):
    @classmethod
    def setUpClass(cls):
        cls.stage = t.open_stage(t.data("lights.pbrt"))

    def light(self, name):
        prim = self.stage.GetPrimAtPath("/Scene/Lights/" + name)
        self.assertTrue(prim, name)
        return prim

    def axis(self, prim):
        """World direction a light emits along (its local -Z)."""
        return world_matrix(prim).TransformDir(Gf.Vec3d(0, 0, -1)).GetNormalized()

    def test_the_lights_have_stable_names_in_file_order(self):
        names = [c.GetName() for c in self.stage.GetPrimAtPath("/Scene/Lights").GetChildren()]
        self.assertEqual(names, ["Point", "Spot", "Distant", "Dome"])
        self.assertEqual(self.stage.GetRootLayer().customLayerData["pbrt"]["lights"], 4)

    def test_the_point_light_keeps_its_radiant_intensity(self):
        light = UsdLux.SphereLight(self.light("Point"))
        self.assertTrue(light.GetTreatAsPointAttr().Get())
        self.assertFalse(light.GetNormalizeAttr().Get())
        self.assertEqual(light.GetExposureAttr().Get(), 0.0)
        self.assertEqual(light.GetColorAttr().Get(), Gf.Vec3f(2, 1, 0.5))
        r = light.GetRadiusAttr().Get()
        # intensity = scale * I: the radiance of the sphere times its projected area.
        self.assertAlmostEqual(light.GetIntensityAttr().Get() * math.pi * r * r, 3.0, delta=1e-4)
        self.assertTrue(Gf.IsClose(world_point(self.stage, "/Scene/Lights/Point"), Gf.Vec3d(0, 4, 0), 1e-9))

    def test_the_spot_light_points_at_its_target_with_pbrts_cone(self):
        prim = self.light("Spot")
        light = UsdLux.SphereLight(prim)
        shaping = UsdLux.ShapingAPI(prim)
        self.assertTrue(prim.HasAPI(UsdLux.ShapingAPI))
        self.assertAlmostEqual(shaping.GetShapingConeAngleAttr().Get(), 30, places=5)
        self.assertAlmostEqual(shaping.GetShapingConeSoftnessAttr().Get(), 0.2, places=5)
        self.assertTrue(Gf.IsClose(self.axis(prim), Gf.Vec3d(0, -1, 0), 1e-9))
        self.assertTrue(Gf.IsClose(world_point(self.stage, "/Scene/Lights/Spot"), Gf.Vec3d(0, 5, 0), 1e-9))
        # power / (2 pi ((1 - cos start) + (cos start - cos end) / 2)), a colour of luminance 1.
        start, end = math.cos(math.radians(24)), math.cos(math.radians(30))
        k = 2 * math.pi * ((1 - start) + (start - end) / 2)
        r = light.GetRadiusAttr().Get()
        self.assertAlmostEqual(light.GetIntensityAttr().Get() * math.pi * r * r, 100 / k, delta=1e-3)
        c = light.GetColorAttr().Get()
        self.assertAlmostEqual(0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2], 1.0, delta=2e-3)
        self.assertGreater(c[0], c[2] * 2)  # 3000 K is warm

    def test_the_distant_light_is_a_normalised_irradiance_along_to_minus_from(self):
        prim = self.light("Distant")
        light = UsdLux.DistantLight(prim)
        self.assertTrue(light.GetNormalizeAttr().Get())
        self.assertEqual(light.GetAngleAttr().Get(), 0.0)
        self.assertEqual(light.GetIntensityAttr().Get(), 2.0)
        self.assertEqual(light.GetColorAttr().Get(), Gf.Vec3f(1, 0.9, 0.8))
        # Rotate -90 about x turns the direction (0, 0, -1) to (0, -1, 0).
        self.assertTrue(Gf.IsClose(self.axis(prim), Gf.Vec3d(0, -1, 0), 1e-9))

    def test_the_uniform_infinite_light_is_a_dome_of_illuminance_over_pi(self):
        dome = UsdLux.DomeLight(self.light("Dome"))
        self.assertFalse(dome.GetNormalizeAttr().Get())
        self.assertFalse(dome.GetTextureFileAttr().HasAuthoredValue())
        self.assertEqual(dome.GetColorAttr().Get(), Gf.Vec3f(0.1, 0.2, 0.3))
        self.assertAlmostEqual(dome.GetIntensityAttr().Get(), 3 / math.pi, places=5)

    def emission(self, material_path):
        shader = UsdShade.Shader(self.stage.GetPrimAtPath(material_path + "/Surface"))
        self.assertTrue(shader, material_path)

        def get(name):
            return shader.GetInput(name).Get() if shader.GetInput(name) else None
        return {"color": get("emission_color"), "luminance": get("emission_luminance"),
                "thin": get("geometry_thin_walled"), "base": get("base_color"),
                "specular": get("specular_weight")}

    def bound(self, name):
        prim = self.stage.GetPrimAtPath("/Scene/Shapes/" + name)
        return UsdShade.MaterialBindingAPI(prim).ComputeBoundMaterial()[0].GetPath()

    def test_area_lights_become_emissive_materials_on_the_geometry(self):
        # One-sided radiance 4 on the disk and on the mesh: one shared material.
        self.assertEqual(self.bound("disk"), "/Scene/Materials/Default_Emissive")
        self.assertEqual(self.bound("trianglemesh"), "/Scene/Materials/Default_Emissive")
        e = self.emission("/Scene/Materials/Default_Emissive")
        self.assertEqual(e["color"], Gf.Vec3f(4, 4, 4))
        self.assertEqual(e["luminance"], 1.0)
        self.assertIsNone(e["thin"])
        # The emitter keeps its own (default diffuse) surface under the emission.
        self.assertEqual(e["base"], Gf.Vec3f(0.5, 0.5, 0.5))
        self.assertEqual(e["specular"], 0.0)
        # The emitters stay geometry, visible to the camera.
        for name in ("disk", "trianglemesh", "sphere"):
            prim = self.stage.GetPrimAtPath("/Scene/Shapes/" + name)
            self.assertEqual(UsdGeom.Imageable(prim).ComputeVisibility(), "inherited")

    def test_two_sided_power_and_blackbody_on_a_sphere(self):
        self.assertEqual(self.bound("sphere"), "/Scene/Materials/Default_Emissive_1")
        e = self.emission("/Scene/Materials/Default_Emissive_1")
        self.assertTrue(e["thin"])
        # power / (2 sides * object-space area pi * pi), a colour of luminance 1.
        self.assertAlmostEqual(e["luminance"], 10 / (2 * math.pi * math.pi), places=5)
        c = e["color"]
        self.assertAlmostEqual(0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2], 1.0, delta=2e-3)

    def test_an_interface_material_gets_no_emission_and_other_shapes_stay_grey(self):
        # (the shapes take the name of their NamedMaterial: "hole" is the interface sphere)
        self.assertEqual(self.bound("hole"), "/Scene/Materials/hole")
        self.assertEqual(self.bound("sphere_1"), "/Scene/Materials/Default")
        note = self.stage.GetRootLayer().customLayerData["pbrt"]
        self.assertEqual(note["areaLightShapes"], 3)
        self.assertEqual(note["areaLightMaterials"], 2)

    def test_dropped_light_types_are_recorded(self):
        text = " ".join(dropped(self.stage))
        self.assertIn("goniometric", text)
        self.assertIn("projection", text)
        self.assertIn("interface", text)

    def test_a_scene_without_lights_gets_none(self):
        stage = t.open_stage(t.data("shapes.pbrt"))
        self.assertFalse(stage.GetPrimAtPath("/Scene/Lights"))
        self.assertFalse(stage.GetPrimAtPath("/Scene/Materials/Default_Emissive"))

    def test_no_placeholder_dome_remains(self):
        stage = t.open_stage(t.data("minimal.pbrt"))
        dome = UsdLux.DomeLight(stage.GetPrimAtPath("/Scene/Lights/Dome"))
        self.assertTrue(dome)
        self.assertFalse(stage.GetPrimAtPath("/Scene/Lights/PlaceholderDome"))
        self.assertEqual(dome.GetColorAttr().Get(), Gf.Vec3f(1, 1, 1))
        self.assertEqual(dome.GetIntensityAttr().Get(), 1.0)


class ExposureTest(t.StageTestCase):
    def test_shutter_and_iso_scale_the_camera_exposure(self):
        stage = t.open_stage(t.data("exposure.pbrt"))
        camera = UsdGeom.Camera(stage.GetPrimAtPath("/Scene/Cameras/Camera"))
        # imaging ratio = shutter interval (0.5) * iso (400) / 100 = 2, one stop
        self.assertAlmostEqual(camera.GetExposureAttr().Get(), 1.0, places=6)

    def test_the_default_film_does_not_change_the_exposure(self):
        stage = t.open_stage(t.data("lights.pbrt"))
        camera = UsdGeom.Camera(stage.GetPrimAtPath("/Scene/Cameras/Camera"))
        self.assertFalse(camera.GetExposureAttr().HasAuthoredValue())


class FlippedCameraTest(t.StageTestCase):
    """The camera of the three archives: x flipped before LookAt, a frame with a
    negative determinant, so no mirror is needed and +x is on the image right."""
    SIZE = (200, 100)

    @classmethod
    def setUpClass(cls):
        cls.stage = t.open_stage(t.data("flipped_camera.pbrt"))

    def test_no_mirror_is_needed(self):
        self.assertEqual(UsdGeom.Xformable(self.stage.GetDefaultPrim()).GetOrderedXformOps(), [])
        matrix = world_matrix(self.stage.GetPrimAtPath("/Scene/Cameras/Camera"))
        self.assertAlmostEqual(matrix.GetDeterminant3(), 1.0, places=9)

    def test_the_big_sphere_at_plus_x_is_on_the_right(self):
        camera = "/Scene/Cameras/Camera"
        big = project(self.stage, camera, world_point(self.stage, "/Scene/Shapes/sphere"), self.SIZE)
        small = project(self.stage, camera, world_point(self.stage, "/Scene/Shapes/sphere_1"), self.SIZE)
        scale = 1 / (5 * math.tan(math.radians(15)) * 2)
        # pbrt: x_cam = +x_world here (the flip cancels the LookAt's), so the column is 100 (1 + 2 scale).
        self.assertAlmostEqual(big[0], 100 * (1 + 2 * scale), delta=0.01)
        self.assertAlmostEqual(small[0], 100 * (1 - 2 * scale), delta=0.01)
        self.assertAlmostEqual(big[1], 50, delta=0.01)


class ObjectTransformsTest(t.StageTestCase):
    """pbrt: the shapes of an object keep the full CTM at their definition, the
    instance multiplies its own CTM on the left."""

    @classmethod
    def setUpClass(cls):
        cls.stage = t.open_stage(t.data("object_transforms.pbrt"))

    def vertex(self, instance, local):
        proxies = self.stage.GetPrimAtPath("/Scene/Shapes/" + instance).GetFilteredChildren(
            Usd.TraverseInstanceProxies())
        mesh = [c for c in proxies if c.GetTypeName() == "Mesh"][0]
        return world_matrix(mesh).Transform(Gf.Vec3d(*local))

    def test_a_shear_and_a_mirroring_instance_compose_in_pbrts_order(self):
        # Vertex (0, 1, 0): the shear (x += y / 2, then y += 2) gives (0.5, 3, 0), the
        # definition's Translate 1 0 0 gives (1.5, 3, 0); Rotate 90 about z gives (-3, 1.5, 0),
        # Scale -1 1 1 gives (3, 1.5, 0), Translate 0 0 -3 gives (3, 1.5, -3). The root mirrors z
        # for this proper camera.
        got = self.vertex("arm", (0, 1, 0))
        self.assertTrue(Gf.IsClose(got, Gf.Vec3d(3, 1.5, 3), 1e-9), got)
        # (1, 0, 0): shear (1, 2, 0), translate (2, 2, 0), rotate (-2, 2, 0), scale (2, 2, 0).
        self.assertTrue(Gf.IsClose(self.vertex("arm", (1, 0, 0)), Gf.Vec3d(2, 2, 3), 1e-9))

    def test_an_instance_without_a_transform_uses_the_definition_only(self):
        got = self.vertex("arm_1", (0, 1, 0))
        self.assertTrue(Gf.IsClose(got, Gf.Vec3d(1.5, 3, 0), 1e-9), got)

    def test_the_two_instances_share_one_prototype(self):
        a = self.stage.GetPrimAtPath("/Scene/Shapes/arm")
        b = self.stage.GetPrimAtPath("/Scene/Shapes/arm_1")
        self.assertEqual(a.GetPrototype().GetPath(), b.GetPrototype().GetPath())

    def test_the_mirroring_instance_has_a_negative_determinant(self):
        # Its own transform mirrors x; with the root's z mirror the world matrix is proper again.
        local = UsdGeom.Xformable(self.stage.GetPrimAtPath("/Scene/Shapes/arm")).GetLocalTransformation()
        self.assertLess(local.GetDeterminant3(), 0)
        self.assertGreater(world_matrix(self.stage.GetPrimAtPath("/Scene/Shapes/arm")).GetDeterminant3(), 0)


class ScreenWindowTest(t.StageTestCase):
    def test_a_window_shifted_right_puts_the_axis_on_the_left_edge(self):
        # pbrt: screenwindow [0 2 -1 1] has its left edge on the optical axis, so a
        # point on the axis lands in pixel column 0 (and the window's top row is y = 1).
        layer = Sdf.Layer.CreateAnonymous(".pbrt")
        self.assertTrue(layer.ImportFromString(
            'Camera "perspective" "float fov" 90 "float screenwindow" [ 0 2 -1 1 ]\n'
            'Film "rgb" "integer xresolution" 200 "integer yresolution" 100\n'
            'WorldBegin\nTranslate 0 0 5\nShape "sphere"\n'))
        stage = Usd.Stage.Open(layer)
        axis = project(stage, "/Scene/Cameras/Camera", Gf.Vec3d(0, 0, -5), (200, 100))
        self.assertAlmostEqual(axis[0], 0, delta=0.01)
        self.assertAlmostEqual(axis[1], 50, delta=0.01)
        # The point at screen x = 2 (the window's right edge) is at camera x = 2 z / cot(45).
        edge = project(stage, "/Scene/Cameras/Camera", Gf.Vec3d(10, 0, -5), (200, 100))
        self.assertAlmostEqual(edge[0], 200, delta=0.01)


class IncludeAndPlyTest(t.StageTestCase):
    def test_include_import_and_ply(self):
        stage = t.open_stage(t.data("include_main.pbrt"))
        names = [c.GetName() for c in stage.GetPrimAtPath("/Scene/Shapes").GetChildren()]
        # shared.pbrt: a sphere at x = 1, then more.pbrt: a triangle, which tries
        # to include the root file again (a cycle). Then the two plymeshes.
        expected = ["sphere", "trianglemesh", "quad"]
        if HAVE_ZLIB:
            expected.append("quad_1")
        self.assertEqual(names, expected)
        self.assertEqual(world_point(stage, "/Scene/Shapes/sphere").GetLength() > 0, True)
        quad = UsdGeom.Mesh(stage.GetPrimAtPath("/Scene/Shapes/quad"))
        self.assertEqual(list(quad.GetFaceVertexCountsAttr().Get()), [4])
        self.assertEqual(quad.GetNormalsInterpolation(), "faceVarying")
        self.assertEqual(UsdGeom.PrimvarsAPI(quad).GetPrimvar("st").GetInterpolation(), "faceVarying")
        note = stage.GetRootLayer().customLayerData["pbrt"]
        self.assertEqual(list(note["includes"]), ["include/shared.pbrt", "../include/more.pbrt",
                                                  "include_main.pbrt"])
        self.assertTrue(any("cycle" in line for line in dropped(stage)))

    @unittest.skipUnless(HAVE_ZLIB, "this build has no zlib")
    def test_a_gzipped_ply_reads_like_the_plain_one(self):
        stage = t.open_stage(t.data("include_main.pbrt"))
        plain = UsdGeom.Mesh(stage.GetPrimAtPath("/Scene/Shapes/quad"))
        gz = UsdGeom.Mesh(stage.GetPrimAtPath("/Scene/Shapes/quad_1"))
        self.assertEqual(list(plain.GetPointsAttr().Get()), list(gz.GetPointsAttr().Get()))

    @unittest.skipIf(HAVE_ZLIB, "this build has zlib")
    def test_a_gzipped_ply_without_zlib_is_a_recorded_problem(self):
        stage = t.open_stage(t.data("include_main.pbrt"))
        self.assertTrue(any("plymesh" in line for line in dropped(stage)))

    def test_a_scene_read_from_a_string_has_no_file_access(self):
        layer = Sdf.Layer.CreateAnonymous(".pbrt")
        self.assertTrue(layer.ImportFromString(
            'WorldBegin\nInclude "x.pbrt"\nShape "plymesh" "string filename" "x.ply"\n'
            'Shape "sphere"\n'))
        stage = Usd.Stage.Open(layer)
        self.assertEqual([c.GetName() for c in stage.GetPrimAtPath("/Scene/Shapes").GetChildren()], ["sphere"])
        self.assertEqual(len(dropped(stage)), 2)


class OutputTest(t.StageTestCase):
    FIXTURES = ["shapes", "instances", "left_handed", "flipped_camera", "object_transforms",
                "camera_lens", "lights", "exposure", "unsupported", "include_main", "minimal"]

    def test_the_same_input_gives_byte_identical_usda(self):
        for name in self.FIXTURES:
            with self.subTest(fixture=name):
                path = t.data(name + ".pbrt")
                first = t.flattened_usda(path)
                second = t.flattened_usda(path)
                self.assertEqual(first, second)
                code, out1, err = t.run_tool("usdcat", "--flatten", path)
                self.assertEqual(code, 0, err)
                code, out2, err = t.run_tool("usdcat", "--flatten", path)
                self.assertEqual(out1, out2)

    def test_usdchecker_passes(self):
        for name in self.FIXTURES:
            with self.subTest(fixture=name):
                code, out, err = t.run_usdchecker(t.data(name + ".pbrt"))
                self.assertEqual(code, 0, out + err)

    def test_flattened_stages_match_the_golden_files(self):
        for name in ("shapes", "instances", "left_handed", "flipped_camera", "object_transforms",
                     "camera_lens", "lights", "unsupported"):
            with self.subTest(fixture=name):
                self.assertGolden(t.data(name + ".pbrt"), t.data(name + ".usda"))


if __name__ == "__main__":
    t.run()
