// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// The perspective camera, the film and the handedness conversion.

#include <cmath>
#include <string>
#include <vector>

#include "pbrt/camera.h"
#include "pbrt/parser.h"
#include "test_support.h"
#include "test_util.h"
#include "usd_scene_import/io/math.h"

using namespace usd_pbrt;
using namespace test_util;
using namespace usd_scene_import;

namespace {

struct Converted {
  bool ok = false;
  FilmValues film;
  UsdCameraValues camera;
  std::vector<Dropped> dropped;
  std::vector<Dropped> approximated;
};

Converted Convert(const std::string& prelude, const std::string* lens_text = nullptr) {
  Converted c;
  const SceneDescription scene = ParseOk(prelude + "\nWorldBegin\n");
  Problems problems;
  GeometryReport report{&problems, &c.dropped, &c.approximated};
  c.film = ConvertFilm(scene, &report);
  c.ok = ConvertCamera(scene, c.film, &report, &c.camera, lens_text);
  return c;
}

// A plano-convex lens (radius 50 mm, index 1.5) with a stop behind it: its
// effective focal length is radius / (index - 1) = 100 mm.
const char* kPlanoConvex =
    "# radius sep n aperture\n"
    "50 5 1.5 20\n"
    "0 95 0 20  # the stop, in air\n";

// pbrt-v4-scenes' wide.22mm.dat (a wide-angle lens scaled to 22 mm).
const char* kWide22 =
    "35.98738 1.21638 1.54 23.716\n11.69718 9.9957 1 17.996\n13.08714 5.12622 1.772 12.364\n"
    "-22.63294 1.76924 1.617 9.812\n71.05802 0.8184 1 9.152\n0 2.27766 0 8.756\n"
    "-9.58584 2.43254 1.617 8.184\n-11.28864 0.11506 1 9.152\n-166.7765 3.09606 1.713 10.648\n"
    "-7.5911 1.32682 1.805 11.44\n-16.7662 3.98068 1 12.276\n-7.70286 1.21638 1.617 13.42\n"
    "-11.97328 0 1 17.996\n";

Vec3 Apply4(const Mat4& m, const Vec3& p) { return TransformPoint(m, p); }

}  // namespace

TEST(TheFovSpansTheShorterImageAxis) {
  // 800 x 1000 is portrait: the horizontal axis is the shorter one.
  const Converted portrait = Convert(
      "Film \"rgb\" \"integer xresolution\" 800 \"integer yresolution\" 1000\n"
      "Camera \"perspective\" \"float fov\" 90");
  CHECK(portrait.ok);
  CHECK_NEAR(portrait.camera.horizontal_aperture, 36, 1e-9);
  CHECK_NEAR(portrait.camera.vertical_aperture, 45, 1e-9);
  CHECK_NEAR(portrait.camera.focal_length, 18, 1e-9);  // half width 18 / tan(45 degrees)

  const Converted landscape = Convert(
      "Film \"rgb\" \"integer xresolution\" 1280 \"integer yresolution\" 720\n"
      "Camera \"perspective\" \"float fov\" 90");
  CHECK_NEAR(landscape.camera.vertical_aperture, 20.25, 1e-9);
  CHECK_NEAR(landscape.camera.focal_length, 10.125, 1e-9);  // half height 10.125 / tan(45)

  // The vertical field of view of a landscape image is the fov itself.
  const Converted c = Convert(
      "Film \"rgb\" \"integer xresolution\" 1000 \"integer yresolution\" 500\n"
      "Camera \"perspective\" \"float fov\" 40");
  const double fov_y = 2 * std::atan(c.camera.vertical_aperture / 2 / c.camera.focal_length);
  CHECK_NEAR(fov_y * 180 / kPi, 40, 1e-9);
}

TEST(TheDefaultsArePbrtsDefaults) {
  const Converted c = Convert("");  // no Film, no Camera
  CHECK(c.ok);
  CHECK_EQ(c.film.xres, 1280);
  CHECK_EQ(c.film.yres, 720);
  CHECK_NEAR(c.camera.vertical_aperture, 20.25, 1e-9);
  CHECK_NEAR(c.camera.focal_length, 10.125, 1e-9);  // fov 90
  CHECK_NEAR(c.camera.f_stop, 0, 0);
  CHECK_NEAR(c.camera.focus_distance, 0, 0);
  CHECK_NEAR(c.camera.window_aspect, 16.0 / 9.0, 1e-9);
}

TEST(FrameAspectRatioAndScreenWindowShapeTheView) {
  // A frameaspectratio different from the image's changes the window, not the
  // fov axis (the shorter window axis keeps the fov).
  const Converted frame = Convert(
      "Film \"rgb\" \"integer xresolution\" 100 \"integer yresolution\" 100\n"
      "Camera \"perspective\" \"float fov\" 90 \"float frameaspectratio\" 2");
  CHECK_NEAR(frame.camera.window_aspect, 2, 1e-9);
  CHECK_NEAR(frame.camera.vertical_aperture, 18, 1e-9);
  CHECK_NEAR(frame.camera.focal_length, 9, 1e-9);

  // A screen window [0, 2] x [-1, 1] on a 2:1 film: the window is 2 x 2 wide
  // as the default would be 4 x 2, centred one unit to the right.
  const Converted window = Convert(
      "Film \"rgb\" \"integer xresolution\" 200 \"integer yresolution\" 100\n"
      "Camera \"perspective\" \"float fov\" 90 \"float screenwindow\" [ 0 2 -1 1 ]");
  CHECK_NEAR(window.camera.window_aspect, 1, 1e-9);
  CHECK_NEAR(window.camera.horizontal_aperture, 36, 1e-9);
  CHECK_NEAR(window.camera.vertical_aperture, 36, 1e-9);
  CHECK_NEAR(window.camera.focal_length, 18, 1e-9);
  CHECK_NEAR(window.camera.horizontal_offset, 18, 1e-9);  // half the aperture to the right
  CHECK_NEAR(window.camera.vertical_offset, 0, 1e-9);

  // A bad window is ignored and recorded.
  const Converted bad = Convert("Camera \"perspective\" \"float screenwindow\" [ 1 0 -1 1 ]");
  CHECK_NEAR(bad.camera.horizontal_offset, 0, 0);
  CHECK_EQ(bad.dropped.size(), size_t(1));
}

TEST(TheLensBecomesAnFStopAndAFocusDistance) {
  const Converted c = Convert(
      "Camera \"perspective\" \"float fov\" 90 \"float lensradius\" 0.05 "
      "\"float focaldistance\" 7");
  // Focal length 10.125, lens diameter 0.1 scene units = 1 in USD's tenths.
  CHECK_NEAR(c.camera.f_stop, 10.125 / 1.0, 1e-9);
  CHECK_NEAR(c.camera.focus_distance, 7, 0);
  // No lens radius: no depth of field, and the focus distance only when given.
  const Converted pinhole = Convert("Camera \"perspective\"");
  CHECK_NEAR(pinhole.camera.f_stop, 0, 0);
  CHECK_NEAR(pinhole.camera.focus_distance, 0, 0);
  CHECK_NEAR(Convert("Camera \"perspective\" \"float focaldistance\" 4").camera.focus_distance, 4, 0);
}

TEST(AnInvalidFovFallsBackTo90) {
  const Converted c = Convert("Camera \"perspective\" \"float fov\" 200");
  CHECK(c.ok);
  CHECK_NEAR(c.camera.focal_length, 10.125, 1e-9);
  CHECK_EQ(c.dropped.size(), size_t(1));
}

TEST(AnOrthographicCameraSeesItsScreenWindow) {
  // 1280 x 720 film: the default window is [-16/9, 16/9] x [-1, 1] scene units.
  const Converted c = Convert("Camera \"orthographic\"");
  CHECK(c.ok);
  CHECK(c.camera.orthographic);
  CHECK_NEAR(c.camera.horizontal_aperture, 10 * 2 * 1280.0 / 720.0, 1e-9);
  CHECK_NEAR(c.camera.vertical_aperture, 20, 1e-9);
  CHECK_NEAR(c.camera.horizontal_offset, 0, 0);
  CHECK(c.dropped.empty());
  // A screen window off centre: apertures 10 x its size, offsets 10 x its centre.
  const Converted w = Convert(
      "Camera \"orthographic\" \"float screenwindow\" [ 0 4 -1 2 ] \"float lensradius\" 0.1");
  CHECK_NEAR(w.camera.horizontal_aperture, 40, 1e-9);
  CHECK_NEAR(w.camera.vertical_aperture, 30, 1e-9);
  CHECK_NEAR(w.camera.horizontal_offset, 20, 1e-9);
  CHECK_NEAR(w.camera.vertical_offset, 5, 1e-9);
  CHECK_NEAR(w.camera.f_stop, 0, 0);
  CHECK_EQ(w.dropped.size(), size_t(1));  // the lens
}

TEST(TheShutterIsKeptAndReversedTimesAreSwapped) {
  const Converted c = Convert("Camera \"perspective\" \"float shutteropen\" 0.5 "
                              "\"float shutterclose\" 0.25");
  CHECK_NEAR(c.camera.shutter_open, 0.25, 0);
  CHECK_NEAR(c.camera.shutter_close, 0.5, 0);
  CHECK_NEAR(c.camera.exposure_stops, std::log2(0.25), 1e-12);
  const Converted d = Convert("Camera \"perspective\"");
  CHECK_NEAR(d.camera.shutter_open, 0, 0);
  CHECK_NEAR(d.camera.shutter_close, 1, 0);
}

TEST(LensAnalysisIsParaxial) {
  LensSystem lens;
  std::string error;
  // Plano-convex, f = 100 mm; its flat back is the stop, 5 mm behind the
  // curved front, so the rear principal plane is 5 / 1.5 mm in front of the
  // last interface (the rear focal point is f - 5 / 1.5 behind it) and the
  // front one is at the front interface.
  CHECK(AnalyseLens(kPlanoConvex, 10, 5, &lens, &error));
  CHECK_NEAR(lens.focal_length, 100, 1e-9);
  // Focused at 10 m from the film: object and film are conjugate through the
  // principal planes.
  const double object = 10000 - 5 - lens.film_distance;
  const double image = lens.film_distance + 5 / 1.5;
  CHECK_NEAR(1 / object + 1 / image, 1 / 100.0, 1e-12);
  CHECK_NEAR(lens.image_distance, image, 1e-9);
  // The 5 mm stop (narrower than its 20 mm mount) is the last interface: the
  // axial bundle leaves its edge for the axial film point.
  CHECK_NEAR(lens.marginal_slope, 2.5 / lens.film_distance, 1e-9);
  // An aperture wider than the stop is clamped to it, as in pbrt (and the
  // front interface's rim, as wide, then limits the bundle).
  LensSystem wide, widest;
  CHECK(AnalyseLens(kPlanoConvex, 10, 20, &wide, &error));
  CHECK(AnalyseLens(kPlanoConvex, 10, 50, &widest, &error));
  CHECK_NEAR(widest.marginal_slope, wide.marginal_slope, 1e-15);
  CHECK(wide.marginal_slope < 10 / wide.film_distance);
  // Entrance pupil: the stop seen through the front surface, slightly larger.
  CHECK(lens.entrance_pupil > 5 && lens.entrance_pupil < 5.2);

  CHECK(AnalyseLens(kWide22, 40, 8.7, &lens, &error));
  CHECK(std::fabs(lens.focal_length - 22) < 0.5);
  CHECK(lens.film_distance > 0 && lens.film_distance < 40);
  CHECK(lens.marginal_slope > 0.1 && lens.marginal_slope < 0.3);

  // Not a table of interfaces: three numbers, a word, a diverging lens,
  // glass at the film. The reasons never quote the file.
  CHECK(!AnalyseLens("50 5 1.5\n", 10, 1, &lens, &error));
  CHECK(!AnalyseLens("50 5 1.5 secret\n", 10, 1, &lens, &error));
  CHECK(error.find("secret") == std::string::npos);
  CHECK(!AnalyseLens("-50 5 1.5 20\n0 95 0 20\n", 10, 1, &lens, &error));
  CHECK(!AnalyseLens("50 5 1.5 20\n", 10, 1, &lens, &error));
  CHECK(!AnalyseLens("", 10, 1, &lens, &error));
}

TEST(LensImagingRatioIsPbrtsRayWeight) {
  // pbrt weights a ray cos^4(theta) * area / film distance^2 over the
  // aperture whose rays pass the lens: on the axis of a slow lens that is
  // pi u^2, u the image-side angle of the axial bundle.
  LensSystem lens;
  std::string error;
  CHECK(AnalyseLens(kPlanoConvex, 10, 2, &lens, &error));
  const double axial = usd_scene_import::kPi * lens.marginal_slope * lens.marginal_slope;
  const double small = LensImagingRatio(lens, 0.01, 0.01);
  CHECK(std::fabs(small / axial - 1) < 0.01);
  // Half the aperture diameter: a quarter of the light.
  LensSystem half;
  CHECK(AnalyseLens(kPlanoConvex, 10, 1, &half, &error));
  CHECK(std::fabs(LensImagingRatio(half, 0.01, 0.01) / small - 0.25) < 0.01);
  // Away from the axis the light falls off: the image's average is lower.
  CHECK(LensImagingRatio(lens, 36, 24) < small);
  // pbrt-v4-scenes' San Miguel courtyard: wide.22mm at 40 m, 8.7 mm, a 35 mm
  // diagonal at 16:11 (about four stops darker than a perspective camera).
  CHECK(AnalyseLens(kWide22, 40, 8.7, &lens, &error));
  const double a = 16.0 / 11.0, width = 35 * a / std::sqrt(1 + a * a);
  const double stops = std::log2(LensImagingRatio(lens, width, width / a));
  CHECK(stops > -4.2 && stops < -3.7);
}

TEST(RealisticCameraIsAnApproximatePerspectiveCamera) {
  const std::string text = kPlanoConvex;
  LensSystem lens;
  std::string error;
  CHECK(AnalyseLens(text, 10, 5, &lens, &error));
  // 1280 x 720 on pbrt's default 35 mm diagonal: a film 35 * a / sqrt(1 + a^2)
  // mm wide (a = 16 / 9).
  const Converted c = Convert(
      "Film \"rgb\" \"integer xresolution\" 1280 \"integer yresolution\" 720\n"
      "Camera \"realistic\" \"string lensfile\" \"lens.dat\" \"float aperturediameter\" 5",
      &text);
  CHECK(c.ok);
  CHECK(!c.camera.orthographic);
  const double a = 1280.0 / 720.0;
  const double width = 35 * a / std::sqrt(1 + a * a);
  CHECK_NEAR(c.camera.horizontal_aperture, 36, 1e-9);
  CHECK_NEAR(c.camera.vertical_aperture, 36 / a, 1e-9);
  CHECK_NEAR(c.camera.focal_length, 36 * lens.image_distance / width, 1e-9);
  CHECK_NEAR(c.camera.focus_distance, 10, 1e-12);
  // The entrance pupil is the lens diameter, in tenths of a metre.
  CHECK_NEAR(c.camera.f_stop, c.camera.focal_length / (lens.entrance_pupil * 0.01), 1e-9);
  // The lens system's light loss is the exposure.
  CHECK_NEAR(c.camera.exposure_stops, std::log2(LensImagingRatio(lens, width, width / a)), 1e-9);
  CHECK(c.camera.exposure_stops < -5);
  CHECK_EQ(c.dropped.size(), size_t(0));
  CHECK_EQ(c.approximated.size(), size_t(1));

  // Film diagonal, focus distance and the film's ISO, which adds to the lens.
  const Converted d = Convert(
      "Film \"rgb\" \"integer xresolution\" 1000 \"integer yresolution\" 1000 \"float diagonal\" 50 "
      "\"float iso\" 400\n"
      "Camera \"realistic\" \"string lensfile\" \"lens.dat\" \"float focusdistance\" 2",
      &text);
  CHECK(AnalyseLens(text, 2, 1, &lens, &error));  // default aperture 1 mm
  const double side = 50 / std::sqrt(2.0);
  CHECK_NEAR(d.camera.focal_length, 36 * lens.image_distance / side, 1e-9);
  CHECK_NEAR(d.camera.focus_distance, 2, 1e-12);
  CHECK_NEAR(d.camera.exposure_stops, 2 + std::log2(LensImagingRatio(lens, side, side)), 1e-9);
}

TEST(RealisticCameraWithoutItsLensHasPbrtsDefaultFov) {
  // Unreadable or unusable lens file: 90 degrees across the shorter axis.
  const std::string bad = "1 2 3\n";
  for (const std::string* lens : {static_cast<const std::string*>(nullptr), &bad}) {
    const Converted c = Convert(
        "Film \"rgb\" \"integer xresolution\" 1280 \"integer yresolution\" 720\n"
        "Camera \"realistic\" \"string lensfile\" \"lens.dat\"",
        lens);
    CHECK(c.ok);
    CHECK_NEAR(c.camera.focal_length, 10.125, 1e-9);
    CHECK_NEAR(c.camera.exposure_stops, 0, 1e-12);  // no lens: no light loss
    CHECK_EQ(c.approximated.size(), size_t(1));
  }
  const Converted portrait = Convert(
      "Film \"rgb\" \"integer xresolution\" 800 \"integer yresolution\" 1000\n"
      "Camera \"realistic\"");
  CHECK(portrait.ok);
  CHECK_NEAR(portrait.camera.focal_length, 18, 1e-9);
}

TEST(OtherCameraTypesAreDropped) {
  for (const char* type : {"spherical", "madeup"}) {
    const Converted c = Convert(std::string("Camera \"") + type + "\"");
    CHECK(!c.ok);
    CHECK_EQ(c.dropped.size(), size_t(1));
  }
}

TEST(FilmResolutionAndUnusedOptions) {
  const Converted c = Convert(
      "Film \"rgb\" \"integer xresolution\" 640 \"integer yresolution\" 480 "
      "\"float cropwindow\" [ 0 0.5 0 0.5 ]");
  CHECK_EQ(c.film.xres, 640);
  CHECK_EQ(c.film.yres, 480);
  // The cropwindow is the data window: the top left quarter (raster y down),
  // x 0 to 0.5 and y 0.5 to 1 with y up.
  CHECK(c.film.has_data_window);
  CHECK_NEAR(c.film.data_window[0], 0, 1e-12);
  CHECK_NEAR(c.film.data_window[1], 0.5, 1e-12);
  CHECK_NEAR(c.film.data_window[2], 0.5, 1e-12);
  CHECK_NEAR(c.film.data_window[3], 1, 1e-12);
  CHECK_EQ(c.dropped.size(), size_t(0));
  const Converted full = Convert("Film \"rgb\" \"float cropwindow\" [ 0 1 0 1 ]");
  CHECK(!full.film.has_data_window);
  const Converted bad = Convert("Film \"rgb\" \"integer xresolution\" 0");
  CHECK_EQ(bad.film.xres, 1280);
  CHECK_EQ(bad.dropped.size(), size_t(1));
}

TEST(ALeftHandedCameraGetsOneMirrorOfZ) {
  Mat4 proper;
  CHECK(PbrtLookAt({0, 0, -5}, {0, 0, 0}, {0, 1, 0}, &proper));
  const SceneDescription scene =
      ParseOk("LookAt 0 0 -5  0 0 0  0 1 0\nCamera \"perspective\"\nWorldBegin\n");
  CHECK(SceneNeedsMirror(scene));
  // A camera transform that already flips handedness needs no mirror.
  const SceneDescription flipped = ParseOk(
      "Scale 1 1 -1\nLookAt 0 0 -5  0 0 0  0 1 0\nCamera \"perspective\"\nWorldBegin\n");
  CHECK(!SceneNeedsMirror(flipped));
  // pbrt's default camera (identity) is a proper frame too.
  CHECK(SceneNeedsMirror(ParseOk("WorldBegin\n")));
}

TEST(TheConvertedCameraSeesTheImagePbrtRenders) {
  // Project points through pbrt's camera (looks down +z) and through the USD
  // camera (looks down -z) on the converted scene: the image coordinates
  // must be equal, so the image is not mirrored.
  Mat4 look;
  CHECK(PbrtLookAt({1, 2, -5}, {0, 0.5, 0}, {0, 1, 0}, &look));
  const Mat4 cameras[] = {look, Mat4Multiply(ScaleMatrix(1, 1, -1), look)};
  const Vec3 points[] = {{0.3, 0.1, 0.2}, {-0.4, 0.9, 0.5}, {0.0, -0.2, -0.6}, {2, 1, 1}};
  for (const Mat4& camera_from_world : cameras) {
    const bool mirror = PbrtHandedness(camera_from_world).mirror;
    const Mat4 root = mirror ? ScaleMatrix(1, 1, -1) : Mat4Identity();
    const Mat4 local = CameraLocalTransform(camera_from_world, true);
    const Mat4 camera_to_world = Mat4Multiply(root, local);
    CHECK_NEAR(Mat3Determinant(camera_to_world), 1, 1e-9);  // a proper camera
    Mat4 view;
    CHECK(Mat4Invert(camera_to_world, &view));
    for (const Vec3& p : points) {
      const Vec3 q = Apply4(camera_from_world, p);
      const Vec3 v = Apply4(view, Apply4(root, p));
      CHECK_NEAR(v[0] / -v[2], q[0] / q[2], 1e-9);
      CHECK_NEAR(v[1] / -v[2], q[1] / q[2], 1e-9);
    }
  }
}

TEST(WithoutTheConversionALeftHandedSceneIsMirroredButTheCameraIsProper) {
  Mat4 look;
  CHECK(PbrtLookAt({1, 2, -5}, {0, 0.5, 0}, {0, 1, 0}, &look));
  const Mat4 local = CameraLocalTransform(look, false);
  CHECK_NEAR(Mat3Determinant(local), 1, 1e-9);
  Mat4 view;
  CHECK(Mat4Invert(local, &view));
  const Vec3 p{0.3, 0.1, 0.2};
  const Vec3 q = Apply4(look, p);
  const Vec3 v = Apply4(view, p);
  CHECK_NEAR(v[0] / -v[2], -q[0] / q[2], 1e-9);  // mirrored horizontally
  CHECK_NEAR(v[1] / -v[2], q[1] / q[2], 1e-9);
}

TEST(ShutterAndIsoGiveTheImagingRatioAsStops) {
  CHECK_NEAR(Convert("Camera \"perspective\"").camera.exposure_stops, 0, 0);
  // ratio = (close - open) * iso / 100
  CHECK_NEAR(Convert("Film \"rgb\" \"float iso\" 400\nCamera \"perspective\"").camera.exposure_stops, 2,
             1e-12);
  CHECK_NEAR(Convert("Camera \"perspective\" \"float shutteropen\" 0.25 \"float shutterclose\" 0.75")
                 .camera.exposure_stops,
             -1, 1e-12);
  // Unusable values keep the default ratio.
  CHECK_NEAR(Convert("Film \"rgb\" \"float iso\" -5\nCamera \"perspective\"").camera.exposure_stops, 0, 0);
  CHECK_NEAR(Convert("Camera \"perspective\" \"float shutterclose\" -1").camera.exposure_stops, 0, 0);
}

TEST(AFilmSensorOtherThanCie1931IsReported) {
  const Converted c =
      Convert("Film \"rgb\" \"string sensor\" \"canon_eos_100d\" \"float whitebalance\" 5000");
  CHECK_EQ(c.dropped.size(), size_t(2));
}

int main() { return RUN_ALL_TESTS(); }
