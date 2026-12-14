// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// pbrt lights as the physical numbers the USD light helpers take. No OpenUSD
// here.
//
// pbrt-v4 scales every light spectrum so that it has a luminance of 1, then
// multiplies by `scale` (and by a power or illuminance factor), and its film
// sensor returns the unnormalised integral of the colour matching functions
// against the spectrum, so an `rgb` value reaches the image unchanged: a light
// of `rgb L [1 1 1]` and scale 1 shows as a pixel value of 1 on a surface that
// faces it. A `blackbody` or named spectrum has the colour of its chromaticity
// at a luminance of 1. All quantities below are in those image units; colour
// is linear sRGB.

#ifndef USD_PBRT_LIGHTS_H
#define USD_PBRT_LIGHTS_H

#include <array>
#include <string>
#include <utility>

#include "pbrt/environment.h"
#include "pbrt/geometry.h"
#include "pbrt/paths.h"
#include "pbrt/scene.h"
#include "usd_scene_import/io/math.h"

namespace usd_pbrt {

using Rgb = std::array<double, 3>;

// A light that is not an area light.
struct LightValues {
  enum class Kind { kPoint, kSpot, kDistant, kDome };
  Kind kind = Kind::kPoint;
  Rgb position = {0, 0, 0};   // point and spot: world position
  Rgb direction = {0, 0, 1};  // spot and distant: world direction the light travels
  Rgb color = {1, 1, 1};
  // point and spot: radiant intensity; distant: irradiance on a surface facing
  // the light; dome: radiance. All multiply `color`.
  double intensity = 1;
  double cone_angle = 30;     // spot: degrees from the axis where the light ends
  double cone_softness = 0;   // spot: falloff width over the cone angle, 0 to 1
  // Dome: how the radiance was found ("uniform", "image", "image mean",
  // "image fallback").
  std::string source;
  // Dome with source "image": the image file relative to the scene's folder
  // (see environment.h); the light's colour is then white and the image carries
  // the colour.
  std::string environment_source;
  // The light's transform (pbrt's CTM at the light).
  usd_scene_import::Mat4 light_to_world = usd_scene_import::Mat4Identity();
  int line = 0;
};

// What a surface with a diffuse area light emits: radiance = color * luminance.
struct AreaEmission {
  Rgb color = {1, 1, 1};
  double luminance = 1;
  bool two_sided = false;
  int line = 0;

  bool SameAs(const AreaEmission& o) const {
    return color == o.color && luminance == o.luminance && two_sided == o.two_sided;
  }
};

struct LightOptions {
  FileReader reader;     // opens the file of an image infinite light; empty: not read
  // Reads an image file of an infinite light (.pfm, .exr). Empty: PFM files are
  // read from the bytes `reader` returns.
  ImageReader image_reader;
  // An image infinite light becomes a dome with the image (see environment.h)
  // instead of a uniform dome of the image's mean.
  bool image_environment = false;
  std::string root_dir;  // where relative file names are looked for
};

class LightConverter {
 public:
  LightConverter(LightOptions options, GeometryReport* report)
      : options_(std::move(options)), report_(report) {}

  // Converts a LightSource (point, spot, distant, infinite). Returns false and
  // reports why when the light is dropped (goniometric, projection, unknown
  // types, unusable values).
  bool Convert(const LightDef& light, LightValues* out);

  // Converts an AreaLightSource. `primitive_area` is the area pbrt uses for
  // `power` (see PrimitiveArea); 0 when unknown, which ignores `power`.
  bool ConvertArea(const LightDef& light, double primitive_area, AreaEmission* out);

 private:
  bool Spectrum(const LightDef& light, const char* name, Rgb* rgb);
  double PositiveFloat(const LightDef& light, const char* name, double fallback);
  // An RGB light colour in the light's colour space (or the parameter's) to
  // linear Rec. 709, as pbrt's RGB illuminant spectrum (see
  // IlluminantRgbToLinearRec709); out-of-gamut channels are clamped, noted.
  void FromColorSpace(const LightDef& light, const Param* p, Rgb* rgb);

  LightOptions options_;
  GeometryReport* report_;
};

// The area pbrt gives one primitive of `shape` when it computes the target
// power of an area light: quadrics use their object-space formulas (the
// transform does not enter), meshes the mean world-space area of their faces
// (each triangle is its own light in pbrt, a quad of a bilinear mesh or PLY
// file too). `uneven` is set when the faces differ by more than 1 %, in which
// case pbrt's radiance differs from face to face and the mean is an
// approximation. 0 when the shape has no area.
double PrimitiveArea(const Shape& shape, const ShapeGeometry& geometry, bool* uneven);

// The mean RGB of a PFM image (all pixels; pbrt's equal-area maps have equal
// solid angle per pixel; a scale in the header multiplies the samples). False
// for anything that is not a well-formed finite PFM within the size limit. `illuminance_factor` is pbrt's k_e for an equal-area map, the
// luminance-weighted cosine sum over the upper hemisphere (the value its
// `illuminance` parameter divides by).
bool PfmMean(const std::string& bytes, Rgb* mean, double* upper_hemisphere_illuminance);

// How the dome of an image light is placed so that a renderer shows the
// environment as pbrt does, and which lat-long image goes with it.
//
// pbrt reads the map in the light's own frame: a world direction w is turned by
// the inverse of the light's transform and looked up in the equal-area map. The
// stage keeps that frame: the image is the map as it is, resampled, and the
// whole rotation of the light is on the dome prim. Two things need care:
//  - the transform can carry scale or shear, which pbrt drops when it
//    normalises the direction; the dome gets the rotation of the transform's
//    axes (`approximated` when that is not the same map);
//  - the dome's world transform must be a proper rotation, because renderers
//    read a dome's orientation as one. The stage mirrors z at /Scene when the
//    scene is left-handed (`world_mirrored`), so when the mirror and the light's
//    own transform together swap handedness the image is read with its z axis
//    mirrored (`flip_z`) and the dome prim gets that mirror too, which cancels.
//
// `local` is the dome prim's transform (column-major, as Mat4 is), `flip_z`
// selects the image. Seen from the world, the dome's frame is
// (mirror at /Scene) * local, a rotation.
struct DomeFrame {
  usd_scene_import::Mat4 local = usd_scene_import::Mat4Identity();
  bool flip_z = false;
  bool approximated = false;
};
DomeFrame ComputeDomeFrame(const usd_scene_import::Mat4& light_to_world, bool world_mirrored);

// pbrt's EqualAreaSquareToSphere: the unit square to the unit sphere.
std::array<double, 3> EqualAreaSquareToSphere(double u, double v);

// The colour of pbrt's RGB illuminant spectrum for `rgb` in the pbrt colour
// space `color_space` ("srgb", "rec2020", "dci-p3", "aces2065-1"), as linear
// Rec. 709. pbrt shapes the colour space's own illuminant by the RGB, so the
// colour is the RGB through the space's RGB to XYZ matrix, without
// chromatic adaptation: ACES2065-1 white (1, 1, 1) is the ACES D60 white, not
// D65. Rec2020 and DCI-P3 share D65 with Rec. 709. Channels may be negative
// (outside Rec. 709). False for an unknown name.
bool IlluminantRgbToLinearRec709(const Rgb& rgb, const std::string& color_space, Rgb* out);

// Linear sRGB of a named pbrt illuminant spectrum at luminance 1 ("stdillum-A",
// "stdillum-D50", "stdillum-D65", "stdillum-F1" to "-F12", "illum-acesD60").
// False for any other name.
bool NamedIlluminantRgb(const std::string& name, Rgb* rgb);

}  // namespace usd_pbrt

#endif  // USD_PBRT_LIGHTS_H
