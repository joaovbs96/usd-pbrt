// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0

#include "pbrt/lights.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <sstream>

#include "usd_scene_import/io/equal_area.h"
#include "usd_scene_import/io/file_read.h"
#include "usd_scene_import/io/float_image.h"
#include "usd_scene_import/io/math.h"
#include "usd_scene_import/io/radiometry.h"
#include "usd_scene_import/io/surface_spec.h"
#include "pbrt/materials.h"

namespace usd_pbrt {

namespace {

using usd_scene_import::kPi;

bool Finite(double v) { return std::isfinite(v); }

Rgb Normalized(const Rgb& v, bool* ok) {
  const double len = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
  *ok = len > 0 && std::isfinite(len);
  if (!*ok) return {0, 0, 1};
  return {v[0] / len, v[1] / len, v[2] / len};
}

std::string Lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

bool EndsWith(const std::string& s, const std::string& suffix) {
  return s.size() >= suffix.size() &&
         s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// The three components of a parameter of type point3, or the default.
Rgb Point(const ParamList& p, const char* name, const Rgb& fallback) {
  if (const std::vector<double>* v = p.Numbers(name, {"point3"}))
    if (v->size() == 3 && Finite((*v)[0]) && Finite((*v)[1]) && Finite((*v)[2]))
      return {(*v)[0], (*v)[1], (*v)[2]};
  return fallback;
}

Rgb ToWorldPoint(const usd_scene_import::Mat4& m, const Rgb& p) {
  return usd_scene_import::TransformPoint(m, p);
}

// Linear Rec. 709 colour of an XYZ colour at luminance 1: pbrt scales the
// light separately (`scale`, `power`), so only the colour is taken. Y is set
// to 1 before the colour is clamped to the gamut.
bool UnitLuminanceRgb(usd_scene_import::Xyz xyz, Rgb* rgb) {
  if (!usd_scene_import::NormalizeLuminance(&xyz)) return false;
  *rgb = usd_scene_import::XyzToLinearSrgbClamped(xyz);
  return true;
}

// The colour of a sampled spectrum given as interleaved (wavelength in nm,
// value) pairs. False for an odd count or samples the core refuses.
bool SpectrumRgb(const std::vector<double>& pairs, Rgb* rgb) {
  if (pairs.empty() || pairs.size() % 2 != 0) return false;
  std::vector<double> wavelengths, values;
  for (size_t i = 0; i < pairs.size(); i += 2) {
    wavelengths.push_back(pairs[i]);
    values.push_back(pairs[i + 1]);
  }
  usd_scene_import::Xyz xyz;
  // pbrt's PiecewiseLinearSpectrum is zero outside its first and last wavelength.
  return usd_scene_import::SpectrumToXyz(wavelengths, values,
                                         usd_scene_import::SpectrumEdge::kZero, &xyz) &&
         UnitLuminanceRgb(xyz, rgb);
}

}  // namespace

bool NamedIlluminantRgb(const std::string& name, Rgb* rgb) {
  // CIE xy chromaticities of the illuminants pbrt names (CIE 15:2004, 2 degree
  // observer; D65 is the white of sRGB, so exactly white here).
  static const std::map<std::string, std::array<double, 2>> table = {
      {"stdillum-A", {0.44757, 0.40745}},   {"stdillum-D50", {0.34567, 0.35850}},
      {"illum-acesD60", {0.32168, 0.33767}}, {"stdillum-F1", {0.31310, 0.33727}},
      {"stdillum-F2", {0.37208, 0.37529}},  {"stdillum-F3", {0.40910, 0.39430}},
      {"stdillum-F4", {0.44018, 0.40329}},  {"stdillum-F5", {0.31379, 0.34531}},
      {"stdillum-F6", {0.37790, 0.38835}},  {"stdillum-F7", {0.31292, 0.32933}},
      {"stdillum-F8", {0.34588, 0.35875}},  {"stdillum-F9", {0.37417, 0.37281}},
      {"stdillum-F10", {0.34609, 0.35986}}, {"stdillum-F11", {0.38052, 0.37713}},
      {"stdillum-F12", {0.43695, 0.40441}}};
  if (name == "stdillum-D65") {
    *rgb = {1, 1, 1};
    return true;
  }
  const auto it = table.find(name);
  if (it == table.end()) return false;
  usd_scene_import::Xyz xyz;
  if (!usd_scene_import::XyzFromChromaticity(it->second[0], it->second[1], &xyz)) return false;
  return UnitLuminanceRgb(xyz, rgb);
}

std::array<double, 3> EqualAreaSquareToSphere(double px, double py) {
  return usd_scene_import::EqualAreaSquareToSphere(px, py);
}

bool PfmMean(const std::string& bytes, Rgb* mean, double* upper_hemisphere_illuminance) {
  usd_scene_import::FloatImage image;
  std::string error;
  if (!usd_scene_import::ReadPfm(bytes, kMaxEnvironmentSide, size_t(kMaxEnvironmentSide) * kMaxEnvironmentSide,
                                 &image, &error))
    return false;
  const usd_scene_import::EqualAreaStatistics stats = usd_scene_import::ComputeEqualAreaStatistics(image);
  for (int k = 0; k < 3; ++k) (*mean)[static_cast<size_t>(k)] = stats.mean[k];
  *upper_hemisphere_illuminance = stats.upper_illuminance;
  return true;
}

DomeFrame ComputeDomeFrame(const usd_scene_import::Mat4& m, bool world_mirrored) {
  using usd_scene_import::Vec3;
  DomeFrame frame;
  auto column = [&](int c) { return Vec3{m[static_cast<size_t>(c * 4)], m[static_cast<size_t>(c * 4 + 1)], m[static_cast<size_t>(c * 4 + 2)]}; };
  auto dot = [](const Vec3& a, const Vec3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
  auto cross = [](const Vec3& a, const Vec3& b) {
    return Vec3{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
  };
  auto length = [&](const Vec3& a) { return std::sqrt(dot(a, a)); };
  const Vec3 c0 = column(0), c1 = column(1), c2 = column(2);
  const double l0 = length(c0), l1 = length(c1), l2 = length(c2);
  if (!(l0 > 0 && l1 > 0 && l2 > 0 && Finite(l0) && Finite(l1) && Finite(l2))) {
    frame.approximated = true;  // a collapsed transform: pbrt would not give a usable direction either
    return frame;
  }
  const double det = dot(c0, cross(c1, c2));
  Vec3 x = {c0[0] / l0, c0[1] / l0, c0[2] / l0};
  const double zx = dot(c2, x);
  Vec3 z = {c2[0] - zx * x[0], c2[1] - zx * x[1], c2[2] - zx * x[2]};
  const double lz = length(z);
  if (!(lz > 1e-9 * l2)) {
    frame.approximated = true;
    return frame;
  }
  for (double& v : z) v /= lz;
  Vec3 y = cross(z, x);  // right-handed; a mirrored transform keeps its mirror
  const double sign = det < 0 ? -1.0 : 1.0;
  for (double& v : y) v *= sign;

  // Scale or shear: the normalised axes are not a rotation of the same map.
  const Vec3 axes[3] = {c0, c1, c2};
  const Vec3 rotated[3] = {x, y, z};
  const double lengths[3] = {l0, l1, l2};
  double worst = 0;
  for (int i = 0; i < 3; ++i)
    for (int k = 0; k < 3; ++k)
      worst = std::max(worst, std::fabs(axes[i][static_cast<size_t>(k)] / lengths[i] - rotated[i][static_cast<size_t>(k)]));
  if (worst > 1e-3 || std::fabs(l0 - l1) > 1e-3 * l0 || std::fabs(l0 - l2) > 1e-3 * l0)
    frame.approximated = true;

  // The world transform of the dome is (mirror at /Scene) * local; it must be a
  // rotation, so the image is mirrored in z when the product swaps handedness.
  const double world_sign = (world_mirrored ? -1.0 : 1.0) * sign;
  frame.flip_z = world_sign < 0;
  const double flip = frame.flip_z ? -1.0 : 1.0;
  const Vec3 cols[3] = {x, y, {z[0] * flip, z[1] * flip, z[2] * flip}};
  for (int c = 0; c < 3; ++c)
    for (int r = 0; r < 3; ++r) {
      // Right-angle rotations come out exact, not as 6e-17 and -0.
      const double v = cols[c][static_cast<size_t>(r)];
      frame.local[static_cast<size_t>(c * 4 + r)] = std::fabs(v) < 1e-12 ? 0.0 : v;
    }
  return frame;
}

double PrimitiveArea(const Shape& shape, const ShapeGeometry& geometry, bool* uneven) {
  if (uneven) *uneven = false;
  const ParamList& p = shape.params;
  auto clamp = [](double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); };
  if (shape.type == "sphere" || shape.type == "cylinder" || shape.type == "disk") {
    const double radius = p.Float("radius", 1);
    const double phimax = clamp(p.Float("phimax", 360), 0, 360) * kPi / 180;
    double area = 0;
    if (shape.type == "sphere") {
      const double a = p.Float("zmin", -radius), b = p.Float("zmax", radius);
      const double lo = clamp(std::min(a, b), -radius, radius);
      const double hi = clamp(std::max(a, b), -radius, radius);
      area = phimax * radius * (hi - lo);
    } else if (shape.type == "cylinder") {
      const double a = p.Float("zmin", -1), b = p.Float("zmax", 1);
      area = (std::max(a, b) - std::min(a, b)) * radius * phimax;
    } else {
      const double inner = p.Float("innerradius", 0);
      area = phimax * 0.5 * (radius * radius - inner * inner);
    }
    return Finite(area) && area > 0 ? area : 0;
  }
  if (geometry.kind != ShapeGeometry::Kind::kMesh) return 0;
  const MeshGeometry& m = geometry.mesh;
  std::vector<usd_scene_import::Vec3> world;
  world.reserve(m.points.size());
  for (const auto& pt : m.points)
    world.push_back(usd_scene_import::TransformPoint(shape.object_to_world, {pt[0], pt[1], pt[2]}));
  double total = 0, smallest = 0, largest = 0;
  size_t faces = 0, corner = 0;
  for (int count : m.counts) {
    double face = 0;
    for (int k = 1; k + 1 < count; ++k) {
      const auto& a = world[static_cast<size_t>(m.indices[corner])];
      const auto& b = world[static_cast<size_t>(m.indices[corner + static_cast<size_t>(k)])];
      const auto& c = world[static_cast<size_t>(m.indices[corner + static_cast<size_t>(k) + 1])];
      const double e1[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
      const double e2[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
      const double cx = e1[1] * e2[2] - e1[2] * e2[1], cy = e1[2] * e2[0] - e1[0] * e2[2],
                   cz = e1[0] * e2[1] - e1[1] * e2[0];
      face += 0.5 * std::sqrt(cx * cx + cy * cy + cz * cz);
    }
    corner += static_cast<size_t>(count);
    if (faces == 0) smallest = largest = face;
    smallest = std::min(smallest, face);
    largest = std::max(largest, face);
    total += face;
    ++faces;
  }
  if (faces == 0 || !(total > 0)) return 0;
  const double mean = total / static_cast<double>(faces);
  if (uneven) *uneven = (largest - smallest) > 0.01 * mean;
  return mean;
}

bool IlluminantRgbToLinearRec709(const Rgb& rgb, const std::string& color_space, Rgb* out) {
  if (color_space.empty() || color_space == "srgb") {
    *out = rgb;
    return true;
  }
  if (color_space == "rec2020" || color_space == "dci-p3") {
    // The same D65 white as Rec. 709: a change of primaries only.
    return usd_scene_import::ColorToLinearRec709(
        rgb, color_space == "rec2020" ? usd_scene_import::kColorSpaceLinearRec2020
                                      : usd_scene_import::kColorSpaceLinearP3D65,
        out);
  }
  if (color_space != "aces2065-1") return false;
  // pbrt's RGB illuminant spectrum in ACES2065-1 is the colour space's own
  // illuminant (ACES D60) shaped by the RGB, so its colour is the AP0 RGB
  // through AP0's RGB to XYZ matrix, with no adaptation to D65.
  static const double primaries[3][2] = {{0.7347, 0.2653}, {0.0, 1.0}, {0.0001, -0.077}};
  const double wx = 0.32168, wy = 0.33767;
  double p[3][3];  // columns: XYZ of each primary with Y = 1
  for (int c = 0; c < 3; ++c) {
    const double x = primaries[c][0], y = primaries[c][1];
    p[0][c] = x / y;
    p[1][c] = 1;
    p[2][c] = (1 - x - y) / y;
  }
  const double w[3] = {wx / wy, 1, (1 - wx - wy) / wy};
  // Scale each primary so that RGB (1, 1, 1) is the white: solve p s = w.
  const double det = p[0][0] * (p[1][1] * p[2][2] - p[1][2] * p[2][1]) -
                     p[0][1] * (p[1][0] * p[2][2] - p[1][2] * p[2][0]) +
                     p[0][2] * (p[1][0] * p[2][1] - p[1][1] * p[2][0]);
  double s[3];
  for (int c = 0; c < 3; ++c) {
    double m[3][3];
    for (int r = 0; r < 3; ++r)
      for (int k = 0; k < 3; ++k) m[r][k] = k == c ? w[r] : p[r][k];
    s[c] = (m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) -
            m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
            m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0])) /
           det;
  }
  usd_scene_import::Xyz xyz;
  xyz.x = p[0][0] * s[0] * rgb[0] + p[0][1] * s[1] * rgb[1] + p[0][2] * s[2] * rgb[2];
  xyz.y = p[1][0] * s[0] * rgb[0] + p[1][1] * s[1] * rgb[1] + p[1][2] * s[2] * rgb[2];
  xyz.z = p[2][0] * s[0] * rgb[0] + p[2][1] * s[1] * rgb[1] + p[2][2] * s[2] * rgb[2];
  *out = usd_scene_import::XyzToLinearSrgb(xyz);
  return true;
}

void LightConverter::FromColorSpace(const LightDef& light, const Param* p, Rgb* rgb) {
  const std::string& space = p ? ParamColorSpace(*p, light.color_space) : light.color_space;
  if (space.empty() || space == "srgb") return;
  Rgb converted;
  if (!IlluminantRgbToLinearRec709(*rgb, space, &converted)) return;
  if (converted[0] < 0 || converted[1] < 0 || converted[2] < 0) {
    report_->Note(light.line, "a light colour outside the Rec. 709 gamut is clamped to it");
    for (double& c : converted) c = std::max(0.0, c);
  }
  *rgb = converted;
}

double LightConverter::PositiveFloat(const LightDef& light, const char* name, double fallback) {
  const double v = light.params.Float(name, fallback);
  if (!Finite(v) || v < 0) {
    report_->Drop(light.line, std::string("a light parameter ") + name +
                                  " that is negative or not finite is ignored");
    return fallback;
  }
  return v;
}

bool LightConverter::Spectrum(const LightDef& light, const char* name, Rgb* rgb) {
  // pbrt's default is the colour space's illuminant: RGB (1, 1, 1) there.
  *rgb = {1, 1, 1};
  FromColorSpace(light, nullptr, rgb);
  const Param* p = light.params.FindAny(name);
  if (!p) return true;
  if (p->type == "rgb") {
    if (p->numbers.size() == 3 && Finite(p->numbers[0]) && Finite(p->numbers[1]) &&
        Finite(p->numbers[2]) && p->numbers[0] >= 0 && p->numbers[1] >= 0 && p->numbers[2] >= 0) {
      *rgb = {p->numbers[0], p->numbers[1], p->numbers[2]};
      FromColorSpace(light, p, rgb);
      return true;
    }
    report_->Drop(light.line, std::string("a light ") + name +
                                  " rgb that does not have three non-negative values is ignored");
    return false;
  }
  if (p->type == "blackbody") {
    usd_scene_import::Xyz xyz;
    if (!p->numbers.empty() && usd_scene_import::BlackbodyXyz(p->numbers[0], &xyz) &&
        UnitLuminanceRgb(xyz, rgb))
      return true;
    report_->Drop(light.line, std::string("a light ") + name +
                                  " blackbody without a positive temperature is ignored");
    return false;
  }
  if (p->type == "spectrum") {
    if (!p->numbers.empty()) {
      if (SpectrumRgb(p->numbers, rgb)) return true;
      report_->Drop(light.line, std::string("a light ") + name +
                                    " spectrum with unusable samples is ignored");
      return false;
    }
    if (!p->strings.empty() && NamedIlluminantRgb(p->strings[0], rgb)) return true;
    report_->Drop(light.line, std::string("a light ") + name +
                                  " spectrum that is a name this reader does not know is "
                                  "ignored; white is used");
    return false;
  }
  report_->Drop(light.line, std::string("a light parameter ") + name +
                                " of the wrong type is ignored");
  return false;
}

bool LightConverter::Convert(const LightDef& light, LightValues* out) {
  const ParamList& p = light.params;
  LightValues v;
  v.line = light.line;
  const std::string& type = light.type;
  if (type == "goniometric" || type == "projection") {
    report_->Drop(light.line, "a " + type + " light has no UsdLux equivalent here; dropped");
    return false;
  }
  if (type != "point" && type != "spot" && type != "distant" && type != "infinite") {
    report_->Drop(light.line, "a light of an unknown type is dropped");
    return false;
  }

  const double scale = PositiveFloat(light, "scale", 1);

  if (type == "point" || type == "spot") {
    Spectrum(light, "I", &v.color);
    const Rgb from = Point(p, "from", {0, 0, 0});
    double power_factor = 1;
    const double power = p.Float("power", -1);
    if (type == "point") {
      v.kind = LightValues::Kind::kPoint;
      if (power > 0 && Finite(power)) power_factor = power / (4 * kPi);
    } else {
      v.kind = LightValues::Kind::kSpot;
      const Rgb to = Point(p, "to", {0, 0, 1});
      bool ok = false;
      const Rgb axis = Normalized({to[0] - from[0], to[1] - from[1], to[2] - from[2]}, &ok);
      if (!ok) {
        report_->Drop(light.line, "a spot light with from equal to to is dropped");
        return false;
      }
      v.direction = Normalized(usd_scene_import::TransformDirection(light.object_to_world, axis), &ok);
      if (!ok) {
        report_->Drop(light.line, "a spot light whose transform collapses its axis is dropped");
        return false;
      }
      double cone = p.Float("coneangle", 30), delta = p.Float("conedeltaangle", 5);
      if (!Finite(cone) || !(cone > 0)) {
        report_->Drop(light.line, "a spot light with a cone angle that is not positive is dropped");
        return false;
      }
      cone = std::min(cone, 180.0);
      if (!Finite(delta) || delta < 0) delta = 0;
      if (delta > cone) {
        report_->Drop(light.line, "a spot light conedeltaangle larger than coneangle is limited "
                                  "to coneangle");
        delta = cone;
      }
      v.cone_angle = cone;
      v.cone_softness = delta / cone;
      if (power > 0 && Finite(power)) {
        const double cos_end = std::cos(cone * kPi / 180), cos_start = std::cos((cone - delta) * kPi / 180);
        power_factor = power / (2 * kPi * ((1 - cos_start) + (cos_start - cos_end) / 2));
      }
    }
    v.position = ToWorldPoint(light.object_to_world, from);
    v.intensity = scale * power_factor;
    *out = v;
    return true;
  }

  if (type == "distant") {
    Spectrum(light, "L", &v.color);
    v.kind = LightValues::Kind::kDistant;
    const Rgb from = Point(p, "from", {0, 0, 0}), to = Point(p, "to", {0, 0, 1});
    bool ok = false;
    const Rgb axis = Normalized({to[0] - from[0], to[1] - from[1], to[2] - from[2]}, &ok);
    if (!ok) {
      report_->Drop(light.line, "a distant light with from equal to to is dropped");
      return false;
    }
    v.direction = Normalized(usd_scene_import::TransformDirection(light.object_to_world, axis), &ok);
    if (!ok) {
      report_->Drop(light.line, "a distant light whose transform collapses its axis is dropped");
      return false;
    }
    const double illuminance = p.Float("illuminance", -1);
    v.intensity = scale * (illuminance > 0 && Finite(illuminance) ? illuminance : 1);
    *out = v;
    return true;
  }

  // infinite
  v.kind = LightValues::Kind::kDome;
  const double illuminance = p.Float("illuminance", -1);
  const bool have_illuminance = illuminance > 0 && Finite(illuminance);
  if (p.FindAny("portal"))
    report_->Drop(light.line, "an infinite light portal is not supported; the light is not "
                              "restricted to it");
  const std::string filename = p.String("filename", "");
  const bool have_l = p.FindAny("L") != nullptr;
  if (have_l && !filename.empty())
    report_->Drop(light.line, "an infinite light with both L and filename uses L");
  // A uniform radiance: L alone, a fallback for an image that is not read.
  const double uniform_factor = scale * (have_illuminance ? illuminance / kPi : 1);
  if (have_l || filename.empty()) {
    Spectrum(light, "L", &v.color);
    v.intensity = uniform_factor;
    v.source = "uniform";
    *out = v;
    return true;
  }

  // An image. .pfm files are read everywhere; .exr files need the image reader
  // of the plugin (the core's OpenEXR reader).
  v.color = {1, 1, 1};
  v.intensity = uniform_factor;
  v.source = "image fallback";
  const std::string lower_name = Lower(filename);
  const bool known_type = EndsWith(lower_name, ".pfm") || EndsWith(lower_name, ".exr");
  usd_scene_import::FloatImage image;
  std::string found;
  bool read = false;
  if (known_type) {
    for (const std::string& candidate :
         CandidatePaths(options_.root_dir, options_.root_dir, filename)) {
      if (!usd_scene_import::NetworkPathRefusal(candidate).empty()) continue;
      std::string error;
      if (options_.image_reader) {
        read = options_.image_reader(candidate, &image, &error);
      } else if (options_.reader && EndsWith(lower_name, ".pfm")) {
        std::string bytes;
        read = options_.reader(candidate, &bytes, &error) &&
               usd_scene_import::ReadPfm(bytes, kMaxEnvironmentSide,
                                         size_t(kMaxEnvironmentSide) * kMaxEnvironmentSide,
                                         &image, &error);
      }
      if (read) {
        found = candidate;
        if (!error.empty()) report_->Note(light.line, "infinite light image: " + error);
        break;
      }
    }
  }
  if (!read) {
    report_->Drop(light.line, "an image infinite light is not read (the file cannot be opened "
                              "or is not a .pfm or .exr image); the dome has no image");
    *out = v;
    return true;
  }

  const usd_scene_import::EqualAreaStatistics stats =
      usd_scene_import::ComputeEqualAreaStatistics(image);
  double radiance_scale = scale;  // the image is multiplied by this
  if (have_illuminance) {
    if (stats.upper_illuminance > 0) {
      radiance_scale = scale * illuminance / stats.upper_illuminance;
    } else {
      report_->Drop(light.line, "an infinite light image without light in its upper "
                                "hemisphere cannot be scaled to an illuminance; ignored");
      radiance_scale = uniform_factor;
    }
  }

  // The image as a lat-long dome needs a square map.
  std::string why_not;
  std::string source;
  if (options_.image_environment) {
    if (image.width != image.height)
      why_not = "the image is not square (pbrt needs an equal-area square map)";
    else if (image.width > kMaxEnvironmentSide)
      why_not = "the image is larger than the size limit";
    else if (!EnvironmentSourceRelativeToRoot(options_.root_dir, found, &source))
      why_not = "the image has no path relative to the scene's folder (another drive)";
  }
  if (options_.image_environment && why_not.empty()) {
    v.color = {1, 1, 1};
    v.intensity = radiance_scale;
    v.source = "image";
    v.environment_source = source;
    v.light_to_world = light.object_to_world;
    *out = v;
    return true;
  }

  v.color = {stats.mean[0], stats.mean[1], stats.mean[2]};
  v.intensity = radiance_scale;
  v.source = "image mean";
  report_->Drop(light.line,
                options_.image_environment
                    ? "an image infinite light becomes a uniform dome of the image's mean "
                      "radiance: " + why_not
                    : "an image infinite light becomes a uniform dome of the image's mean "
                      "radiance (the equal-area map is not resampled)");
  *out = v;
  return true;
}

bool LightConverter::ConvertArea(const LightDef& light, double primitive_area, AreaEmission* out) {
  const ParamList& p = light.params;
  if (light.type != "diffuse") {
    report_->Drop(light.line, "an area light of an unknown type is dropped");
    return false;
  }
  AreaEmission e;
  e.line = light.line;
  const double scale = PositiveFloat(light, "scale", 1);
  e.two_sided = p.Bool("twosided", false);
  const bool have_l = p.FindAny("L") != nullptr;
  if (!p.String("filename", "").empty()) {
    report_->Drop(light.line, have_l ? "an area light with both L and filename uses L"
                                     : "an image on an area light is not supported; a radiance "
                                       "of 1 is used");
  }
  Spectrum(light, "L", &e.color);
  double factor = scale;
  const double power = p.Float("power", -1);
  if (power > 0 && Finite(power)) {
    if (primitive_area > 0) {
      factor *= power / ((e.two_sided ? 2 : 1) * primitive_area * kPi);
    } else {
      report_->Drop(light.line, "an area light power could not be converted (the shape has no "
                                "area); ignored");
    }
  }
  e.luminance = factor;
  *out = e;
  return true;
}

}  // namespace usd_pbrt
