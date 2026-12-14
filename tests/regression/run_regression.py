# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""Regression suite: each small synthetic pbrt scene in scenes/ is converted
and compared with its golden file in goldens/ (numbers within rounding, see
usd_scene_import_test.same_usda), checked with usdchecker, and held to the
targeted values below.

    python run_regression.py [scene ...]     # no name: every scene

USD_SCENE_IMPORT_UPDATE_GOLDEN=1 rewrites the golden files. File paths in the
stage are written relative to the tests folder as <TESTS>."""

import math
import os
import sys
import unittest

from pxr import Gf, Usd, UsdGeom, UsdLux, UsdRender, UsdShade

import usd_scene_import_test as t

HERE = os.path.dirname(os.path.abspath(__file__))
TESTS = os.path.dirname(HERE)
SCENES = os.path.join(HERE, "scenes")
GOLDENS = os.path.join(HERE, "goldens")


def scene_path(name):
    return os.path.join(SCENES, name + ".pbrt")


def note(stage):
    return stage.GetRootLayer().customLayerData.get("pbrt", {})


def dropped(stage):
    return "\n".join(note(stage).get("dropped", []))


def surface(stage, prim_path):
    prim = stage.GetPrimAtPath(prim_path)
    material = UsdShade.MaterialBindingAPI(prim).ComputeBoundMaterial()[0]
    source = material.GetSurfaceOutput("mtlx").GetConnectedSource()
    return UsdShade.Shader(source[0].GetPrim())


def value(shader, name):
    shader_input = shader.GetInput(name)
    return shader_input.Get() if shader_input else None


def color_space(shader, name):
    return shader.GetInput(name).GetAttr().GetColorSpace()


def node_ids(material_prim):
    return [UsdShade.Shader(p).GetIdAttr().Get() for p in Usd.PrimRange(material_prim)
            if p.IsA(UsdShade.Shader)]


def shape_names(stage):
    return [p.GetName() for p in stage.GetPrimAtPath("/Scene/Shapes").GetChildren()]


def check_sphere_parametrisation(tc, prim):
    # A sphere whose material reads (u, v) or the tangent frame is a mesh with
    # pbrt's parametrisation: u = phi / 2 pi, v = (theta - pi) / (0 - pi).
    tc.assertTrue(prim.IsA(UsdGeom.Mesh), prim.GetPath())
    mesh = UsdGeom.Mesh(prim)
    st = UsdGeom.PrimvarsAPI(prim).GetPrimvar("st")
    tc.assertEqual(st.GetInterpolation(), UsdGeom.Tokens.vertex)
    points, uvs = mesh.GetPointsAttr().Get(), st.Get()
    tc.assertEqual(len(points), len(uvs))
    checked = 0
    for p, (u, v) in zip(points, uvs):
        rho = math.hypot(p[0], p[1])
        if rho < 1e-3 or u in (0, 1):
            continue  # poles and the seam
        phi = math.atan2(p[1], p[0]) % (2 * math.pi)
        tc.assertAlmostEqual(u, phi / (2 * math.pi), places=4)
        tc.assertAlmostEqual(v, 1 - math.acos(max(-1, min(1, p[2]))) / math.pi, places=4)
        checked += 1
    tc.assertGreater(checked, 1000)


# --- targeted checks, one function per scene -------------------------------

def check_shapes_quadrics(tc, stage):
    names = shape_names(stage)
    tc.assertEqual(len(names), 4, names)
    tc.assertTrue(stage.GetPrimAtPath("/Scene/Shapes/sphere").IsA(UsdGeom.Sphere))


def check_shapes_meshes(tc, stage):
    meshes = [p for p in stage.GetPrimAtPath("/Scene/Shapes").GetChildren() if p.IsA(UsdGeom.Mesh)]
    tc.assertEqual(len(meshes), 5)
    schemes = [UsdGeom.Mesh(m).GetSubdivisionSchemeAttr().Get() for m in meshes]
    tc.assertIn("loop", schemes)
    tc.assertTrue(any(n.startswith("quad") for n in shape_names(stage)))  # the PLY file


def check_shapes_curves(tc, stage):
    curves = [p for p in stage.GetPrimAtPath("/Scene/Shapes").GetChildren()
              if p.IsA(UsdGeom.BasisCurves)]
    tc.assertEqual(len(curves), 2)
    tc.assertEqual(sorted(UsdGeom.BasisCurves(c).GetBasisAttr().Get() for c in curves),
                   ["bezier", "bspline"])
    tc.assertIn("degree 2", dropped(stage))


def check_camera_perspective(tc, stage):
    camera = UsdGeom.Camera(stage.GetPrimAtPath("/Scene/Cameras/Camera"))
    # fov 35 spans the shorter side of the window [-1, 1] x [-0.5, 0.75]: the
    # focal length is 36 / (w tan(fov / 2)) with w = 2.
    focal = 36 / (2 * math.tan(math.radians(17.5)))
    tc.assertAlmostEqual(camera.GetFocalLengthAttr().Get(), focal, places=4)
    tc.assertAlmostEqual(camera.GetVerticalApertureAttr().Get(), 36 * 1.25 / 2, places=4)
    tc.assertAlmostEqual(camera.GetFStopAttr().Get(), focal / (20 * 0.05), places=3)
    tc.assertAlmostEqual(camera.GetFocusDistanceAttr().Get(), 9, places=5)
    # shutter 0.5 at ISO 200: an imaging ratio of 1, so no exposure; no motion,
    # so no shutter is authored.
    tc.assertFalse(camera.GetExposureAttr().HasAuthoredValue())
    tc.assertFalse(camera.GetShutterCloseAttr().HasAuthoredValue())
    # No cropwindow: no data window.
    settings = UsdRender.Settings(stage.GetPrimAtPath("/Scene/Render/Settings"))
    tc.assertFalse(settings.GetDataWindowNDCAttr().HasAuthoredValue())


def data_window(stage):
    return UsdRender.Settings(stage.GetPrimAtPath("/Scene/Render/Settings")).GetDataWindowNDCAttr().Get()


def check_camera_cropwindow(tc, stage):
    # Pixels 7 to 31 and rows 12 to 43 of 64 x 48 (raster y down), as USD's
    # dataWindowNDC (y up).
    tc.assertVecClose(data_window(stage), (7 / 64, 1 - 44 / 48, 32 / 64, 1 - 12 / 48))
    tc.assertNotIn("cropwindow", dropped(stage))


def check_camera_pixelbounds(tc, stage):
    tc.assertVecClose(data_window(stage), (8 / 64, 1 - 20 / 48, 40 / 64, 1 - 4 / 48))
    tc.assertIn("pixelbounds is used", "\n".join(note(stage)["approximated"]))


def check_camera_orthographic(tc, stage):
    camera = UsdGeom.Camera(stage.GetPrimAtPath("/Scene/Cameras/Camera"))
    tc.assertEqual(camera.GetProjectionAttr().Get(), UsdGeom.Tokens.orthographic)
    # window [-1, 3] x [-1, 1] scene units: apertures 10x its size, offset 10x its centre.
    tc.assertAlmostEqual(camera.GetHorizontalApertureAttr().Get(), 40, places=5)
    tc.assertAlmostEqual(camera.GetVerticalApertureAttr().Get(), 20, places=5)
    tc.assertAlmostEqual(camera.GetHorizontalApertureOffsetAttr().Get(), 10, places=5)
    tc.assertFalse(camera.GetVerticalApertureOffsetAttr().HasAuthoredValue())


def check_camera_realistic(tc, stage):
    camera = UsdGeom.Camera(stage.GetPrimAtPath("/Scene/Cameras/Camera"))
    tc.assertEqual(camera.GetProjectionAttr().Get(), UsdGeom.Tokens.perspective)
    # A plano-convex 100 mm lens, 5 mm thick (index 1.5): its rear principal
    # plane is 5 / 1.5 mm in front of its flat back, the front one at its
    # curved front. Focused at 5 m from the film, the image distance i solves
    # 1 / (5000 - 5 - film) + 1 / i = 1 / 100 with film = i - 5 / 1.5; the
    # film is 40 * 0.8 = 32 mm wide (a 40 mm diagonal at 4:3).
    lo, hi = 100.0, 200.0
    for _ in range(200):
        i = (lo + hi) / 2
        if 1 / (5000 - 5 - (i - 5 / 1.5)) + 1 / i > 1 / 100:
            lo = i
        else:
            hi = i
    focal = 36 * i / 32
    tc.assertAlmostEqual(camera.GetFocalLengthAttr().Get(), focal, places=3)
    tc.assertAlmostEqual(camera.GetHorizontalApertureAttr().Get(), 36, places=5)
    tc.assertAlmostEqual(camera.GetVerticalApertureAttr().Get(), 27, places=5)
    tc.assertAlmostEqual(camera.GetFocusDistanceAttr().Get(), 5, places=5)
    # The lens diameter is the entrance pupil: the 10 mm stop seen through the
    # front surface, a little larger.
    pupil = camera.GetFocalLengthAttr().Get() / camera.GetFStopAttr().Get() / 0.01
    tc.assertTrue(10 < pupil < 10.5, pupil)
    # pbrt's ray weight cos^4 * area / film distance^2: about pi (5 / film)^2
    # for this slow lens, seven stops below a perspective camera.
    film = i - 5 / 1.5
    tc.assertAlmostEqual(camera.GetExposureAttr().Get(), math.log2(math.pi * (5 / film) ** 2), delta=0.05)
    notes = "\n".join(note(stage).get("approximated", []))
    tc.assertIn("approximated", notes)
    tc.assertIn("exposure", notes)
    tc.assertNotIn("camera", dropped(stage))
    product = UsdRender.Product(stage.GetPrimAtPath("/Scene/Render/Products/Main"))
    tc.assertEqual(product.GetCameraRel().GetTargets(), [camera.GetPath()])


def check_lights(tc, stage):
    lights = [p.GetTypeName() for p in stage.GetPrimAtPath("/Scene/Lights").GetChildren()]
    tc.assertEqual(sorted(lights), ["DistantLight", "DomeLight", "SphereLight", "SphereLight"])
    tc.assertIn("goniometric", dropped(stage))
    tc.assertEqual(note(stage)["areaLightShapes"], 1)


def check_materials(tc, stage):
    # Anisotropic gold: alphas sqrt(0.2) along u and sqrt(0.05) along v, in
    # OpenPBR's mapping alpha_u = r^2 sqrt(2 / (1 + (1 - a)^2)), alpha_v = (1 - a) alpha_u.
    gold = surface(stage, "/Scene/Shapes/gold")
    r, a = value(gold, "specular_roughness"), value(gold, "specular_roughness_anisotropy")
    alpha_u = r * r * math.sqrt(2 / (1 + (1 - a) ** 2))
    tc.assertAlmostEqual(alpha_u, math.sqrt(0.2), places=5)
    tc.assertAlmostEqual((1 - a) * alpha_u, math.sqrt(0.05), places=5)
    # It needs the tangent frame: a mesh with pbrt's (u, v); plain spheres stay spheres.
    check_sphere_parametrisation(tc, stage.GetPrimAtPath("/Scene/Shapes/gold"))
    # pbrt's gold spectra give F0 about (1.02, 0.78, 0.34) when the Fresnel term
    # is taken per wavelength (the red is clamped to 1); per-channel averaged
    # indices gave a paler (0.97, 0.80, 0.32).
    f0 = value(gold, "base_color")
    tc.assertAlmostEqual(f0[0], 1, places=6)
    tc.assertAlmostEqual(f0[1], 0.784, delta=0.01)
    tc.assertAlmostEqual(f0[2], 0.343, delta=0.01)
    tc.assertTrue(stage.GetPrimAtPath("/Scene/Shapes/paper").IsA(UsdGeom.Sphere))
    glass = surface(stage, "/Scene/Shapes/glass")
    tc.assertAlmostEqual(value(glass, "specular_ior"), 1.5168, places=5)
    tc.assertEqual(value(glass, "transmission_weight"), 1)
    fur = surface(stage, "/Scene/Shapes/fur")
    tc.assertAlmostEqual(value(fur, "base_color")[0], 0.5, places=6)
    tc.assertIn("hair", dropped(stage))
    mix = stage.GetPrimAtPath("/Scene/Materials/halfglass/Surface")
    tc.assertEqual(UsdShade.Shader(mix).GetIdAttr().Get(), "ND_mix_surfaceshader")


def check_subsurface(tc, stage):
    jelly = surface(stage, "/Scene/Shapes/jelly")
    tc.assertEqual(value(jelly, "subsurface_weight"), 1)
    tc.assertVecClose(value(jelly, "subsurface_color"), (0.8, 0.5, 0.3))
    # mfp (2, 1, 0.5) times scale 0.5: radius 1, scale (1, 0.5, 0.25).
    tc.assertAlmostEqual(value(jelly, "subsurface_radius"), 1, places=6)
    tc.assertVecClose(value(jelly, "subsurface_radius_scale"), (1, 0.5, 0.25))
    tc.assertAlmostEqual(value(jelly, "subsurface_scatter_anisotropy"), 0.3, places=6)
    tc.assertAlmostEqual(value(jelly, "specular_ior"), 1.4, places=6)
    wax = surface(stage, "/Scene/Shapes/wax")
    # sigma_t = 2 (0.5 + 1.5) = 4: mean free path 0.25; single-scattering albedo 0.75,
    # which pbrt's photon beam diffusion under the eta 1.33 boundary shows as 0.1537.
    tc.assertAlmostEqual(value(wax, "subsurface_radius"), 0.25, places=6)
    tc.assertVecClose(value(wax, "subsurface_color"), (0.1537,) * 3, tol=2e-4)
    skin = surface(stage, "/Scene/Shapes/skin")
    # Skin1 red: sigma_s' 0.74 + sigma_a 0.032 per unit, times 10.
    tc.assertAlmostEqual(value(skin, "subsurface_radius"), 1 / 7.72, places=6)


def check_textures(tc, stage):
    ids = node_ids(stage.GetPrimAtPath("/Scene/Materials"))
    for node in ("ND_image_color3", "ND_mix_color3", "ND_floor_vector2"):
        tc.assertIn(node, ids)
    tc.assertNotIn("dropped", note(stage))
    # The image-textured spheres carry pbrt's (u, v); the constant one stays a sphere.
    check_sphere_parametrisation(tc, stage.GetPrimAtPath("/Scene/Shapes/sphere"))
    check_sphere_parametrisation(tc, stage.GetPrimAtPath("/Scene/Shapes/sphere_1"))
    tc.assertTrue(stage.GetPrimAtPath("/Scene/Shapes/sphere_2").IsA(UsdGeom.Sphere))


def check_textures_shared_names(tc, stage):
    # Each parameter takes the texture of its type: no mismatch, and the
    # diffuse sphere's colour is the spectrum texture's.
    tc.assertNotIn("texture is needed", dropped(stage))
    tc.assertVecClose(value(surface(stage, "/Scene/Shapes/sphere"), "base_color"), (0.2, 0.4, 0.6))


def check_texture_projections(tc, stage):
    for shape in ("sphere", "cylinder", "disk"):
        prim = UsdShade.MaterialBindingAPI(stage.GetPrimAtPath("/Scene/Shapes/" + shape))
        material = prim.ComputeBoundMaterial()[0].GetPrim()
        ids = node_ids(material)
        tc.assertIn("ND_position_vector3", ids, shape)
        tc.assertNotIn("ND_geompropvalue_vector2", ids, shape)
    tc.assertNotIn("dropped", note(stage))


def check_maps(tc, stage):
    ids = node_ids(stage.GetPrimAtPath("/Scene/Materials"))
    tc.assertIn("ND_normalmap_float", ids)
    tc.assertIn("ND_bump_vector3", ids)


def check_includes_objects(tc, stage):
    tc.assertEqual(list(note(stage)["includes"]),
                   ["include/parts.pbrt", "include/imported.pbrt"])
    shared = stage.GetPrimAtPath("/Scene/Shapes/shared")
    tc.assertTrue(shared)
    # The included shape keeps the including file's transform.
    m = UsdGeom.Xformable(shared).GetLocalTransformation()
    tc.assertVecClose(m.ExtractTranslation(), (1, 0, 0))
    instances = [p for p in stage.GetPrimAtPath("/Scene/Shapes").GetChildren() if p.IsInstance()]
    tc.assertEqual(len(instances), 2)
    # Import does not leak its transform: the first instance is at the origin.
    tc.assertVecClose(UsdGeom.Xformable(instances[0]).GetLocalTransformation()
                      .ExtractTranslation(), (0, 0, 0))


def check_colour_spaces(tc, stage):
    tags = {}
    for prim in Usd.PrimRange(stage.GetPrimAtPath("/Scene/Materials")):
        if prim.IsA(UsdShade.Shader):
            for shader_input in UsdShade.Shader(prim).GetInputs():
                attr = shader_input.GetAttr()
                if str(attr.GetTypeName()) == "color3f" and not shader_input.HasConnectedSource():
                    tags.setdefault(attr.GetColorSpace(), []).append(str(attr.GetPath()))
    for tag in ("lin_rec2020", "lin_p3d65", "lin_ap0", "lin_rec709"):
        tc.assertIn(tag, tags)
    rec2020 = surface(stage, "/Scene/Shapes/sphere")
    tc.assertEqual(color_space(rec2020, "base_color"), "lin_rec2020")
    tc.assertVecClose(value(rec2020, "base_color"), (0.1, 0.8, 0.2))
    # The Attribute default keeps the colour space in effect where it was given.
    tc.assertEqual(color_space(surface(stage, "/Scene/Shapes/sphere_3"), "base_color"), "lin_ap0")
    tc.assertEqual(color_space(surface(stage, "/Scene/Shapes/sphere_4"), "base_color"),
                   "lin_rec709")
    # Lights are converted: Rec. 2020 green outside Rec. 709 is clamped; ACES
    # white is the warmer D60 (pbrt's illuminant, not adapted).
    point = UsdLux.SphereLight(stage.GetPrimAtPath("/Scene/Lights/Point"))
    tc.assertVecClose(point.GetColorAttr().Get(), (0, 1.1329, 0), tol=2e-3)
    distant = UsdLux.DistantLight(stage.GetPrimAtPath("/Scene/Lights/Distant"))
    c = distant.GetColorAttr().Get()
    tc.assertGreater(c[0], c[2])
    tc.assertNotIn("dropped", note(stage))


def check_spectrum_files(tc, stage):
    lights = stage.GetPrimAtPath("/Scene/Lights").GetChildren()
    tc.assertEqual(len(lights), 2)
    a, b = (UsdLux.SphereLight(p).GetColorAttr().Get() for p in lights)
    tc.assertVecClose(a, b)
    flat_file = surface(stage, "/Scene/Shapes/sphere")
    flat_inline = surface(stage, "/Scene/Shapes/sphere_1")
    tc.assertVecClose(value(flat_file, "base_color"), value(flat_inline, "base_color"))
    tc.assertIn("spectrum reflectance", dropped(stage))  # the missing file
    tc.assertNotIn("missing.spd", dropped(stage))


def check_motion(tc, stage):
    tc.assertEqual(stage.GetStartTimeCode(), 0)
    tc.assertEqual(stage.GetEndTimeCode(), 0)
    camera = UsdGeom.Camera(stage.GetPrimAtPath("/Scene/Cameras/Camera"))
    tc.assertEqual(camera.GetShutterOpenAttr().Get(), 0)
    tc.assertEqual(camera.GetShutterCloseAttr().Get(), 0.5)
    sphere = UsdGeom.Xformable(stage.GetPrimAtPath("/Scene/Shapes/sphere"))
    tc.assertEqual([op.GetOpName() for op in sphere.GetOrderedXformOps()],
                   ["xformOp:translate", "xformOp:orient", "xformOp:transform:stretch"])
    tc.assertEqual(sphere.GetPrim().GetAttribute("xformOp:translate").GetTimeSamples(), [0, 1])

    def moved(time, point):
        return sphere.GetLocalTransformation(Usd.TimeCode(time)).Transform(Gf.Vec3d(*point))

    # Start: identity. End: Translate 2 0 0, Rotate 90 about z. Halfway, pbrt
    # interpolates the translation linearly and the rotation by slerp.
    tc.assertVecClose(moved(0, (1, 0, 0)), (1, 0, 0), tol=1e-6)
    tc.assertVecClose(moved(1, (1, 0, 0)), (2, 1, 0), tol=1e-6)
    h = math.sqrt(0.5)
    tc.assertVecClose(moved(0.5, (1, 0, 0)), (1 + h, h, 0), tol=1e-6)
    tc.assertEqual(note(stage)["animatedPrims"], 3)  # the camera, the sphere, the instance
    tc.assertTrue(note(stage)["motionDropped"])  # the light


def check_static_no_motion(tc, stage):
    text = t.flattened_usda(scene_path("static_no_motion"))
    tc.assertNotIn("timeSamples", text)
    tc.assertNotIn("shutter", text)
    tc.assertNotIn("startTimeCode", text)


def check_media(tc, stage):
    smoke = surface(stage, "/Scene/Shapes/sphere")
    # sigma_t = 2 ((0.1, 0.2, 0.3) + (0.4, 0, 0)) = (1, 0.4, 0.6): depth 1 / 1.
    tc.assertAlmostEqual(value(smoke, "transmission_depth"), 1, places=6)
    tc.assertVecClose(value(smoke, "transmission_color"),
                      (math.exp(-1), math.exp(-0.4), math.exp(-0.6)))
    tc.assertVecClose(value(smoke, "transmission_scatter"), (0.8, 0, 0))
    tc.assertAlmostEqual(value(smoke, "transmission_scatter_anisotropy"), 0.25, places=6)
    milk = surface(stage, "/Scene/Shapes/sphere_1")
    tc.assertEqual(value(milk, "transmission_weight"), 1)
    tc.assertEqual(value(milk, "specular_ior"), 1)
    tc.assertAlmostEqual(value(milk, "transmission_depth"), 1 / (3.77 + 0.014), places=6)
    tc.assertIsNone(value(milk, "geometry_opacity"))
    text = dropped(stage)
    for fragment in ("cloud medium", "does not transmit", "exterior medium"):
        tc.assertIn(fragment, text)
    # A dielectric with only an exterior medium (sigma_t 1, 0.4, 0.6) and the
    # light 10 units from its centre: reflection loses exp(-10 sigma_t), each
    # crossing exp(-5 sigma_t); there is no interior medium.
    gem = surface(stage, "/Scene/Shapes/sphere_5")
    tc.assertIsNone(value(gem, "transmission_depth"))
    tc.assertVecClose(value(gem, "specular_color"),
                      (math.exp(-10), math.exp(-4), math.exp(-6)))
    tc.assertVecClose(value(gem, "transmission_color"),
                      (math.exp(-5), math.exp(-2), math.exp(-3)))
    tc.assertAlmostEqual(value(gem, "specular_ior"), 1.5, places=6)
    tc.assertIn("exterior medium of a dielectric", "\n".join(note(stage)["approximated"]))


def bound_material(stage, prim_path):
    prim = UsdShade.MaterialBindingAPI(stage.GetPrimAtPath(prim_path))
    return prim.ComputeBoundMaterial()[0]


def displacement_shader(material):
    """The shader on outputs:mtlx:displacement, or None."""
    out = material.GetDisplacementOutput("mtlx")
    if not out or not out.HasConnectedSource():
        return None
    return UsdShade.Shader(out.GetConnectedSource()[0].GetPrim())


def upstream(shader, name):
    shader_input = shader.GetInput(name)
    if not shader_input or not shader_input.HasConnectedSource():
        return None
    return UsdShade.Shader(shader_input.GetConnectedSource()[0].GetPrim())


def edge_length(stage, prim_path):
    attr = stage.GetPrimAtPath(prim_path).GetAttribute("pbrt:edgeLength")
    return attr.Get() if attr and attr.HasAuthoredValue() else None


def check_displacement_plane(tc, stage):
    shapes = "/Scene/Shapes/"
    # One variant of the shared material per displacement texture and
    # direction; the plain shape keeps the material itself.
    expected = {
        "quad": "clay_Displaced_bumps",
        "quad_1": "clay_Displaced_height",
        "quad_2": "clay",
        "quad_3": "clay_Displaced_bumps_Reversed",
        "quad_4": "clay_Displaced_bumps",
        "quad_5": "rough_Displaced_bumps",
    }
    for shape, material in expected.items():
        tc.assertEqual(bound_material(stage, shapes + shape).GetPath(),
                       "/Scene/Materials/" + material, shape)
        mesh = UsdGeom.Mesh(stage.GetPrimAtPath(shapes + shape))
        # pbrt splits the polygons without smoothing: a polygon mesh.
        tc.assertEqual(mesh.GetSubdivisionSchemeAttr().Get(), "none", shape)
    tc.assertIsNone(displacement_shader(bound_material(stage, shapes + "quad_2")))

    # The checkerboard height (0 and 0.1) along the normal, scale 1.
    bumps = displacement_shader(bound_material(stage, shapes + "quad"))
    tc.assertEqual(bumps.GetIdAttr().Get(), "ND_displacement_float")
    tc.assertEqual(value(bumps, "scale"), 1)
    checker = upstream(bumps, "displacement")
    tc.assertEqual(checker.GetIdAttr().Get(), "ND_mix_float")
    tc.assertVecClose(sorted((value(checker, "bg"), value(checker, "fg"))), (0, 0.1))
    cell = upstream(upstream(upstream(checker, "mix"), "in1"), "in1")
    uv = upstream(cell, "in")
    tc.assertVecClose(value(uv, "in2"), (4, 4))
    # The image height: its luminance times the texture's scale 0.2.
    height = upstream(displacement_shader(bound_material(stage, shapes + "quad_1")),
                      "displacement")
    tc.assertEqual(height.GetIdAttr().Get(), "ND_multiply_float")
    tc.assertAlmostEqual(value(height, "in2"), 0.2, places=6)
    ids = node_ids(bound_material(stage, shapes + "quad_1").GetPrim())
    tc.assertIn("ND_image_color3", ids)
    # ReverseOrientation flips the authored normal; pbrt displaces before it.
    reversed_shader = displacement_shader(bound_material(stage, shapes + "quad_3"))
    tc.assertEqual(value(reversed_shader, "scale"), -1)
    # A material bump and a shape displacement both apply.
    rough = bound_material(stage, shapes + "quad_5")
    tc.assertEqual(upstream(surface(stage, shapes + "quad_5"), "geometry_normal").GetIdAttr().Get(),
                   "ND_bump_vector3")
    tc.assertIsNotNone(displacement_shader(rough))

    # pbrt's edgelength, default 1, on displaced meshes only.
    for shape, length in (("quad", 0.05), ("quad_1", 1), ("quad_3", 0.05), ("quad_4", 0.1),
                          ("quad_5", 0.05)):
        tc.assertAlmostEqual(edge_length(stage, shapes + shape), length, places=6)
    tc.assertIsNone(edge_length(stage, shapes + "quad_2"))
    tc.assertNotIn("dropped", note(stage))
    tc.assertIn("renderer chooses the tessellation", "\n".join(note(stage)["approximated"]))


def check_displacement_other_shapes(tc, stage):
    loop = UsdGeom.Mesh(stage.GetPrimAtPath("/Scene/Shapes/loopsubdiv"))
    tc.assertEqual(loop.GetSubdivisionSchemeAttr().Get(), "loop")
    tri = UsdGeom.Mesh(stage.GetPrimAtPath("/Scene/Shapes/trianglemesh"))
    tc.assertEqual(tri.GetSubdivisionSchemeAttr().Get(), "none")
    for prim in (loop.GetPrim(), tri.GetPrim()):
        tc.assertIsNone(edge_length(stage, prim.GetPath()))
        tc.assertIsNone(displacement_shader(bound_material(stage, prim.GetPath())))
    tc.assertEqual(dropped(stage).count("displaces only plymesh"), 3)


def max_depth_hint(stage):
    attribute = stage.GetPrimAtPath("/Scene/Render/Settings").GetAttribute("prism:paths:maxDepth")
    return attribute.Get() if attribute.HasAuthoredValue() else None


def check_integrator_maxdepth(tc, stage):
    tc.assertEqual(max_depth_hint(stage), 4)
    tc.assertEqual(note(stage)["maxDepth"], 4)
    tc.assertEqual(stage.GetPrimAtPath("/Scene/Render/Settings").GetAttribute(
        "prism:paths:maxDepth").GetTypeName(), "int")


def check_integrator_default(tc, stage):
    tc.assertEqual(max_depth_hint(stage), 6)


def check_integrator_default_depth(tc, stage):
    tc.assertEqual(max_depth_hint(stage), 6)


def check_integrator_no_depth(tc, stage):
    tc.assertIsNone(max_depth_hint(stage))
    tc.assertNotIn("maxDepth", note(stage))


SCENES_CHECKS = {name[len("check_"):]: fn for name, fn in globals().items()
                 if name.startswith("check_")}


class RegressionTest(t.StageTestCase):
    scenes = []

    def test_scenes(self):
        for name in self.scenes:
            with self.subTest(scene=name):
                path = scene_path(name)
                tests = TESTS.replace("\\", "/")
                text = t.flattened_usda(path).replace(tests, "<TESTS>")
                self.assertGoldenText(text, os.path.join(GOLDENS, name + ".usda"))
                code, out, err = t.run_usdchecker(path)
                self.assertEqual(code, 0, out + err)
                check = SCENES_CHECKS.get(name)
                self.assertIsNotNone(check, "no targeted checks for " + name)
                check(self, t.open_stage(path))


def main():
    names = sys.argv[1:] or sorted(f[:-len(".pbrt")] for f in os.listdir(SCENES)
                                   if f.endswith(".pbrt"))
    RegressionTest.scenes = names
    suite = unittest.defaultTestLoader.loadTestsFromTestCase(RegressionTest)
    result = unittest.TextTestRunner(verbosity=2).run(suite)
    sys.exit(0 if result.wasSuccessful() else 1)


if __name__ == "__main__":
    main()
