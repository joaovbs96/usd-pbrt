// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0

#include "pbrt/camera.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <utility>
#include <vector>

#include "usd_scene_import/io/math.h"
#include "usd_scene_import/io/number.h"

namespace usd_pbrt {

namespace {

constexpr double kFilmWidth = 36.0;  // USD horizontal aperture used for every camera
constexpr int kMaxResolution = 1 << 16;

// Stops with two decimals, for notes.
std::string FormatStops(double stops) {
  char text[32];
  std::snprintf(text, sizeof text, "%.2f", stops);
  return text;
}

// The numbers of a pbrt float file: whitespace-separated, '#' starts a
// comment that runs to the end of the line. False at the first token that is
// not a number.
bool ReadFloats(const std::string& text, std::vector<double>* values) {
  size_t i = 0;
  const size_t n = text.size();
  while (i < n) {
    const char c = text[i];
    if (c == '#') {
      while (i < n && text[i] != '\n' && text[i] != '\r') ++i;
    } else if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v') {
      ++i;
    } else {
      size_t end = i;
      while (end < n && !std::isspace(static_cast<unsigned char>(text[end])) && text[end] != '#') ++end;
      const std::string token = text.substr(i, end - i);
      double v = 0;
      size_t used = 0;
      if (!usd_scene_import::ParseCNumber(token, &v, &used) || used != token.size() ||
          !std::isfinite(v))
        return false;
      values->push_back(v);
      i = end;
    }
  }
  return true;
}

// pbrt's realistic camera as a perspective camera; see ConvertCamera. Adds
// the lens system's light loss, in stops, to `exposure_stops`.
UsdCameraValues RealisticCamera(const CameraDef& camera, const FilmValues& film, const SceneDescription& scene,
                                GeometryReport* report, const std::string* lens_text, double* exposure_stops) {
  const ParamList& p = camera.params;
  const double aspect = static_cast<double>(film.xres) / film.yres;
  UsdCameraValues v;
  v.window_aspect = aspect;
  v.horizontal_aperture = kFilmWidth;
  v.vertical_aperture = kFilmWidth / aspect;
  double focus = p.Float("focusdistance", 10);
  if (!(focus > 0) || !std::isfinite(focus)) {
    if (report) report->Drop(camera.line, "a camera focusdistance that is not positive is replaced by 10");
    focus = 10;
  }
  double aperture = p.Float("aperturediameter", 1);
  if (!(aperture > 0) || !std::isfinite(aperture)) {
    if (report) report->Drop(camera.line, "a camera aperturediameter that is not positive is replaced by 1");
    aperture = 1;
  }
  LensSystem lens;
  std::string error;
  const std::string lens_file = p.String("lensfile", "");
  bool have_lens = false;
  if (lens_file.empty()) {
    error = "the camera has no lensfile";
  } else if (!lens_text) {
    error = "its lensfile cannot be read";
  } else if (AnalyseLens(*lens_text, focus, aperture, &lens, &error)) {
    have_lens = true;
  } else {
    error = "its lensfile " + error;
  }
  v.focus_distance = focus;
  double ratio = 1;
  if (have_lens) {
    double diagonal = scene.film.params.Float("diagonal", 35);
    if (!(diagonal > 0) || !std::isfinite(diagonal)) {
      if (report) report->Drop(scene.film.line, "a film diagonal that is not positive is replaced by 35");
      diagonal = 35;
    }
    const double width = diagonal * aspect / std::sqrt(1 + aspect * aspect);
    // The rear principal plane is the rear nodal point (air on both sides):
    // the field of view is the film seen from there.
    v.focal_length = kFilmWidth * lens.image_distance / width;
    // USD's lens diameter, focal length / fStop, is in tenths of a scene unit.
    v.f_stop = v.focal_length / (lens.entrance_pupil * 0.01);
    ratio = LensImagingRatio(lens, width, width / aspect);
    if (ratio > 0 && std::isfinite(ratio)) *exposure_stops += std::log2(ratio);
  } else {
    // pbrt's default field of view: 90 degrees across the shorter image axis.
    v.focal_length = aspect >= 1 ? kFilmWidth / (2 * aspect) : kFilmWidth / 2;
    v.f_stop = v.focal_length / (aperture * 0.01);
  }
  if (report) {
    if (have_lens) {
      report->Note(camera.line,
                   "the realistic camera's lens system is approximated by a perspective camera with its "
                   "focal length, focus distance and entrance pupil; its light loss is an exposure of " +
                       FormatStops(std::log2(ratio)) +
                       " stops, the image's average (no falloff or vignetting across the image)");
    } else {
      report->Note(camera.line, "the realistic camera's lens system is approximated by a perspective "
                                "camera with pbrt's default field of view, because " + error);
    }
    if (p.FindAny("aperture"))
      report->Drop(camera.line, "a realistic camera's aperture shape is not carried over; the aperture "
                                "is round");
  }
  return v;
}

}  // namespace

bool AnalyseLens(const std::string& text, double focus_distance, double aperture_diameter, LensSystem* out,
                 std::string* error) {
  std::vector<double> values;
  if (!ReadFloats(text, &values)) {
    if (error) *error = "is not a table of numbers";
    return false;
  }
  if (values.empty() || values.size() % 4 != 0) {
    if (error) *error = "is not a table of four numbers per lens interface";
    return false;
  }
  using Interface = LensSystem::Interface;
  std::vector<Interface> lens;
  for (size_t i = 0; i < values.size(); i += 4) {
    Interface s{values[i], values[i + 1], values[i + 2] == 0 ? 1 : values[i + 2], values[i + 3] / 2};
    if (!(s.n > 0)) {
      if (error) *error = "has an index of refraction that is not positive";
      return false;
    }
    if (!(s.half_aperture > 0)) {
      if (error) *error = "has an aperture that is not positive";
      return false;
    }
    if (s.radius == 0) s.half_aperture = std::min(s.half_aperture, aperture_diameter / 2);
    lens.push_back(s);
  }
  if (lens.back().n != 1) {
    if (error) *error = "does not end in air";
    return false;
  }
  // Paraxial rays in reduced coordinates (height, index * angle). A ray at
  // interface i is refracted by it, then carried to interface i + 1; the last
  // separation is the film distance, not part of the lens.
  struct Ray {
    double y, nu;
  };
  auto refract = [&](size_t i, double n_before, Ray r) {
    if (lens[i].radius != 0) r.nu -= (lens[i].n - n_before) / lens[i].radius * r.y;
    return r;
  };
  auto carry = [&](size_t i, Ray r) {
    r.y += lens[i].separation / lens[i].n * r.nu;
    return r;
  };
  const size_t count = lens.size();
  double length = 0;  // front interface to rear interface
  for (size_t i = 0; i + 1 < count; ++i) length += lens[i].separation;
  // System matrix columns: the images of (1, 0) and (0, 1).
  Ray a{1, 0}, b{0, 1};
  for (size_t i = 0; i < count; ++i) {
    const double n_before = i == 0 ? 1 : lens[i - 1].n;
    a = refract(i, n_before, a);
    b = refract(i, n_before, b);
    if (i + 1 < count) a = carry(i, a), b = carry(i, b);
  }
  const double power = -a.nu;
  if (!(power > 0) || !std::isfinite(power)) {
    if (error) *error = "does not describe a converging lens";
    return false;
  }
  const double f = 1 / power;
  const double back_focal = a.y * f;   // rear interface to rear focal point
  const double front_focal = b.nu * f; // front focal point to front interface
  const double front_principal = f - front_focal;  // from the front interface
  // Focus: the object, `focus_distance` in front of the film, and the film
  // are conjugate through the principal planes (thin-lens equation; the film
  // distance enters the object distance, so iterate).
  const double focus_mm = focus_distance * 1000;
  double film = back_focal;
  for (int k = 0; k < 32; ++k) {
    const double object = front_principal + focus_mm - length - film;  // object to front principal plane
    const double image = object > f ? f * object / (object - f) : f;
    const double next = back_focal - f + image;
    if (std::fabs(next - film) < 1e-12 * std::max(1.0, std::fabs(film))) {
      film = next;
      break;
    }
    film = next;
  }
  if (!(film > 0) || !std::isfinite(film)) {
    if (error) *error = "cannot focus behind its last interface";
    return false;
  }
  // The axial bundle from the focused object point: heights are linear in its
  // angle u; the smallest aperture-to-height ratio limits it (the stop).
  const double object_to_front = focus_mm - length - film;
  Ray m{object_to_front, 1};  // u = 1
  double u_max = std::numeric_limits<double>::infinity();
  for (size_t i = 0; i < count; ++i) {
    if (m.y != 0 && lens[i].half_aperture / std::fabs(m.y) < u_max) {
      u_max = lens[i].half_aperture / std::fabs(m.y);
    }
    m = refract(i, i == 0 ? 1 : lens[i - 1].n, m);
    if (i + 1 < count) m = carry(i, m);
  }
  if (!std::isfinite(u_max)) {
    if (error) *error = "does not describe a converging lens";
    return false;
  }
  out->focal_length = f;
  out->film_distance = film;
  out->image_distance = film - back_focal + f;
  out->entrance_pupil = 2 * u_max * object_to_front;
  out->marginal_slope = std::fabs(m.nu) * u_max;
  out->interfaces = std::move(lens);
  return true;
}

double LensImagingRatio(const LensSystem& lens, double film_width, double film_height) {
  // Film at z = 0, the lens towards +z, the rear interface at the film
  // distance; rays are traced from the film to the scene, as pbrt does.
  const std::vector<LensSystem::Interface>& s = lens.interfaces;
  const size_t count = s.size();
  if (count == 0 || !(lens.film_distance > 0)) return 1;
  std::vector<double> z(count);
  z[count - 1] = lens.film_distance;
  for (size_t i = count - 1; i-- > 0;) z[i] = z[i + 1] + s[i].separation;
  struct Vec3 {
    double x, y, z;
  };
  auto dot = [](const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; };
  auto passes = [&](Vec3 o, Vec3 d) {
    for (size_t i = count; i-- > 0;) {
      const LensSystem::Interface& f = s[i];
      double t;
      Vec3 centre{0, 0, z[i] - f.radius};
      if (f.radius == 0) {
        t = (z[i] - o.z) / d.z;
      } else {
        const Vec3 oc{o.x - centre.x, o.y - centre.y, o.z - centre.z};
        const double b = dot(oc, d), c = dot(oc, oc) - f.radius * f.radius;
        const double disc = b * b - c;
        if (disc <= 0) return false;
        const double root = std::sqrt(disc);
        const double t1 = -b - root, t2 = -b + root;
        // the intersection on the vertex's side of the sphere
        t = std::fabs(o.z + t1 * d.z - z[i]) < std::fabs(o.z + t2 * d.z - z[i]) ? t1 : t2;
      }
      if (!(t > 0)) return false;
      const Vec3 p{o.x + t * d.x, o.y + t * d.y, o.z + t * d.z};
      if (p.x * p.x + p.y * p.y > f.half_aperture * f.half_aperture) return false;
      if (f.radius != 0) {
        Vec3 n{(p.x - centre.x) / std::fabs(f.radius), (p.y - centre.y) / std::fabs(f.radius),
               (p.z - centre.z) / std::fabs(f.radius)};
        if (dot(n, d) > 0) n = Vec3{-n.x, -n.y, -n.z};
        const double eta = f.n / (i == 0 ? 1.0 : s[i - 1].n);
        const double cos_i = -dot(n, d);
        const double k = 1 - eta * eta * (1 - cos_i * cos_i);
        if (k < 0) return false;  // total internal reflection
        const double a = eta * cos_i - std::sqrt(k);
        d = Vec3{eta * d.x + a * n.x, eta * d.y + a * n.y, eta * d.z + a * n.z};
        const double len = std::sqrt(dot(d, d));
        d = Vec3{d.x / len, d.y / len, d.z / len};
      }
      o = p;
    }
    return true;
  };
  // Equal-area cells on the rear interface's aperture, a grid on the film.
  constexpr int kFilm = 16, kRings = 16, kSectors = 32;
  const double rear = s[count - 1].half_aperture;
  const double area = usd_scene_import::kPi * rear * rear;
  const double z2 = lens.film_distance * lens.film_distance;
  double sum = 0;
  for (int fy = 0; fy < kFilm; ++fy) {
    for (int fx = 0; fx < kFilm; ++fx) {
      const Vec3 o{((fx + 0.5) / kFilm - 0.5) * film_width, ((fy + 0.5) / kFilm - 0.5) * film_height, 0};
      double weight = 0;
      for (int r = 0; r < kRings; ++r) {
        const double radius = rear * std::sqrt((r + 0.5) / kRings);
        for (int a = 0; a < kSectors; ++a) {
          const double phi = 2 * usd_scene_import::kPi * (a + 0.5) / kSectors;
          Vec3 d{radius * std::cos(phi) - o.x, radius * std::sin(phi) - o.y, lens.film_distance};
          const double len = std::sqrt(dot(d, d));
          d = Vec3{d.x / len, d.y / len, d.z / len};
          if (passes(o, d)) weight += d.z * d.z * d.z * d.z;
        }
      }
      sum += area * weight / (kRings * kSectors) / z2;
    }
  }
  return sum / (kFilm * kFilm);
}
FilmValues ConvertFilm(const SceneDescription& scene, GeometryReport* report) {
  FilmValues film;
  const ParamList& p = scene.film.params;
  const int x = p.Int("xresolution", 1280), y = p.Int("yresolution", 720);
  if (x >= 1 && x <= kMaxResolution) film.xres = x;
  else if (report) report->Drop(scene.film.line, "a film xresolution out of range is ignored");
  if (y >= 1 && y <= kMaxResolution) film.yres = y;
  else if (report) report->Drop(scene.film.line, "a film yresolution out of range is ignored");
  // pbrt renders the pixels of pixelbounds [x0 x1 y0 y1] (raster y down), or
  // of cropwindow [x0 x1 y0 y1] (fractions of the image, ordered and clamped
  // to [0, 1], each edge at ceil(resolution * fraction)); pixelbounds wins
  // when both are given.
  const std::vector<double>* bounds = p.Numbers("pixelbounds", {"integer"});
  const std::vector<double>* crop = p.Numbers("cropwindow", {"float"});
  double px0 = 0, px1 = film.xres, py0 = 0, py1 = film.yres;
  bool windowed = false;
  if (bounds && bounds->size() == 4) {
    px0 = (*bounds)[0], px1 = (*bounds)[1], py0 = (*bounds)[2], py1 = (*bounds)[3];
    windowed = true;
    if (crop && report)
      report->Note(scene.film.line, "film pixelbounds and cropwindow are both given; pixelbounds is "
                                    "used, as in pbrt");
  } else if (crop && crop->size() == 4) {
    auto unit = [](double v) { return std::clamp(v, 0.0, 1.0); };
    const double c[4] = {unit(std::min((*crop)[0], (*crop)[1])), unit(std::max((*crop)[0], (*crop)[1])),
                         unit(std::min((*crop)[2], (*crop)[3])), unit(std::max((*crop)[2], (*crop)[3]))};
    px0 = std::ceil(film.xres * c[0]), px1 = std::ceil(film.xres * c[1]);
    py0 = std::ceil(film.yres * c[2]), py1 = std::ceil(film.yres * c[3]);
    windowed = true;
  } else if (report && (bounds || crop || p.FindAny("pixelbounds") || p.FindAny("cropwindow"))) {
    report->Drop(scene.film.line, "a film cropwindow or pixelbounds that is not four numbers is "
                                  "ignored; the full image is used");
  }
  if (windowed) {
    px0 = std::clamp(px0, 0.0, double(film.xres)), px1 = std::clamp(px1, 0.0, double(film.xres));
    py0 = std::clamp(py0, 0.0, double(film.yres)), py1 = std::clamp(py1, 0.0, double(film.yres));
    if (px1 <= px0 || py1 <= py0) {
      if (report)
        report->Drop(scene.film.line, "an empty film cropwindow or pixelbounds is ignored; the "
                                      "full image is used");
    } else if (px0 > 0 || py0 > 0 || px1 < film.xres || py1 < film.yres) {
      film.has_data_window = true;
      film.data_window[0] = px0 / film.xres;
      film.data_window[1] = 1 - py1 / film.yres;
      film.data_window[2] = px1 / film.xres;
      film.data_window[3] = 1 - py0 / film.yres;
    }
  }
  if (report && p.String("sensor", "cie1931") != "cie1931")
    report->Drop(scene.film.line, "a film sensor other than cie1931 is not modelled; colours are "
                                  "not converted through its response");
  if (report && p.Float("whitebalance", 0) != 0)
    report->Drop(scene.film.line, "film whitebalance is not carried over");
  return film;
}

// The shutter interval and the film sensor's exposure, shared by every
// camera type: radiance is multiplied by shutter interval * ISO / 100.
static void SetShutterAndExposure(const SceneDescription& scene, const ParamList& p, UsdCameraValues* out) {
  UsdCameraValues& v = *out;
  v.shutter_open = p.Float("shutteropen", 0);
  v.shutter_close = p.Float("shutterclose", 1);
  if (!std::isfinite(v.shutter_open) || !std::isfinite(v.shutter_close)) {
    v.shutter_open = 0;
    v.shutter_close = 1;
  }
  if (v.shutter_close < v.shutter_open) std::swap(v.shutter_open, v.shutter_close);
  double shutter = v.shutter_close - v.shutter_open;
  if (!(shutter > 0) || !std::isfinite(shutter)) shutter = 1;
  double iso = scene.film.params.Float("iso", 100);
  if (!(iso > 0) || !std::isfinite(iso)) iso = 100;
  const double ratio = shutter * iso / 100;
  if (std::fabs(ratio - 1) > 1e-9) v.exposure_stops = std::log2(ratio);
}

bool ConvertCamera(const SceneDescription& scene, const FilmValues& film, GeometryReport* report,
                   UsdCameraValues* out, const std::string* lens_text) {
  const CameraDef& camera = scene.camera;
  const bool orthographic = camera.type == "orthographic";
  const bool realistic = camera.type == "realistic";
  if (camera.type != "perspective" && !orthographic && !realistic) {
    if (report) {
      const bool known = camera.type == "spherical";
      report->Drop(camera.line, known ? "camera type " + camera.type +
                                            " is not supported; no camera is authored"
                                      : "an unknown camera type is not supported; no camera is "
                                        "authored");
    }
    return false;
  }
  const ParamList& p = camera.params;
  if (!camera.medium.empty() && report)
    report->Drop(camera.line, "the medium the camera is in is not supported; it is dropped");
  if (realistic) {
    double lens_stops = 0;
    UsdCameraValues v = RealisticCamera(camera, film, scene, report, lens_text, &lens_stops);
    SetShutterAndExposure(scene, p, &v);
    v.exposure_stops += lens_stops;
    *out = v;
    return true;
  }
  double fov = p.Float("fov", 90);
  if (orthographic) {
    fov = 90;  // not used
  } else if (!(fov > 0 && fov < 180) || !std::isfinite(fov)) {
    if (report) report->Drop(camera.line, "a camera fov outside 0 to 180 degrees is replaced by 90");
    fov = 90;
  }
  const double image_aspect = static_cast<double>(film.xres) / film.yres;
  double frame = p.Float("frameaspectratio", image_aspect);
  if (!(frame > 0) || !std::isfinite(frame)) frame = image_aspect;

  double x0, x1, y0, y1;
  if (frame > 1) {
    x0 = -frame; x1 = frame; y0 = -1; y1 = 1;
  } else {
    x0 = -1; x1 = 1; y0 = -1 / frame; y1 = 1 / frame;
  }
  if (const std::vector<double>* sw = p.Numbers("screenwindow", {"float"})) {
    if (sw->size() == 4 && (*sw)[1] > (*sw)[0] && (*sw)[3] > (*sw)[2]) {
      x0 = (*sw)[0]; x1 = (*sw)[1]; y0 = (*sw)[2]; y1 = (*sw)[3];
    } else if (report) {
      report->Drop(camera.line, "an invalid camera screenwindow is ignored");
    }
  }
  const double w = x1 - x0, h = y1 - y0;
  const double t = std::tan(fov * usd_scene_import::kPi / 360.0);

  UsdCameraValues v;
  v.window_aspect = w / h;
  const double lens_radius = p.Float("lensradius", 0);
  const double focal_distance = p.Float("focaldistance", 1e6);
  if (orthographic) {
    // pbrt's orthographic camera sees the screen window itself, in camera
    // space units: USD's apertures are in tenths of a unit.
    const usd_scene_import::CameraLens lens = usd_scene_import::OrthographicLens(w, h);
    v.orthographic = true;
    v.focal_length = lens.focal_length;
    v.horizontal_aperture = lens.horizontal_aperture;
    v.vertical_aperture = lens.vertical_aperture;
    v.horizontal_offset = 10.0 * (x0 + x1) / 2;
    v.vertical_offset = 10.0 * (y0 + y1) / 2;
    if (lens_radius > 0 && report)
      report->Drop(camera.line, "the lens of an orthographic camera (lensradius, depth of "
                                "field) is not carried over");
  } else {
    v.horizontal_aperture = kFilmWidth;
    v.vertical_aperture = kFilmWidth * h / w;
    v.focal_length = kFilmWidth / (w * t);
    v.horizontal_offset = kFilmWidth * (x0 + x1) / 2 / w;
    v.vertical_offset = kFilmWidth * (y0 + y1) / 2 / w;
  }

  if (orthographic) {
    // no depth of field (reported above)
  } else if (lens_radius > 0 && std::isfinite(lens_radius)) {
    v.f_stop = v.focal_length / (20.0 * lens_radius);
    if (focal_distance > 0 && std::isfinite(focal_distance)) v.focus_distance = focal_distance;
  } else if (p.FindAny("focaldistance") && focal_distance > 0 && std::isfinite(focal_distance)) {
    v.focus_distance = focal_distance;
  }
  SetShutterAndExposure(scene, p, &v);
  *out = v;
  return true;
}

usd_scene_import::Mat4 CameraLocalTransform(const usd_scene_import::Mat4& camera_from_world,
                                            bool world_mirrored) {
  using namespace usd_scene_import;
  Mat4 local;
  if (!PbrtCameraToUsd(camera_from_world, Mat4Identity(), &local)) return Mat4Identity();
  if (!world_mirrored && Mat3Determinant(local) < 0) local = Mat4Multiply(local, ScaleMatrix(-1, 1, 1));
  return local;
}

bool SceneNeedsMirror(const SceneDescription& scene) {
  return usd_scene_import::PbrtHandedness(scene.camera.camera_from_world).mirror;
}

}  // namespace usd_pbrt
