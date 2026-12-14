// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// pbrt-v4 materials and textures as OpenPBR surface descriptions. No OpenUSD
// here: the result is a SurfaceSpec (core, io/surface_spec.h) that the author
// step writes as a MaterialX network.

#ifndef USD_PBRT_MATERIALS_H
#define USD_PBRT_MATERIALS_H

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "pbrt/geometry.h"
#include "pbrt/scene.h"
#include "usd_scene_import/io/conductor.h"
#include "usd_scene_import/io/medium.h"
#include "usd_scene_import/io/surface_spec.h"

namespace usd_pbrt {

struct MaterialOptions {
  // Where relative texture names are looked for (see CandidatePaths).
  std::string root_dir;
  // True when a texture file exists. Empty: files are not checked and names are
  // kept as written (a scene read from a string has no folder).
  std::function<bool(const std::string& path)> file_exists;
  // True when a .png has an alpha channel that is not 1 everywhere (empty: none has).
  std::function<bool(const std::string& path)> image_has_alpha;
  std::function<std::string(const std::string& path)> image_exr_space;
  // True when the stage root mirrors Z (pbrt's left-handed world in USD): the
  // texture projections then undo it.
  bool world_mirrored = false;
  // Reads the tabulated BSDF file of a `measured` material. Empty: such a
  // material is the neutral grey one.
  FileReader reader;
};

struct ConvertedMaterial {
  usd_scene_import::SurfaceSpec spec;
  // False when the material type is not supported: the spec is the neutral
  // grey material.
  bool supported = true;
  // True for an `interface` material (invisible: opacity 0).
  bool is_interface = false;
};

class MaterialConverter {
 public:
  MaterialConverter(const SceneDescription& scene, MaterialOptions options,
                    GeometryReport* report);

  // Converts a material (once per call: callers cache by definition). Anything
  // that cannot be carried over is reported and replaced by pbrt's default for
  // that parameter.
  ConvertedMaterial Convert(const MaterialDef& def);

  // The grey diffuse material pbrt uses when no material is set.
  static usd_scene_import::SurfaceSpec DefaultSpec();

  // A shape's `alpha`: false when the shape is fully opaque (no `alpha`, or 1).
  // `*value` is the opacity (constant or float texture); `*hidden` is set when
  // it is the constant 0 (pbrt does not draw the shape at all).
  bool ConvertAlpha(const Shape& shape, usd_scene_import::SurfaceValue* value, bool* hidden);

  // The float texture `name` of a plymesh's shape displacement; null when it
  // is not defined or not a float texture (reported, on `line`).
  usd_scene_import::TexturePtr DisplacementTexture(const std::string& name, int line);

  // The named medium `name` (the inside of a shape's MediumInterface) as
  // OpenPBR's transmission volume: pbrt's homogeneous medium (preset, sigma_a,
  // sigma_s, scale, g). False (reported) for a medium that is not defined or
  // not homogeneous; `line` is the shape's.
  bool InteriorMedium(const std::string& name, int line,
                      usd_scene_import::OpenPbrInteriorMedium* out);

  // A canonical text for a material definition, equal for equal definitions
  // (type and parameters; the name is not part of it).
  static std::string Key(const MaterialDef& def);

 private:
  enum class State { kAbsent, kConstant, kTexture, kInvalid };
  struct ColorParam {
    State state = State::kAbsent;
    usd_scene_import::Vec3 value{};
    // The MaterialX colour space of a constant `value` (empty: lin_rec709).
    std::string color_space;
    usd_scene_import::TexturePtr texture;
    // `value` as linear Rec. 709 (for the conversions that model a material
    // per RGB channel of Rec. 709), negative channels set to 0.
    usd_scene_import::Vec3 Rec709() const;
  };
  struct FloatParam {
    State state = State::kAbsent;
    double value = 0;
    usd_scene_import::TexturePtr texture;
  };

  ConvertedMaterial ConvertGuarded(const MaterialDef& def);
  ColorParam Color(const MaterialDef& def, const std::string& name, bool clamp_unit);
  FloatParam FloatOf(const MaterialDef& def, const std::string& name);
  bool Eta(const MaterialDef& def, const std::string& name, double fallback, double* eta);
  bool Spectrum3(const MaterialDef& def, const std::string& name, const char* metal_default,
                 usd_scene_import::Vec3* out);
  void SetColor(usd_scene_import::SurfaceSpec* spec, const char* input, const ColorParam& p);
  // roughness (and anisotropy) of a GGX interface from the parameters named
  // `prefix` + roughness/uroughness/vroughness/remaproughness. Returns the
  // OpenPBR roughness when it is constant, else -1.
  double Roughness(usd_scene_import::SurfaceSpec* spec, const MaterialDef& def,
                   const std::string& prefix, const char* roughness_input,
                   const char* anisotropy_input);
  void Conductor(usd_scene_import::SurfaceSpec* spec, const MaterialDef& def,
                 const std::string& prefix, double interface_eta);
  // The material's normalmap or displacement (bump) as geometry_normal, as
  // pbrt applies them.
  void Maps(usd_scene_import::SurfaceSpec* spec, const MaterialDef& def);
  void ReportUnusedParameters(const MaterialDef& def, const std::vector<std::string>& used);
  // pbrt's subsurface material as OpenPBR subsurface (see materials.md).
  void Subsurface(usd_scene_import::SurfaceSpec* spec, const MaterialDef& def);
  // pbrt's measured material (a tabulated BSDF file) reduced to one OpenPBR
  // lobe (see materials.md). False (reported) when the file cannot be read.
  bool Measured(usd_scene_import::SurfaceSpec* spec, const MaterialDef& def);
  // A constant RGB or spectrum coefficient as linear Rec. 709; false (a
  // texture is reported) when absent or not constant.
  bool Coefficients(const MaterialDef& def, const std::string& name, usd_scene_import::Vec3* out);

  // Textures.
  usd_scene_import::TexturePtr Texture(const std::string& name, bool want_color, int line);
  usd_scene_import::TexturePtr BuildTexture(const TextureDef& def, bool want_color);
  usd_scene_import::TexturePtr TextureParam(const TextureDef& def, const std::string& name,
                                            bool want_color, double default_float,
                                            const usd_scene_import::Vec3& default_color);
  // pbrt's 2D mapping of a texture: uv (a scale and offset of the `st`
  // coordinates) or a planar, spherical or cylindrical projection of the
  // position. False (reported) for an unknown mapping.
  bool UvMapping(const TextureDef& def, usd_scene_import::Affine2* uv,
                 usd_scene_import::TexcoordProjection* projection);
  std::string ResolveFile(const std::string& base_dir, const std::string& file, bool* found);

  const SceneDescription& scene_;
  MaterialOptions options_;
  GeometryReport* report_;
  std::map<std::string, usd_scene_import::TexturePtr> color_textures_, float_textures_;
  std::vector<std::string> texture_stack_;
  std::vector<std::string> material_stack_;
  // Tabulated BSDF files already read, by path key: the OpenPBR inputs of a
  // file, or an empty spec with the error for one that could not be used.
  std::map<std::string, std::pair<usd_scene_import::SurfaceSpec, std::string>> measured_;
};

// True when a node of the graph reads texture coordinates projected from the
// position (a planar, spherical or cylindrical mapping).
bool UsesPositionProjection(const usd_scene_import::TexturePtr& texture);

// True when a node of the graph reads the surface's (u, v) parametrisation:
// an image or checkerboard mapped from texture coordinates, or a normal or
// bump map (both need the tangent frame).
bool UsesSurfaceParametrisation(const usd_scene_import::TexturePtr& texture);

// The float primvar a displacement's bump height is multiplied by: per face,
// 16 / |dp/du| in world units (see BumpScales in author.cpp). pbrt tilts the
// normal by the height's slope per unit (u, v) over the length of the shading
// dp/du; MaterialX's bump (heighttonormal: a Sobel or derivative gradient over
// texture space, scaled by 1/16) tilts it by the slope per unit (u, v) / 16.
extern const char kBumpScalePrimvar[];

// True when a node of the surface (either side of a mix) reads
// kBumpScalePrimvar, so the shapes bound to it need that primvar.
bool UsesBumpScale(const usd_scene_import::SurfaceSpec& spec);

// True when a surface needs the (u, v) parametrisation and tangent frame of
// its shape: such a texture on an input (of either side of a mix) or as its
// displacement, or an anisotropic roughness (oriented along the tangent).
bool NeedsSurfaceParametrisation(const usd_scene_import::SurfaceSpec& spec);

// The MaterialX / OCIO colour space of a pbrt colour space name ("srgb",
// "rec2020", "dci-p3", "aces2065-1"): "" (lin_rec709, the untagged default),
// lin_rec2020, lin_p3d65 and lin_ap0. "" for any other name.
std::string MaterialXColorSpace(const std::string& pbrt_color_space);

// The colour space a parameter's RGB values are in: its own (an Attribute
// default) or that of the directive.
const std::string& ParamColorSpace(const Param& p, const std::string& directive_color_space);

// pbrt's named spectra of glass reduced to one index of refraction (the value
// at the sodium d line, 589 nm). False for any other name.
bool NamedGlassIor(const std::string& name, double* eta);

// Linear Rec. 709 RGB of a spectrum given as (wavelength in nm, value) pairs
// that is zero outside its samples, for indices: its CIE
// colour with the equal-energy white mapped to (1, 1, 1). False for samples
// the core refuses (unsorted, negative, fewer than two).
bool SpectrumPairsToRgb(const std::vector<double>& pairs, usd_scene_import::Vec3* rgb);
// The same for a reflectance: the spectrum weighted by D65 (pbrt shows a reflectance under
// its D65-shaped RGB lights), so a flat spectrum of value v gives (v, v, v).
bool ReflectanceSpectrumToRgb(const std::vector<double>& pairs, usd_scene_import::Vec3* rgb);

// OpenPBR metal inputs of a conductor with spectral indices `eta` and `k`
// ((wavelength in nm, value) pairs, zero outside their samples), both divided
// by `interface_eta` (the index above the conductor): `f0` is the reflectance
// spectrum at normal incidence weighted by D65 (clamped to [0, 1]), `tint` the
// F82 tint that scales Schlick's curve to the D65-weighted reflectance at
// cos = 1/7. In channels where that tint would exceed 1 the tint is 1 and
// `f0` is fitted so that the curve's albedo is the D65-weighted albedo
// spectrum. False for samples that are unsorted, negative or fewer than two.
bool SpectralConductorInputs(const std::vector<double>& eta_pairs,
                             const std::vector<double>& k_pairs, double interface_eta,
                             usd_scene_import::Vec3* f0, usd_scene_import::Vec3* tint);

// pbrt's table of measured scattering coefficients (Jensen et al. 2001,
// Narasimhan et al. 2006), the `name` of a subsurface material and the
// `preset` of a homogeneous medium: the absorption and reduced scattering
// coefficients in linear sRGB, per millimetre in the papers and per scene unit
// in pbrt. False for a name that is not in the table.
bool MeasuredMedium(const std::string& name, usd_scene_import::Vec3* sigma_a,
                    usd_scene_import::Vec3* sigma_s);

// van de Hulst's approximation of the albedo of a semi-infinite scattering
// medium (the colour it shows: multiple scattering included) from its
// single-scattering albedo `alpha` and phase function asymmetry `g`:
// s = sqrt((1 - alpha) / (1 - g alpha)), A = (1 - s)(1 - 0.139 s) / (1 + 1.17 s).
double MultipleScatteringAlbedo(double alpha, double g);

// The albedo pbrt-v4's subsurface material shows for a medium of
// single-scattering albedo `rho` and phase asymmetry `g` under a smooth
// boundary of relative index `eta`: the integral of its photon beam diffusion
// profile (multiple scattering with the boundary's internal reflection, plus
// single scattering), computed the way pbrt fills its BSSRDF table (rhoEff).
// The light that the boundary reflects back inside is partly absorbed, so this
// is darker than MultipleScatteringAlbedo, which has no boundary (about half
// for rho 0.75 under eta 1.33).
double SubsurfaceEffectiveAlbedo(double rho, double g, double eta);

// OpenPBR's subsurface inputs: the colour is the multiple-scattering albedo,
// and the mean free path per channel is radius * radius_scale (scene units;
// radius the longest channel's, so the scale is in (0, 1]).
struct OpenPbrSubsurface {
  usd_scene_import::Vec3 color{};
  double radius = 0;
  usd_scene_import::Vec3 radius_scale{1, 1, 1};
  double anisotropy = 0;
};

// From absorption and scattering coefficients (per scene unit, already
// multiplied by pbrt's `scale`): mean free path 1 / (sigma_a + sigma_s),
// single-scattering albedo sigma_s / (sigma_a + sigma_s) through
// SubsurfaceEffectiveAlbedo with the boundary's `eta`. A channel with no
// extinction gets the longest finite path and colour 1. False when no channel
// has extinction.
bool SubsurfaceFromCoefficients(const usd_scene_import::Vec3& sigma_a,
                                const usd_scene_import::Vec3& sigma_s, double g, double eta,
                                OpenPbrSubsurface* out);

}  // namespace usd_pbrt

#endif  // USD_PBRT_MATERIALS_H
