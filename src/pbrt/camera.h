// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// pbrt's perspective camera and film as the numbers a UsdGeomCamera and a
// UsdRenderSettings take. No OpenUSD here.

#ifndef USD_PBRT_CAMERA_H
#define USD_PBRT_CAMERA_H

#include <string>
#include <vector>

#include "pbrt/geometry.h"
#include "pbrt/scene.h"
#include "usd_scene_import/io/math.h"

namespace usd_pbrt {

// Camera values in USD's units: focal length and apertures in millimetres
// (tenths of a scene unit), distances in scene units.
struct UsdCameraValues {
  bool orthographic = false;
  double focal_length = 50;
  double horizontal_aperture = 36;
  double vertical_aperture = 20.25;
  double horizontal_offset = 0;  // aperture offsets, same unit as the apertures
  double vertical_offset = 0;
  double focus_distance = 0;  // 0: not authored
  double f_stop = 0;          // 0: no depth of field
  double near_clip = 0.01;
  double far_clip = 100000;
  // Width over height of the screen window; the image's aspect ratio is
  // xres / yres, and the two differ only with a custom frameaspectratio or
  // screenwindow.
  double window_aspect = 16.0 / 9.0;
  // pbrt's imaging ratio, (shutterclose - shutteropen) * iso / 100, as stops
  // for UsdGeomCamera `exposure` (0: the ratio is 1, nothing to author).
  double exposure_stops = 0;
  // pbrt's shutteropen and shutterclose (defaults 0 and 1; swapped when
  // reversed, as pbrt does). Authored only for a scene with motion.
  double shutter_open = 0;
  double shutter_close = 1;
};

struct FilmValues {
  int xres = 1280;
  int yres = 720;
  // The pixels pbrt renders (pixelbounds, or cropwindow rounded up to whole
  // pixels as pbrt does) as UsdRenderSettings dataWindowNDC: xmin, ymin,
  // xmax, ymax with y up. Only set when it is smaller than the image.
  bool has_data_window = false;
  double data_window[4] = {0, 0, 1, 1};
};

// Resolution of the Film (pbrt's defaults: 1280 x 720) and its cropwindow or
// pixelbounds. Reports film options that are not carried over.
FilmValues ConvertFilm(const SceneDescription& scene, GeometryReport* report);

// A lens system in pbrt's lensfile format: one interface per row (curvature
// radius, distance to the next interface, index of refraction behind it,
// aperture diameter, all lengths in millimetres; radius 0 is the aperture stop
// and an index of 0 is air), from the scene side to the film.
struct LensSystem {
  struct Interface {
    double radius, separation, n, half_aperture;  // n: 1 for air; the stop's aperture as used
  };
  std::vector<Interface> interfaces;  // scene side first
  double focal_length = 0;    // paraxial effective focal length (mm)
  double film_distance = 0;   // from the rear interface to the film, focused (mm)
  double image_distance = 0;  // from the rear principal plane to the film (mm)
  double entrance_pupil = 0;  // diameter of the axial bundle at the front interface (mm)
  double marginal_slope = 0;  // image-side angle of the axial bundle's edge (radians)
};

// Paraxial analysis of a lens system in the lensfile format, focused at
// `focus_distance` (scene units of a metre, measured from the film, as pbrt
// does) with an aperture stop of `aperture_diameter` mm (clamped to the
// stop's own diameter, as pbrt does). Returns false (and says why, never
// quoting the file) for a file that is not such a table or a system that does
// not converge light.
bool AnalyseLens(const std::string& text, double focus_distance, double aperture_diameter, LensSystem* out,
                 std::string* error);

// How much light pbrt's realistic camera passes relative to a perspective
// camera with the same film, averaged over a film of `film_width` x
// `film_height` mm: pbrt weights a ray from the film cos^4(theta) * area /
// film distance^2, over the part of the rear interface's aperture whose rays
// pass every interface. Traced through the spherical interfaces on a fixed
// grid of film points and aperture points, so vignetting is included.
double LensImagingRatio(const LensSystem& lens, double film_width, double film_height);

// The perspective, orthographic or realistic camera. Returns false (and
// reports why) for the other pbrt camera types (spherical).
//
// A realistic camera becomes a perspective camera with the same placement
// (pbrt reads a scene unit as a metre): the field of view is that of its
// lensfile (AnalyseLens of `lens_text`, the file's contents; null when it
// cannot be read), its image distance over a film of the Film's `diagonal`
// (default 35 mm) at the image's aspect ratio; `focusdistance` (default 10)
// is the focus distance, the entrance pupil the lens diameter (fStop), and
// LensImagingRatio, the lens system's average light loss, is added to the
// exposure. Without a usable lens file the field of view is pbrt's default 90
// degrees across the shorter axis, `aperturediameter` (default 1 mm) is the
// lens diameter and the exposure is not changed. A note says that the lens
// system is approximated.
bool ConvertCamera(const SceneDescription& scene, const FilmValues& film, GeometryReport* report,
                   UsdCameraValues* out, const std::string* lens_text = nullptr);

// The camera's transform relative to /Scene. pbrt cameras look down +z; USD
// cameras look down -z, so the local frame is worldFromCamera * scale(1, 1, -1).
// With `world_mirrored` (the stage root carries the handedness mirror) that is
// all: the root supplies the rest. Without it, a camera frame that would be
// mirrored (a left-handed pbrt scene) is made proper by also flipping x, which
// mirrors the image horizontally relative to pbrt.
usd_scene_import::Mat4 CameraLocalTransform(const usd_scene_import::Mat4& camera_from_world,
                                            bool world_mirrored);

// True when the scene needs the Z mirror at the root: pbrt is left-handed and
// its camera frame (proper, determinant > 0) would otherwise be mirrored.
bool SceneNeedsMirror(const SceneDescription& scene);

}  // namespace usd_pbrt

#endif  // USD_PBRT_CAMERA_H
