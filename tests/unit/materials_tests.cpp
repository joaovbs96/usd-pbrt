// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// pbrt materials and textures to OpenPBR surface descriptions. Every expected
// value is derived in the test from pbrt-v4's definition of the material.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "pbrt/geometry.h"
#include "pbrt/materials.h"
#include "pbrt/metal_spectra.h"
#include "pbrt/parser.h"
#include "test_support.h"
#include "test_util.h"
#include "pbrt/coated_diffuse.h"
#include "usd_scene_import/io/conductor.h"
#include "usd_scene_import/io/microfacet.h"

using namespace usd_pbrt;
using namespace test_util;
using namespace usd_scene_import;

namespace {

struct Out {
  ConvertedMaterial material;
  std::vector<Dropped> dropped, approximated;
  Problems problems;
  SurfaceSpec* spec() { return &material.spec; }
};

// Converts the material called `name` (default "m") of the scene `world`.
Out Convert(const std::string& world, const std::string& name = "m",
            MaterialOptions options = MaterialOptions()) {
  Out out;
  const SceneDescription scene = ParseOk("WorldBegin\n" + world + "\n");
  out.dropped = scene.dropped;  // the parser's (spectrum files)
  GeometryReport report{&out.problems, &out.dropped, &out.approximated};
  MaterialConverter converter(scene, options, &report);
  const auto it = scene.named_materials.find(name);
  CHECK(it != scene.named_materials.end());
  if (it != scene.named_materials.end()) out.material = converter.Convert(it->second);
  return out;
}

std::string Make(const std::string& type, const std::string& params) {
  return "MakeNamedMaterial \"m\" \"string type\" \"" + type + "\" " + params;
}

Vec3 Color(const SurfaceSpec& spec, const char* name) {
  const SurfaceInput* in = spec.Find(name);
  CHECK(in != nullptr);
  CHECK(in && !in->value.texture);
  return in ? in->value.constant : Vec3{};
}

double Float(const SurfaceSpec& spec, const char* name) { return Color(spec, name)[0]; }

bool Has(const SurfaceSpec& spec, const char* name) { return spec.Find(name) != nullptr; }

TexturePtr TextureOf(const SurfaceSpec& spec, const char* name) {
  const SurfaceInput* in = spec.Find(name);
  CHECK(in != nullptr);
  return in ? in->value.texture : nullptr;
}

bool Mentions(const std::vector<Dropped>& list, const std::string& text) {
  for (const Dropped& d : list)
    if (d.what.find(text) != std::string::npos) return true;
  return false;
}

void CheckColor(const Vec3& got, const Vec3& want, double eps = 1e-6) {
  for (size_t i = 0; i < 3; ++i) CHECK_NEAR(got[i], want[i], eps);
}

// File names the converter may "find".
MaterialOptions Files(std::vector<std::string> existing) {
  MaterialOptions options;
  options.root_dir = "scene";
  options.file_exists = [existing](const std::string& path) {
    for (const std::string& e : existing)
      if (e == path) return true;
    return false;
  };
  return options;
}

}  // namespace

// ---------------------------------------------------------------- diffuse

TEST(DiffuseIsABaseColorWithoutASpecularLayer) {
  const Out o = Convert(Make("diffuse", "\"rgb reflectance\" [ 0.2 0.4 0.6 ]"));
  CHECK(o.material.supported);
  CheckColor(Color(o.material.spec, "base_color"), {0.2, 0.4, 0.6});
  // pbrt's diffuse BxDF is Lambertian only.
  CHECK_EQ(Float(o.material.spec, "specular_weight"), 0.0);
  CHECK(o.dropped.empty());
}

TEST(DiffuseDefaultsToReflectanceHalf) {
  const Out o = Convert(Make("diffuse", ""));
  CheckColor(Color(o.material.spec, "base_color"), {0.5, 0.5, 0.5});
}

TEST(ReflectanceAboveOneIsClampedAsPbrtDoes) {
  const Out o = Convert(Make("diffuse", "\"rgb reflectance\" [ 2 0.5 -1 ]"));
  CheckColor(Color(o.material.spec, "base_color"), {1, 0.5, 0});
}

TEST(ASampledSpectrumReflectanceIsReducedWithWhiteMapped) {
  // A flat spectrum of 0.5 is grey 0.5 (equal-energy white mapped to sRGB white),
  // within the tolerance of the visible band's edges.
  const Out o = Convert(Make("diffuse", "\"spectrum reflectance\" [ 300 0.5 900 0.5 ]"));
  const Vec3 c = Color(o.material.spec, "base_color");
  CheckColor(c, {0.5, 0.5, 0.5}, 0.02);
  CHECK(!o.approximated.empty());
  // Zero outside the samples: a band from 600 to 700 nm is red.
  const Out red = Convert(Make("diffuse", "\"spectrum reflectance\" [ 600 1 700 1 ]"));
  const Vec3 r = Color(red.material.spec, "base_color");
  CHECK(r[0] > 0.3 && r[2] < 0.05);
}

TEST(ASampledSpectrumReflectanceIsWeightedByD65) {
  // A flat spectrum is grey; a coloured one is its D65-weighted colour, not the
  // equal-energy division (which differs by a few percent per channel).
  Vec3 flat{};
  CHECK(ReflectanceSpectrumToRgb({300, 0.5, 900, 0.5}, &flat));
  CheckColor(flat, {0.5, 0.5, 0.5}, 2e-3);
  const std::vector<double> band = {400, 0.05, 500, 0.05, 550, 0.4, 600, 0.45, 700, 0.45};
  Vec3 d65{}, equal{};
  CHECK(ReflectanceSpectrumToRgb(band, &d65));
  CHECK(SpectrumPairsToRgb(band, &equal));
  double diff = 0;
  for (size_t i = 0; i < 3; ++i) diff += std::abs(d65[i] - equal[i]);
  CHECK(diff > 0.01);
  const Out o = Convert(Make("diffuse", "\"spectrum reflectance\" [ 400 0.05 500 0.05 550 0.4 "
                                       "600 0.45 700 0.45 ]"));
  CheckColor(Color(o.material.spec, "base_color"), d65, 1e-9);
  Vec3 bad{};
  CHECK(!ReflectanceSpectrumToRgb({500, 1}, &bad));
  CHECK(!ReflectanceSpectrumToRgb({600, 1, 500, 1}, &bad));
  CHECK(!ReflectanceSpectrumToRgb({500, -1, 600, 1}, &bad));
}

TEST(WrongParameterTypesAndNamedSpectraFallBackToTheDefault) {
  const Out f = Convert(Make("diffuse", "\"float reflectance\" 0.3"));
  CheckColor(Color(f.material.spec, "base_color"), {0.5, 0.5, 0.5});
  CHECK(Mentions(f.dropped, "reflectance"));
  const Out n = Convert(Make("diffuse", "\"spectrum reflectance\" \"metal-Cu-eta\""));
  CHECK(Mentions(n.dropped, "reflectance"));
}

// ---------------------------------------------------------- normal and bump maps

TEST(ANormalMapIsARawVectorImageThroughMaterialXNormalmap) {
  const Out o = Convert(Make("conductor", "\"string normalmap\" \"maps/n.png\""), "m",
                        Files({"scene/maps/n.png"}));
  const TexturePtr n = TextureOf(o.material.spec, "geometry_normal");
  CHECK(n && n->kind == TextureNode::Kind::kNormalMap);
  // pbrt applies the map at full strength: 2 rgb - 1, not rescaled.
  CHECK_EQ(n->scale, 1.0);
  const TexturePtr image = n->inputs[0];
  CHECK(image->kind == TextureNode::Kind::kImage);
  CHECK(image->channels == ImageChannels::kVector3);
  // Read as linear data, repeated, bilinear, at the surface's own uv (pbrt
  // ignores the material's texture mapping for its normal map).
  CHECK(image->image.color_space.empty());
  CHECK_EQ(image->image.wrap_u, std::string("periodic"));
  CHECK_EQ(image->image.wrap_v, std::string("periodic"));
  CHECK(!image->image.closest);
  CHECK(IsAbsolutePath(image->image.file));
  const std::string tail = "scene/maps/n.png";
  CHECK(image->image.file.size() >= tail.size() &&
        image->image.file.substr(image->image.file.size() - tail.size()) == tail);
  CHECK(o.dropped.empty());
  CHECK(o.approximated.empty());
}

TEST(ANormalMapIsFoundNextToTheFileThatNamesItAfterTheRootFolder) {
  const std::string scene = "WorldBegin\n" + Make("diffuse", "\"string normalmap\" \"n.png\"");
  Out out;
  ParseOptions parse;
  parse.base_dir = "scene/sub";
  const SceneDescription s = ParseOk(scene, nullptr, parse);
  GeometryReport report{&out.problems, &out.dropped, &out.approximated};
  MaterialConverter converter(s, Files({"scene/sub/n.png"}), &report);
  const ConvertedMaterial m = converter.Convert(s.named_materials.at("m"));
  const TexturePtr n = TextureOf(m.spec, "geometry_normal");
  CHECK(n && n->inputs[0]->image.file.find("scene/sub/n.png") != std::string::npos);
}

TEST(ACoatedMaterialAppliesItsNormalMapToTheCoatToo) {
  for (const char* type : {"coateddiffuse", "coatedconductor"}) {
    const Out o = Convert(Make(type, "\"string normalmap\" \"maps/n.png\""), "m",
                          Files({"scene/maps/n.png"}));
    const TexturePtr n = TextureOf(o.material.spec, "geometry_normal");
    CHECK(n && n->kind == TextureNode::Kind::kNormalMap);
    CHECK(TextureOf(o.material.spec, "geometry_coat_normal") == n);
  }
}

TEST(ACoatedMaterialAppliesItsBumpToTheCoatToo) {
  const Out o = Convert(
      "Texture \"h\" \"float\" \"imagemap\" \"string filename\" \"h.png\"\n" +
          Make("coateddiffuse", "\"texture displacement\" \"h\""),
      "m", Files({"scene/h.png"}));
  const TexturePtr n = TextureOf(o.material.spec, "geometry_normal");
  CHECK(n && n->kind == TextureNode::Kind::kBump);
  CHECK(TextureOf(o.material.spec, "geometry_coat_normal") == n);
}

TEST(ACoatedMaterialWithoutAMapHasNoCoatNormal) {
  for (const char* type : {"coateddiffuse", "coatedconductor"}) {
    const Out o = Convert(Make(type, ""));
    CHECK(!Has(o.material.spec, "geometry_normal"));
    CHECK(!Has(o.material.spec, "geometry_coat_normal"));
  }
}

TEST(AnUncoatedMaterialSetsNoCoatNormal) {
  const Out o = Convert(Make("conductor", "\"string normalmap\" \"maps/n.png\""), "m",
                        Files({"scene/maps/n.png"}));
  CHECK(Has(o.material.spec, "geometry_normal"));
  CHECK(!Has(o.material.spec, "geometry_coat_normal"));
}

TEST(AMissingNormalMapFileIsDroppedAndTheSurfaceKeepsItsNormals) {
  const Out o = Convert(Make("diffuse", "\"string normalmap\" \"gone.png\""), "m", Files({}));
  CHECK(!Has(o.material.spec, "geometry_normal"));
  CHECK(Mentions(o.dropped, "not found"));
}

TEST(ATextureDisplacementIsAMaterialXBumpOfTheHeightTimesTheBumpScale) {
  const Out o = Convert(
      "Texture \"h\" \"float\" \"imagemap\" \"string filename\" \"h.png\" \"float scale\" 0.02\n" +
          Make("dielectric", "\"texture displacement\" \"h\""),
      "m", Files({"scene/h.png"}));
  const TexturePtr n = TextureOf(o.material.spec, "geometry_normal");
  CHECK(n && n->kind == TextureNode::Kind::kBump);
  // The height is pbrt's displacement in scene units (the texture's own scale
  // multiplies it) times the shape's per-face 16 / |dp/du|, which turns pbrt's
  // slope per scene unit into MaterialX's slope per uv unit / 16.
  CHECK_EQ(n->scale, 1.0);
  const TexturePtr height = n->inputs[0];
  CHECK(height->kind == TextureNode::Kind::kBinary && height->op == TextureNode::Op::kMultiply);
  CHECK(height->inputs[1]->kind == TextureNode::Kind::kPrimvar);
  CHECK(height->inputs[1]->primvar == kBumpScalePrimvar);
  CHECK(UsesBumpScale(o.material.spec));
  const TexturePtr texture = height->inputs[0];
  CHECK(texture->kind == TextureNode::Kind::kBinary && texture->op == TextureNode::Op::kMultiply);
  CHECK(texture->inputs[0]->kind == TextureNode::Kind::kImage);
  CHECK_NEAR(texture->inputs[1]->value[0], 0.02, 1e-12);
  CHECK(o.dropped.empty());
  CHECK(Mentions(o.approximated, "bump"));
}

TEST(AConstantDisplacementLeavesTheNormal) {
  const Out o = Convert(Make("diffuse", "\"float displacement\" 0.1"));
  CHECK(!Has(o.material.spec, "geometry_normal"));
  CHECK(Mentions(o.approximated, "constant displacement"));
  CHECK(o.dropped.empty());
}

TEST(TheNormalMapWinsOverDisplacementAsInPbrt) {
  const Out o = Convert("Texture \"h\" \"float\" \"constant\" \"float value\" 0.5\n" +
                            Make("diffuse", "\"texture displacement\" \"h\" "
                                            "\"string normalmap\" \"n.png\""));
  const TexturePtr n = TextureOf(o.material.spec, "geometry_normal");
  CHECK(n && n->kind == TextureNode::Kind::kNormalMap);
  CHECK(Mentions(o.approximated, "displacement is not used"));
}

TEST(MixAndInterfaceIgnoreTheirOwnMapsButMixedMaterialsKeepTheirs) {
  const Out o = Convert(
      Make("diffuse", "\"string normalmap\" \"n.png\"") + "\n" +
          "MakeNamedMaterial \"g\" \"string type\" \"conductor\"\n" +
          "MakeNamedMaterial \"x\" \"string type\" \"mix\" \"string materials\" [ \"m\" \"g\" ] "
          "\"string normalmap\" \"other.png\" \"float displacement\" 1",
      "x");
  const SurfaceSpec& spec = o.material.spec;
  CHECK(spec.mix != nullptr);
  CHECK(!Has(spec, "geometry_normal"));
  const SurfaceInput* bg = spec.mix->bg.Find("geometry_normal");
  CHECK(bg && bg->value.texture->inputs[0]->image.file == "n.png");
  CHECK(spec.mix->fg.Find("geometry_normal") == nullptr);
  CHECK(Mentions(o.approximated, "pbrt ignores it"));
  const Out i = Convert(Make("interface", "\"string normalmap\" \"n.png\""));
  CHECK(!Has(i.material.spec, "geometry_normal"));
  CHECK(Mentions(i.approximated, "interface"));
}

// -------------------------------------------------------------- roughness

TEST(RemappedRoughnessGivesOpenPbrRoughnessAsFourthRoot) {
  // pbrt RoughnessToAlpha(r) = sqrt(r); OpenPBR alpha = roughness^2, so
  // roughness = r^(1/4): 0.04 -> alpha 0.2 -> roughness 0.4472.
  const Out o = Convert(Make("dielectric", "\"float roughness\" 0.04"));
  CHECK_NEAR(Float(o.material.spec, "specular_roughness"), std::pow(0.04, 0.25), 1e-9);
  CHECK(!Has(o.material.spec, "specular_roughness_anisotropy"));
}

TEST(UnmappedRoughnessIsAlphaItself) {
  const Out o = Convert(
      Make("dielectric", "\"float roughness\" 0.04 \"bool remaproughness\" false"));
  CHECK_NEAR(Float(o.material.spec, "specular_roughness"), 0.2, 1e-9);
}

TEST(UAndVRoughnessGiveAnisotropy) {
  const Out o = Convert(Make("conductor",
                             "\"float uroughness\" 0.16 \"float vroughness\" 0.01 "
                             "\"bool remaproughness\" false"));
  // alphas 0.16 and 0.01 (OpenPBR's mapping): roughness ((0.16^2 + 0.01^2) / 2)^(1/4),
  // anisotropy 1 - 0.01 / 0.16.
  CHECK_NEAR(Float(o.material.spec, "specular_roughness"), std::pow((0.0256 + 0.0001) / 2, 0.25),
             1e-6);
  CHECK_NEAR(Float(o.material.spec, "specular_roughness_anisotropy"), 1 - 0.01 / 0.16, 1e-9);
  CHECK(o.approximated.empty());
}

TEST(AnisotropyAlongVIsNotedAsApproximate) {
  const Out o = Convert(Make("conductor",
                             "\"float uroughness\" 0.01 \"float vroughness\" 0.16 "
                             "\"bool remaproughness\" false"));
  CHECK(Mentions(o.approximated, "wrong way"));
}

TEST(UvRoughnessOverridesThePlainValue) {
  const Out o = Convert(Make("dielectric",
                             "\"float roughness\" 0.5 \"float uroughness\" 0.1 "
                             "\"float vroughness\" 0.1 \"bool remaproughness\" false"));
  CHECK_NEAR(Float(o.material.spec, "specular_roughness"), std::sqrt(0.1), 1e-9);
}

TEST(AFloatTextureRoughnessBecomesAPowerOfTheTexture) {
  const Out o = Convert(
      "Texture \"r\" \"float\" \"constant\" \"float value\" 0.0625\n" +
      Make("dielectric", "\"texture roughness\" \"r\""));
  const TexturePtr t = TextureOf(o.material.spec, "specular_roughness");
  CHECK(t && t->kind == TextureNode::Kind::kBinary && t->op == TextureNode::Op::kPower);
  // Remapped: alpha = sqrt(r), roughness = sqrt(alpha) = r^(1/4).
  CHECK_NEAR(t->inputs[1]->value[0], 0.25, 1e-12);
}

// ------------------------------------------------------------- dielectrics

TEST(DielectricIsFullTransmissionWithItsIndex) {
  const Out o = Convert(Make("dielectric", "\"float eta\" 1.33"));
  CHECK_EQ(Float(o.material.spec, "transmission_weight"), 1.0);
  CHECK_NEAR(Float(o.material.spec, "specular_ior"), 1.33, 1e-12);
  CHECK_EQ(Float(o.material.spec, "specular_roughness"), 0.0);
  CHECK(!Has(o.material.spec, "geometry_thin_walled"));
}

TEST(DielectricDefaultIndexIsOnePointFive) {
  CHECK_NEAR(Float(Convert(Make("dielectric", "")).material.spec, "specular_ior"), 1.5, 1e-12);
}

TEST(NamedGlassIsReducedToOneIndex) {
  const Out o = Convert(Make("dielectric", "\"spectrum eta\" \"glass-BK7\""));
  CHECK_NEAR(Float(o.material.spec, "specular_ior"), 1.5168, 1e-9);
  CHECK(Mentions(o.approximated, "glass-BK7"));
  double eta = 0;
  for (const char* name : {"glass-BAF10", "glass-FK51A", "glass-LASF9", "glass-F5", "glass-F10",
                           "glass-F11"})
    CHECK(NamedGlassIor(name, &eta));
  // pbrt's glass-F5 is SF5 (its table gives 1.67254 at 589.3 nm), not Schott F5 (1.6034).
  CHECK(NamedGlassIor("glass-F5", &eta));
  CHECK_NEAR(eta, 1.6727, 1e-9);
  CHECK(!NamedGlassIor("glass-X", &eta));
}

TEST(AnUnknownGlassNameFallsBackToTheDefaultIndex) {
  const Out o = Convert(Make("dielectric", "\"spectrum eta\" \"glass-X\""));
  CHECK_NEAR(Float(o.material.spec, "specular_ior"), 1.5, 1e-12);
  CHECK(Mentions(o.dropped, "eta"));
}

TEST(ASampledIndexIsReadAt589Nm) {
  // Linear between 500 nm (1.6) and 700 nm (1.4): 1.6 - 0.2 * (89 / 200).
  const Out o = Convert(Make("dielectric", "\"spectrum eta\" [ 500 1.6 700 1.4 ]"));
  CHECK_NEAR(Float(o.material.spec, "specular_ior"), 1.6 - 0.2 * 89.0 / 200.0, 1e-9);
}

TEST(ThinDielectricIsAThinWalledTransmissive) {
  const Out o = Convert(Make("thindielectric", "\"float eta\" 1.7"));
  CHECK_EQ(Float(o.material.spec, "transmission_weight"), 1.0);
  CHECK_NEAR(Float(o.material.spec, "specular_ior"), 1.7, 1e-12);
  CHECK(Float(o.material.spec, "geometry_thin_walled") == 1.0);
}

// -------------------------------------------------------------- conductors

TEST(ConductorFromRgbEtaAndKUsesF0AndTheF82Tint) {
  const Out o = Convert(Make("conductor",
                             "\"rgb eta\" [ 0.2 0.9 1.1 ] \"rgb k\" [ 3.9 2.4 2.1 ]"));
  CHECK_EQ(Float(o.material.spec, "base_metalness"), 1.0);
  ComplexIor ior;
  ior.eta = {0.2, 0.9, 1.1};
  ior.k = {3.9, 2.4, 2.1};
  CheckColor(Color(o.material.spec, "base_color"), ConductorF0(ior));
  CheckColor(Color(o.material.spec, "specular_color"), ConductorF82Tint(ior));
}

TEST(ConductorDefaultIsCopper) {
  const Out o = Convert(Make("conductor", ""));
  std::vector<double> eta, k;
  CHECK(PbrtMetalSpectrum("metal-Cu-eta", &eta) && PbrtMetalSpectrum("metal-Cu-k", &k));
  Vec3 f0, tint;
  CHECK(SpectralConductorInputs(eta, k, 1.0, &f0, &tint));
  CheckColor(Color(o.material.spec, "base_color"), f0, 1e-12);
  CheckColor(Color(o.material.spec, "specular_color"), tint, 1e-12);
}

TEST(NamedMetalSpectraAreEvaluatedPerWavelength) {
  const Out o = Convert(Make("conductor",
                             "\"spectrum eta\" \"metal-Au-eta\" \"spectrum k\" \"metal-Au-k\""));
  std::vector<double> eta, k;
  CHECK(PbrtMetalSpectrum("metal-Au-eta", &eta) && PbrtMetalSpectrum("metal-Au-k", &k));
  Vec3 f0, tint;
  CHECK(SpectralConductorInputs(eta, k, 1.0, &f0, &tint));
  const Vec3 base = Color(o.material.spec, "base_color");
  CheckColor(base, f0, 1e-12);
  CheckColor(Color(o.material.spec, "specular_color"), tint, 1e-12);
  // pbrt renders gold head-on as about (1.02, 0.78, 0.34) in linear Rec. 709
  // under a white light; the Fresnel term of per-channel averaged indices gave
  // a paler (0.97, 0.80, 0.32).
  CHECK_NEAR(base[0], 1.0, 1e-9);
  CHECK_NEAR(base[1], 0.784, 0.01);
  CHECK_NEAR(base[2], 0.343, 0.01);
  CHECK(o.dropped.empty());
  const Out bad = Convert(Make("conductor", "\"spectrum eta\" \"metal-Pb-eta\""));
  CHECK(Mentions(bad.dropped, "eta"));
}

TEST(SampledConductorSpectraAreEvaluatedPerWavelength) {
  // A flat index of 1.5 with no absorption is a dielectric: F0 = 0.04 and the
  // tint brings Schlick's curve to the dielectric Fresnel term at cos = 1/7.
  const Out o = Convert(Make("conductor",
                             "\"spectrum eta\" [ 300 1.5 800 1.5 ] \"spectrum k\" [ 300 0 800 0 ]"));
  CheckColor(Color(o.material.spec, "base_color"), {0.04, 0.04, 0.04}, 1e-6);
  const double mu = 1.0 / 7.0;
  const double schlick = 0.04 + 0.96 * std::pow(1 - mu, 5.0);
  const double t = ConductorFresnel(mu, 1.5, 0) / schlick;
  CheckColor(Color(o.material.spec, "specular_color"), {t, t, t}, 1e-6);
  CHECK(o.dropped.empty());
}

TEST(ConductorWhoseEdgeTintWouldExceedOneMatchesTheExactAlbedo) {
  // eta 0.24873, k 0.3074: F0 0.398, but the reflectance is above 0.9 beyond
  // about 60 degrees, so the F82 tint would be 1.39. The tint is 1 and F0 gives
  // the exact albedo (0.658; the exact F0 would give 0.427). RGB indices and a
  // flat spectrum (D65-weighted to the same value) agree.
  const double albedo = ConductorAlbedo(0.24873, 0.3074);
  for (const char* params :
       {"\"rgb eta\" [ 0.24873 0.24873 0.24873 ] \"rgb k\" [ 0.3074 0.3074 0.3074 ]",
        "\"spectrum eta\" [ 300 0.24873 800 0.24873 ] \"spectrum k\" [ 300 0.3074 800 0.3074 ]"}) {
    const Out o = Convert(Make("conductor", params));
    const Vec3 base = Color(o.material.spec, "base_color");
    CheckColor(Color(o.material.spec, "specular_color"), {1, 1, 1}, 1e-9);
    for (size_t i = 0; i < 3; ++i) {
      CHECK_NEAR(base[i] + (1 - base[i]) / 21, albedo, 1e-4);
      CHECK_NEAR(base[i], 0.6406, 3e-4);
    }
  }
}

TEST(CoatedGoldTakesItsColourAtTheRefractedAngles) {
  // Under a coat of index 1.5 gold's indices are divided by 1.5, and pbrt's
  // conductor only sees the light refracted into the coat (cosines above about
  // 0.75). F0 stays the normal-incidence reflectance (not raised to the
  // albedo over all angles) and the edge tint is taken at the cosine refracted
  // from 1/7, which is below Schlick's value there.
  std::vector<double> eta, k;
  CHECK(PbrtMetalSpectrum("metal-Au-eta", &eta) && PbrtMetalSpectrum("metal-Au-k", &k));
  Vec3 f0, tint;
  CHECK(SpectralConductorInputs(eta, k, 1.5, &f0, &tint));
  CHECK(tint[1] < 0.95);
  CHECK(tint[2] < 0.6);
  CHECK(f0[2] > 0.2 && f0[2] < 0.25);
}

TEST(SpectralConductorRejectsBadSamples) {
  Vec3 f0, tint;
  CHECK(!SpectralConductorInputs({500, 1}, {400, 0, 700, 0}, 1, &f0, &tint));
  CHECK(!SpectralConductorInputs({600, 1, 500, 1}, {400, 0, 700, 0}, 1, &f0, &tint));
  CHECK(!SpectralConductorInputs({400, 1, 700, 1}, {400, -1, 700, 0}, 1, &f0, &tint));
}

TEST(ConductorReflectanceIsTheNormalIncidenceReflectance) {
  const Out o = Convert(Make("conductor", "\"rgb reflectance\" [ 0.9 0.6 0.3 ]"));
  // eta = 1 and k = 2 sqrt(r) / sqrt(1 - r) give F0 = r exactly. Below about
  // 0.5 the exact curve rises above Schlick's at cos = 1/7, which the F82 tint
  // cannot follow: blue (0.3) gets a tint of 1 and the F0 of the exact albedo.
  const Vec3 base = Color(o.material.spec, "base_color");
  const Vec3 tint = Color(o.material.spec, "specular_color");
  CHECK_NEAR(base[0], 0.9, 1e-9);
  CHECK_NEAR(base[1], 0.6, 1e-9);
  const double k = ExtinctionFromReflectance({0.3, 0.3, 0.3})[0];
  CHECK_NEAR(base[2], SchlickF0ForAlbedo(ConductorAlbedo(1, k), 0.3), 1e-9);
  CHECK(base[2] > 0.3);
  CHECK_NEAR(tint[2], 1, 0);
  for (double t : tint) CHECK(t >= 0 && t <= 1);
}

TEST(AConductorTextureReflectanceDrivesTheBaseColor) {
  const Out o = Convert("Texture \"t\" \"spectrum\" \"constant\" \"rgb value\" [ 0.5 0.5 0.5 ]\n" +
                        Make("conductor", "\"texture reflectance\" \"t\""));
  CHECK(TextureOf(o.material.spec, "base_color") != nullptr);
}

// ---------------------------------------------------------- coated diffuse

TEST(CoatedDiffuseMatchesTheAlbedoThroughTheBaseColor) {
  const Out o = Convert(Make("coateddiffuse",
                             "\"rgb reflectance\" [ 0.5 0.25 0.1 ] \"float roughness\" 0 "
                             "\"float thickness\" 0.01 \"integer maxdepth\" 10"));
  const Vec3 expected = MatchCoatedDiffuseBaseColor({0.5, 0.25, 0.1}, 1.5, 0.0, 0.01, 10, nullptr);
  CheckColor(Color(o.material.spec, "base_color"), expected, 1e-9);
  CHECK_EQ(Float(o.material.spec, "specular_weight"), 0.0);
  CHECK_EQ(Float(o.material.spec, "coat_weight"), 1.0);
  CHECK_NEAR(Float(o.material.spec, "coat_ior"), 1.5, 1e-12);
  CHECK_EQ(Float(o.material.spec, "coat_roughness"), 0.0);
  CHECK(Mentions(o.approximated, "coateddiffuse"));
}

TEST(CoatedDiffuseRoughnessAndIndexGoToTheCoat) {
  const Out o = Convert(Make("coateddiffuse",
                             "\"float roughness\" 0.04 \"bool remaproughness\" false "
                             "\"float eta\" 1.7 \"rgb reflectance\" [ 0 0 0 ]"));
  CHECK_NEAR(Float(o.material.spec, "coat_roughness"), 0.2, 1e-9);
  CHECK_NEAR(Float(o.material.spec, "coat_ior"), 1.7, 1e-12);
  // A black base keeps only the small offset between the two coats' own
  // reflection (pbrt's interface against OpenPBR's analytic coat albedo).
  const Vec3 expected = MatchCoatedDiffuseBaseColor({0, 0, 0}, 1.7, 0.04, 0.01, 10, nullptr);
  CheckColor(Color(o.material.spec, "base_color"), expected, 1e-9);
  CHECK(expected[0] < 0.05);
}

TEST(CoatedDiffuseScatteringMediumIsDropped) {
  const Out o = Convert(Make("coateddiffuse", "\"rgb albedo\" [ 0.5 0.5 0.5 ] \"float g\" 0.3"));
  CHECK(Mentions(o.dropped, "scattering"));
  // A zero albedo is no medium at all.
  CHECK(Convert(Make("coateddiffuse", "\"rgb albedo\" [ 0 0 0 ]")).dropped.empty());
}

TEST(CoatedDiffuseTexturedReflectanceBuildsTheSeriesAsNodes) {
  const Out o = Convert("Texture \"t\" \"spectrum\" \"constant\" \"rgb value\" [ 0.5 0.5 0.5 ]\n" +
                        Make("coateddiffuse", "\"texture reflectance\" \"t\""));
  const TexturePtr t = TextureOf(o.material.spec, "base_color");
  // The result is clamped: min(max(d / denominator, 0), 1).
  CHECK(t && t->kind == TextureNode::Kind::kBinary && t->op == TextureNode::Op::kMin);
}

namespace {
// The value of a texture graph of constants and binary operations, per channel.
Vec3 EvaluateConstantGraph(const TexturePtr& t) {
  if (t->kind == TextureNode::Kind::kConstant)
    return t->type == ValueType::kFloat ? Vec3{t->value[0], t->value[0], t->value[0]} : t->value;
  CHECK(t->kind == TextureNode::Kind::kBinary);
  const Vec3 a = EvaluateConstantGraph(t->inputs[0]), b = EvaluateConstantGraph(t->inputs[1]);
  Vec3 out{};
  for (int i = 0; i < 3; ++i) {
    switch (t->op) {
      case TextureNode::Op::kAdd: out[i] = a[i] + b[i]; break;
      case TextureNode::Op::kSubtract: out[i] = a[i] - b[i]; break;
      case TextureNode::Op::kMultiply: out[i] = a[i] * b[i]; break;
      case TextureNode::Op::kDivide: out[i] = a[i] / b[i]; break;
      case TextureNode::Op::kPower: out[i] = std::pow(a[i], b[i]); break;
      case TextureNode::Op::kMin: out[i] = std::min(a[i], b[i]); break;
      case TextureNode::Op::kMax: out[i] = std::max(a[i], b[i]); break;
    }
  }
  return out;
}

Vec3 TexturedCoatedDiffuseBase(const std::string& texture) {
  const Out o = Convert(texture + "\n" + Make("coateddiffuse", "\"texture reflectance\" \"t\""));
  const TexturePtr t = TextureOf(o.material.spec, "base_color");
  CHECK(t != nullptr);
  return EvaluateConstantGraph(t);
}
}  // namespace

TEST(CoatedDiffuseTexturedReflectanceSaturatesAtOne) {
  // pbrt clamps a reflectance scaled above 1 (here 0.8 x 1.5) to 1 before
  // its layered walk, so the base colour is that of a reflectance of 1, below
  // OpenPBR's 1 because the coat's interreflection brightens it.
  const Vec3 one = TexturedCoatedDiffuseBase(
      "Texture \"t\" \"spectrum\" \"constant\" \"rgb value\" [ 1 1 1 ]");
  const Vec3 scaled = TexturedCoatedDiffuseBase(
      "Texture \"t\" \"spectrum\" \"scale\" \"rgb tex\" [ 0.8 0.8 0.8 ] \"float scale\" 1.5");
  CheckColor(scaled, one, 1e-12);
  CHECK(one[0] < 0.95);
  // The textured series agrees with the constant match below 1.
  const Vec3 half = TexturedCoatedDiffuseBase(
      "Texture \"t\" \"spectrum\" \"constant\" \"rgb value\" [ 0.5 0.5 0.5 ]");
  CheckColor(half, MatchCoatedDiffuseBaseColor({0.5, 0.5, 0.5}, 1.5, 0.0, 0.01, 10, nullptr), 1e-3);
}

// ------------------------------------------------------- coated conductor

TEST(CoatedConductorDividesTheConductorIndexByTheCoatings) {
  const Out o = Convert(Make("coatedconductor",
                             "\"rgb conductor.eta\" [ 3 3 3 ] \"rgb conductor.k\" [ 0 0 0 ] "
                             "\"float interface.eta\" 1.5"));
  // pbrt: eta / 1.5 = 2, so F0 = ((2 - 1) / (2 + 1))^2 = 1/9.
  CheckColor(Color(o.material.spec, "base_color"), {1.0 / 9, 1.0 / 9, 1.0 / 9}, 1e-9);
  CHECK_EQ(Float(o.material.spec, "base_metalness"), 1.0);
  CHECK_EQ(Float(o.material.spec, "coat_weight"), 1.0);
  CHECK_NEAR(Float(o.material.spec, "coat_ior"), 1.5, 1e-12);
}

namespace {
// The alpha of pbrt's coated conductor lobe seen from outside (the converter's
// fit to a Monte Carlo of pbrt's walk) and of OpenPBR's coat-roughened metal.
double PbrtCoatedLobeAlpha(double eta, double a_cond, double a_coat) {
  return std::pow(std::pow(eta * a_cond, 1.5) + std::pow(0.88 * (eta - 1) * a_coat, 1.5),
                  1 / 1.5);
}
double OpenPbrRoughenedAlpha(const SurfaceSpec& spec) {
  const double rs = Float(spec, "specular_roughness"), rc = Float(spec, "coat_roughness");
  return std::sqrt(std::pow(rs, 4) + 2 * std::pow(rc, 4));
}
}  // namespace

TEST(CoatedConductorHasTwoRoughnesses) {
  // A rough conductor under a smoother coat: the coat keeps pbrt's roughness
  // and the specular roughness gives the roughened metal pbrt's lobe width.
  const Out o = Convert(Make("coatedconductor",
                             "\"float interface.roughness\" 0.09 \"float conductor.roughness\" 0.3 "
                             "\"bool interface.remaproughness\" false "
                             "\"bool conductor.remaproughness\" false"));
  CHECK_NEAR(Float(o.material.spec, "coat_roughness"), std::sqrt(0.09), 1e-9);
  CHECK_NEAR(OpenPbrRoughenedAlpha(o.material.spec), PbrtCoatedLobeAlpha(1.5, 0.3, 0.09), 1e-9);
  CHECK(Float(o.material.spec, "specular_roughness") > std::sqrt(0.3));
}

TEST(CoatedConductorUnderARoughCoatStaysGlossy) {
  // pbrt-v4's killeroo-coated-gold: interface.roughness 0.02 over a conductor
  // of roughness 0.002 (both remapped: alpha = sqrt(roughness)). OpenPBR's coat
  // roughening with the coat's own roughness would widen the metal's lobe to
  // alpha sqrt(0.002 + 2 * 0.02) = 0.205, twice pbrt's: a satin look. The coat
  // roughness is lowered so the roughened metal has pbrt's width.
  const Out o = Convert(Make("coatedconductor",
                             "\"float interface.roughness\" 0.02 \"float conductor.roughness\" 0.002"));
  const double target = PbrtCoatedLobeAlpha(1.5, std::sqrt(0.002), std::sqrt(0.02));
  CHECK_NEAR(target, 0.1026, 5e-4);
  CHECK_NEAR(OpenPbrRoughenedAlpha(o.material.spec), target, 1e-9);
  CHECK_NEAR(Float(o.material.spec, "specular_roughness"), 0.0, 1e-12);
  CHECK(Float(o.material.spec, "coat_roughness") < std::pow(0.02, 0.25));
  // A smooth coat over a rough conductor (bmw-m6's rims): the conductor's lobe
  // is eta times as wide as seen from outside.
  const Out rim = Convert(Make("coatedconductor",
                               "\"float interface.roughness\" 0 \"float conductor.roughness\" 0.05"));
  CHECK_NEAR(Float(rim.material.spec, "coat_roughness"), 0.0, 1e-12);
  CHECK_NEAR(OpenPbrRoughenedAlpha(rim.material.spec), 1.5 * std::sqrt(0.05), 1e-9);
}

TEST(CoatedConductorTintIsTakenAtTheRefractedCosine) {
  const Out o = Convert(Make("coatedconductor",
                             "\"rgb conductor.eta\" [ 3 3 3 ] \"rgb conductor.k\" [ 2 2 2 ] "
                             "\"float interface.eta\" 1.5"));
  ComplexIor ior;
  ior.eta = {2, 2, 2};
  ior.k = {2 / 1.5, 2 / 1.5, 2 / 1.5};
  const double f0 = ConductorF0(ior)[0];
  const double mu = 1.0 / 7.0, inside = std::sqrt(1 - (1 - mu * mu) / 2.25);
  const double tint = ConductorFresnel(inside, 2, 2 / 1.5) / (f0 + (1 - f0) * std::pow(1 - mu, 5));
  CheckColor(Color(o.material.spec, "base_color"), {f0, f0, f0}, 1e-9);
  CheckColor(Color(o.material.spec, "specular_color"), {tint, tint, tint}, 1e-9);
  // An uncoated conductor keeps the tint at 1/7 itself.
  const Out plain = Convert(Make("conductor", "\"rgb eta\" [ 2 2 2 ] \"rgb k\" [ 1.3333333333 1.3333333333 1.3333333333 ]"));
  CHECK(Color(plain.material.spec, "specular_color")[0] > tint);
}

TEST(CoatedConductorDefaultsAreCopperUnderAClearCoat) {
  const Out o = Convert(Make("coatedconductor", ""));
  std::vector<double> eta, k;
  CHECK(PbrtMetalSpectrum("metal-Cu-eta", &eta) && PbrtMetalSpectrum("metal-Cu-k", &k));
  Vec3 f0, tint;
  CHECK(SpectralConductorInputs(eta, k, 1.5, &f0, &tint));
  CheckColor(Color(o.material.spec, "base_color"), f0, 1e-9);
  CheckColor(Color(o.material.spec, "specular_color"), tint, 1e-9);
  // Under the coating the indices are divided by 1.5: a darker F0 than in air.
  Vec3 air, air_tint;
  CHECK(SpectralConductorInputs(eta, k, 1.0, &air, &air_tint));
  for (size_t i = 0; i < 3; ++i) CHECK(f0[i] < air[i]);
}

namespace {
// Evaluates a texture graph made of constants and binary operations.
double EvalGraph(const TexturePtr& t) {
  using Op = TextureNode::Op;
  if (t->kind == TextureNode::Kind::kConstant) return t->value[0];
  CHECK(t->kind == TextureNode::Kind::kBinary);
  const double a = EvalGraph(t->inputs[0]), b = EvalGraph(t->inputs[1]);
  switch (t->op) {
    case Op::kAdd: return a + b;
    case Op::kSubtract: return a - b;
    case Op::kMultiply: return a * b;
    case Op::kDivide: return a / b;
    case Op::kPower: return std::pow(a, b);
    case Op::kMin: return std::min(a, b);
    case Op::kMax: return std::max(a, b);
  }
  return 0;
}
}  // namespace

TEST(CoatedConductorRoughnessTexturesGetTheSameFit) {
  const Out o = Convert(
      "Texture \"r\" \"float\" \"constant\" \"float value\" 0.002\n" +
      Make("coatedconductor", "\"float interface.roughness\" 0.02 \"texture conductor.roughness\" \"r\""));
  const TexturePtr rs = TextureOf(o.material.spec, "specular_roughness");
  const TexturePtr rc = TextureOf(o.material.spec, "coat_roughness");
  CHECK(rs != nullptr && rc != nullptr);
  const double a = std::sqrt(std::pow(EvalGraph(rs), 4) + 2 * std::pow(EvalGraph(rc), 4));
  CHECK_NEAR(a, PbrtCoatedLobeAlpha(1.5, std::sqrt(0.002), std::sqrt(0.02)), 1e-9);
}

TEST(CoatedConductorTexturedReflectanceUsesTheDividedIndexToo) {
  for (double r : {0.5, 0.9, 1.0}) {
    const Out o = Convert("Texture \"t\" \"spectrum\" \"constant\" \"rgb value\" [ " +
                          std::to_string(r) + " " + std::to_string(r) + " " + std::to_string(r) +
                          " ]\n" +
                          Make("coatedconductor", "\"texture reflectance\" \"t\""));
    const TexturePtr t = TextureOf(o.material.spec, "base_color");
    CHECK(t != nullptr);
    const double rc = std::min(r, 0.9999);
    const Vec3 k = ExtinctionFromReflectance({rc, rc, rc});
    ComplexIor ior;
    ior.eta = {1 / 1.5, 1 / 1.5, 1 / 1.5};
    ior.k = {k[0] / 1.5, k[1] / 1.5, k[2] / 1.5};
    CHECK_NEAR(EvalGraph(t), ConductorF0(ior)[0], 1e-6);
  }
  // A plain conductor has no coating: the texture is F0 itself.
  const Out plain = Convert("Texture \"t\" \"spectrum\" \"constant\" \"rgb value\" [ 0.5 0.5 0.5 ]\n" +
                            Make("conductor", "\"texture reflectance\" \"t\""));
  CHECK_NEAR(EvalGraph(TextureOf(plain.material.spec, "base_color")), 0.5, 1e-12);
}

TEST(CoatedConductorReflectanceUsesTheDividedIndexToo) {
  const Out o = Convert(Make("coatedconductor", "\"rgb reflectance\" [ 0.8 0.8 0.8 ]"));
  const Vec3 k = ExtinctionFromReflectance({0.8, 0.8, 0.8});
  ComplexIor ior;
  ior.eta = {1 / 1.5, 1 / 1.5, 1 / 1.5};
  ior.k = {k[0] / 1.5, k[1] / 1.5, k[2] / 1.5};
  const Vec3 expected = ConductorF0(ior);
  CheckColor(Color(o.material.spec, "base_color"), expected, 1e-9);
}

// ------------------------------------------------------ diffuse transmission

TEST(DiffuseTransmissionDefaultsSplitHalfAndHalf) {
  const Out o = Convert(Make("diffusetransmission", ""));
  // R = T = 0.25: S = R + T = 0.5 (OpenPBR's thin-walled mode), no anisotropy.
  CheckColor(Color(o.material.spec, "subsurface_color"), {0.5, 0.5, 0.5}, 1e-9);
  CHECK_EQ(Float(o.material.spec, "subsurface_scatter_anisotropy"), 0.0);
  CHECK_EQ(Float(o.material.spec, "subsurface_weight"), 1.0);
  CHECK(Float(o.material.spec, "geometry_thin_walled") == 1.0);
}

TEST(DiffuseTransmissionRatioBecomesTheScatterAnisotropy) {
  const Out o = Convert(Make("diffusetransmission",
                             "\"rgb reflectance\" [ 0.1 0.1 0.1 ] \"rgb transmittance\" [ 0.3 0.3 0.3 ]"));
  CHECK_NEAR(Float(o.material.spec, "subsurface_scatter_anisotropy"), 0.5, 1e-9);  // (0.3 - 0.1) / 0.4
  CHECK_NEAR(Color(o.material.spec, "subsurface_color")[0], 0.4, 1e-9);
}

TEST(DiffuseTransmissionScaleMultipliesBoth) {
  const Out o = Convert(Make("diffusetransmission",
                             "\"rgb reflectance\" [ 0.2 0.2 0.2 ] \"rgb transmittance\" [ 0.2 0.2 0.2 ] "
                             "\"float scale\" 2"));
  // 2 * 0.2 each, so S = 0.8.
  CHECK_NEAR(Color(o.material.spec, "subsurface_color")[0], 0.8, 1e-9);
}

TEST(DiffuseTransmissionIsMarkedApproximate) {
  CHECK(Mentions(Convert(Make("diffusetransmission", "")).approximated, "thin-walled"));
}

// --------------------------------------------------- mix, interface, others

TEST(MixBlendsTwoNamedMaterialsByAmount) {
  const Out o = Convert(
      "MakeNamedMaterial \"a\" \"string type\" \"diffuse\" \"rgb reflectance\" [ 1 0 0 ]\n"
      "MakeNamedMaterial \"b\" \"string type\" \"diffuse\" \"rgb reflectance\" [ 0 0 1 ]\n" +
      Make("mix", "\"string materials\" [ \"a\" \"b\" ] \"float amount\" 0.3"));
  CHECK(o.material.spec.mix != nullptr);
  const SurfaceMix& mix = *o.material.spec.mix;
  // pbrt: amount 0 is materials[0] and 1 is materials[1]; MaterialX mix is bg then fg.
  CheckColor(Color(mix.bg, "base_color"), {1, 0, 0});
  CheckColor(Color(mix.fg, "base_color"), {0, 0, 1});
  CHECK_NEAR(mix.amount.constant[0], 0.3, 1e-12);
  CHECK(o.dropped.empty());
}

TEST(MixDefaultAmountIsOneHalfAndUnknownMaterialsAreGrey) {
  const Out o = Convert("MakeNamedMaterial \"a\" \"string type\" \"diffuse\"\n" +
                        Make("mix", "\"string materials\" [ \"a\" \"missing\" ]"));
  CHECK_NEAR(o.material.spec.mix->amount.constant[0], 0.5, 1e-12);
  CHECK(Mentions(o.dropped, "not defined"));
  CheckColor(Color(o.material.spec.mix->fg, "base_color"), {0.5, 0.5, 0.5});
}

TEST(MixOfAMaterialWithItselfIsStopped) {
  const Out o = Convert(Make("mix", "\"string materials\" [ \"m\" \"m\" ]"));
  CHECK(Mentions(o.dropped, "mixes itself"));
}

TEST(InterfaceIsInvisible) {
  const Out o = Convert(Make("interface", ""));
  CHECK(o.material.is_interface);
  CHECK_EQ(Float(o.material.spec, "geometry_opacity"), 0.0);
}

TEST(HairUnknownAndFilelessMeasuredAreDroppedToGrey) {
  for (const char* type : {"hair", "measured", "nonsense"}) {
    const Out o = Convert(Make(type, ""));
    CHECK(!o.material.supported);
    CHECK(Mentions(o.dropped, type));
    CheckColor(Color(o.material.spec, "base_color"), {0.5, 0.5, 0.5});
  }
}

namespace {

// A tensor file (the RGL tabulated BSDF format) with the fields pbrt's measured
// material reads: two wavelengths, three incident elevations whose flat
// reflectance grids hold `albedo[t]` on average (the albedo the table means),
// and an isotropic NDF of GGX width `alpha` (alpha 0: a constant distribution).
std::string TensorFile(const std::vector<double>& albedo, double alpha) {
  struct F {
    std::string name;
    std::vector<uint64_t> shape;
    std::vector<float> values;
  };
  const double pi = 3.14159265358979323846;
  std::vector<F> fields;
  fields.push_back({"theta_i", {3}, {0.0f, 1.2f, 1.5707964f}});
  fields.push_back({"wavelengths", {2}, {360.0f, 830.0f}});
  F spectra{"spectra", {1, 3, 2, 4, 4}, {}};
  for (size_t t = 0; t < 3; ++t)
    for (size_t i = 0; i < 2 * 16; ++i)
      // Half the cells hold 0.5 x and half 1.5 x: the mean is the albedo.
      spectra.values.push_back(static_cast<float>(albedo[t] * (i % 2 ? 1.5 : 0.5)));
  fields.push_back(spectra);
  F ndf{"ndf", {2, 64}, {}};
  for (size_t r = 0; r < 2; ++r)
    for (size_t i = 0; i < 64; ++i) {
      const double u = i / 63.0, th = std::min(u * u * pi / 2, 1.5);
      double d = 1 / pi;
      if (alpha > 0) {
        const double c = std::cos(th), t2 = std::tan(th) * std::tan(th);
        d = alpha * alpha / (pi * std::pow(c, 4) * std::pow(alpha * alpha + t2, 2));
      }
      ndf.values.push_back(static_cast<float>(d * 3));  // an unnormalised table
    }
  fields.push_back(ndf);
  auto le = [](std::string* s, uint64_t v, int bytes) {
    for (int i = 0; i < bytes; ++i) s->push_back(static_cast<char>((v >> (8 * i)) & 0xff));
  };
  std::string header("tensor_file", 11);
  header.push_back('\0');
  header += std::string("\x01\x00", 2);
  le(&header, fields.size(), 4);
  size_t header_size = header.size();
  for (const F& f : fields) header_size += 2 + f.name.size() + 2 + 1 + 8 + 8 * f.shape.size();
  std::string data;
  for (const F& f : fields) {
    le(&header, f.name.size(), 2);
    header += f.name;
    le(&header, f.shape.size(), 2);
    header.push_back(10);  // float32
    le(&header, header_size + data.size(), 8);
    for (uint64_t s : f.shape) le(&header, s, 8);
    for (float v : f.values) {
      uint32_t bits;
      std::memcpy(&bits, &v, 4);
      le(&data, bits, 4);
    }
  }
  return header + data;
}

MaterialOptions MeasuredFile(const std::string& bytes) {
  MaterialOptions options = Files({});
  options.reader = [bytes](const std::string& path, std::string* out, std::string*) {
    if (path != "scene/m.bsdf") return false;
    *out = bytes;
    return true;
  };
  return options;
}

Out ConvertMeasured(const std::vector<double>& albedo, double alpha) {
  return Convert(Make("measured", "\"string filename\" \"m.bsdf\""), "m",
                 MeasuredFile(TensorFile(albedo, alpha)));
}

}  // namespace

TEST(MeasuredWithAWideDistributionIsDiffuseInItsHeadOnAlbedo) {
  const Out o = ConvertMeasured({0.6, 0.65, 0.3}, 0);
  CHECK(o.material.supported);
  CHECK(Mentions(o.approximated, "measured"));
  CheckColor(Color(o.material.spec, "base_color"), {0.6, 0.6, 0.6}, 1e-3);
  CHECK_EQ(Float(o.material.spec, "specular_weight"), 0.0);
  CHECK(!Has(o.material.spec, "base_metalness"));
}

TEST(MeasuredGlossyWithFallingAlbedoIsAMetalOfItsPeakWidth) {
  const Out o = ConvertMeasured({0.7, 0.6, 0.1}, 0.05);
  CHECK(o.material.supported);
  CheckColor(Color(o.material.spec, "base_color"), {0.7, 0.7, 0.7}, 1e-3);
  CHECK_EQ(Float(o.material.spec, "base_metalness"), 1.0);
  // The table's NDF is GGX alpha 0.05; OpenPBR's roughness is sqrt(alpha).
  CHECK_NEAR(Float(o.material.spec, "specular_roughness"), std::sqrt(0.05), 0.01);
}

TEST(MeasuredGlossyWithRisingAlbedoIsADielectricOverItsBody) {
  const Out o = ConvertMeasured({0.3, 0.5, 0.1}, 0.1);
  CHECK(o.material.supported);
  // The head-on albedo less the 4% reflection of the dielectric's specular layer.
  const double body = (0.3 - 0.04) / 0.96;
  CheckColor(Color(o.material.spec, "base_color"), {body, body, body}, 1e-3);
  CHECK(!Has(o.material.spec, "base_metalness"));
  CHECK(!Has(o.material.spec, "specular_weight"));
  CHECK_NEAR(Float(o.material.spec, "specular_roughness"), std::sqrt(0.1), 0.01);
}

TEST(MeasuredFilesThatCannotBeUsedAreGrey) {
  // Missing, unreadable (no reader) and not a tensor file.
  const Out missing = Convert(Make("measured", "\"string filename\" \"other.bsdf\""), "m",
                              MeasuredFile(TensorFile({0.5, 0.5, 0.5}, 0)));
  const Out no_reader = Convert(Make("measured", "\"string filename\" \"m.bsdf\""));
  const Out garbage = Convert(Make("measured", "\"string filename\" \"m.bsdf\""), "m",
                              MeasuredFile("not a tensor"));
  for (const Out* o : {&missing, &no_reader, &garbage}) {
    CHECK(!o->material.supported);
    CHECK(Mentions(o->dropped, "measured"));
    CheckColor(Color(o->material.spec, "base_color"), {0.5, 0.5, 0.5});
  }
  CHECK(Mentions(garbage.dropped, "not a tensor file"));
}

TEST(UnusedParametersAreNotedNotDropped) {
  const Out o = Convert(Make("diffuse", "\"float madeup\" 1"));
  CHECK(Mentions(o.approximated, "madeup"));
  CHECK(o.dropped.empty());
}

TEST(EqualDefinitionsHaveEqualKeys) {
  const SceneDescription a = ParseOk(
      "WorldBegin\nMaterial \"diffuse\" \"rgb reflectance\" [ 0.1 0.2 0.3 ]\n"
      "Material \"diffuse\" \"rgb reflectance\" [ 0.1 0.2 0.3 ]\n"
      "Material \"diffuse\" \"rgb reflectance\" [ 0.1 0.2 0.4 ]\n");
  CHECK_EQ(MaterialConverter::Key(a.inline_materials[0]), MaterialConverter::Key(a.inline_materials[1]));
  CHECK(MaterialConverter::Key(a.inline_materials[0]) != MaterialConverter::Key(a.inline_materials[2]));
}

// ----------------------------------------------------------------- textures

TEST(ImageMapFileIsResolvedAgainstTheRootFolder) {
  const Out o = Convert("Texture \"t\" \"spectrum\" \"imagemap\" \"string filename\" \"tex/a.png\"\n" +
                            Make("diffuse", "\"texture reflectance\" \"t\""),
                        "m", Files({"scene/tex/a.png"}));
  const TexturePtr t = TextureOf(o.material.spec, "base_color");
  CHECK(t && t->kind == TextureNode::Kind::kImage);
  CHECK(t->image.file.size() >= 15 &&
        t->image.file.substr(t->image.file.size() - 15) == "scene/tex/a.png");
  CHECK(IsAbsolutePath(t->image.file));
  CHECK(o.dropped.empty());
}

TEST(AMissingImageFileDropsTheTextureAndUsesTheDefault) {
  const Out o = Convert("Texture \"t\" \"spectrum\" \"imagemap\" \"string filename\" \"gone.png\"\n" +
                            Make("diffuse", "\"texture reflectance\" \"t\""),
                        "m", Files({}));
  CheckColor(Color(o.material.spec, "base_color"), {0.5, 0.5, 0.5});
  CHECK(Mentions(o.dropped, "not found"));
}

TEST(WithoutFileAccessTheNameIsKeptAsWritten) {
  const Out o = Convert("Texture \"t\" \"spectrum\" \"imagemap\" \"string filename\" \"a.png\"\n" +
                        Make("diffuse", "\"texture reflectance\" \"t\""));
  CHECK_EQ(TextureOf(o.material.spec, "base_color")->image.file, std::string("a.png"));
}

TEST(ImageEncodingsMapToColourSpaces) {
  auto space = [](const std::string& file, const std::string& extra) {
    const Out o = Convert("Texture \"t\" \"spectrum\" \"imagemap\" \"string filename\" \"" + file +
                          "\" " + extra + "\n" + Make("diffuse", "\"texture reflectance\" \"t\""));
    return TextureOf(o.material.spec, "base_color")->image.color_space;
  };
  // pbrt: 8-bit images are sRGB unless the encoding says otherwise; float images are linear.
  CHECK_EQ(space("a.png", ""), std::string("srgb_texture"));
  CHECK_EQ(space("a.png", "\"string encoding\" \"linear\""), std::string("lin_rec709"));
  CHECK_EQ(space("a.png", "\"string encoding\" \"gamma 2.2\""), std::string("g22_rec709"));
  CHECK_EQ(space("a.png", "\"string encoding\" \"gamma 1.8\""), std::string("g18_rec709"));
  CHECK_EQ(space("a.exr", ""), std::string("lin_rec709"));
  CHECK_EQ(space("a.pfm", "\"string encoding\" \"sRGB\""), std::string("lin_rec709"));
  // Other 8-bit files go through stb_image, which pbrt always decodes as sRGB.
  CHECK_EQ(space("a.jpg", ""), std::string("srgb_texture"));
  CHECK_EQ(space("a.tga", "\"string encoding\" \"linear\""), std::string("srgb_texture"));
}

TEST(ImageWrapFilterAndUvMappingAreCarried) {
  const Out o = Convert(
      "Texture \"t\" \"spectrum\" \"imagemap\" \"string filename\" \"a.png\" \"string wrap\" "
      "\"clamp\" \"string filter\" \"point\" \"float uscale\" 3 \"float vscale\" 2 "
      "\"float udelta\" 0.25 \"float vdelta\" 0.5\n" +
      Make("diffuse", "\"texture reflectance\" \"t\""));
  const ImageSource& image = TextureOf(o.material.spec, "base_color")->image;
  CHECK_EQ(image.wrap_u, std::string("clamp"));
  CHECK_EQ(image.wrap_v, std::string("clamp"));
  CHECK(image.closest);
  // pbrt: s = su u + du, t = sv v + dv.
  CHECK_EQ(image.uv.a, 3.0);
  CHECK_EQ(image.uv.d, 2.0);
  CHECK_EQ(image.uv.e, 0.25);
  CHECK_EQ(image.uv.f, 0.5);
  const Out black = Convert(
      "Texture \"t\" \"spectrum\" \"imagemap\" \"string filename\" \"a.png\" \"string wrap\" \"black\"\n" +
      Make("diffuse", "\"texture reflectance\" \"t\""));
  CHECK_EQ(TextureOf(black.material.spec, "base_color")->image.wrap_u, std::string("constant"));
}

TEST(ImageScaleAndInvertWrapTheImage) {
  const Out o = Convert(
      "Texture \"t\" \"spectrum\" \"imagemap\" \"string filename\" \"a.png\" \"float scale\" 0.5 "
      "\"bool invert\" true\n" + Make("diffuse", "\"texture reflectance\" \"t\""));
  // pbrt: rgb = scale * rgb, then invert gives max(1 - rgb, 0).
  const TexturePtr t = TextureOf(o.material.spec, "base_color");
  CHECK(t->kind == TextureNode::Kind::kBinary && t->op == TextureNode::Op::kMax);
  const TexturePtr sub = t->inputs[0];
  CHECK(sub->op == TextureNode::Op::kSubtract);
  CHECK_EQ(sub->inputs[0]->value[0], 1.0);
  CHECK(sub->inputs[1]->op == TextureNode::Op::kMultiply);
  CHECK_EQ(sub->inputs[1]->inputs[1]->value[0], 0.5);
}

TEST(AFloatImageIsReadAsAFloat) {
  const Out o = Convert(
      "Texture \"r\" \"float\" \"imagemap\" \"string filename\" \"r.png\"\n" +
      Make("dielectric", "\"texture roughness\" \"r\""));
  const TexturePtr t = TextureOf(o.material.spec, "specular_roughness");
  // max(r, 0) ^ 0.25: the image is under it.
  CHECK(t->type == ValueType::kFloat);
  CHECK(t->inputs[0]->inputs[0]->kind == TextureNode::Kind::kImage);
  // pbrt's float image texture reads the mean of the colours (no alpha reader here).
  CHECK(t->inputs[0]->inputs[0]->channels == ImageChannels::kAverage);
}

TEST(ScaleMixAndConstantTexturesBuildGraphs) {
  const Out o = Convert(
      "Texture \"c\" \"spectrum\" \"constant\" \"rgb value\" [ 0.2 0.4 0.6 ]\n"
      "Texture \"s\" \"spectrum\" \"scale\" \"texture tex\" \"c\" \"float scale\" 0.5\n"
      "Texture \"x\" \"spectrum\" \"mix\" \"texture tex1\" \"s\" \"rgb tex2\" [ 1 1 1 ] "
      "\"float amount\" 0.25\n" + Make("diffuse", "\"texture reflectance\" \"x\""));
  const TexturePtr mix = TextureOf(o.material.spec, "base_color");
  CHECK(mix->kind == TextureNode::Kind::kMix);
  CHECK_EQ(mix->inputs[2]->value[0], 0.25);
  CheckColor(mix->inputs[1]->value, {1, 1, 1});
  const TexturePtr scale = mix->inputs[0];
  CHECK(scale->kind == TextureNode::Kind::kBinary && scale->op == TextureNode::Op::kMultiply);
  CheckColor(scale->inputs[0]->value, {0.2, 0.4, 0.6});
  CHECK_EQ(scale->inputs[1]->value[0], 0.5);
}

TEST(TextureDefaultsMatchPbrt) {
  // mix: tex1 0, tex2 1, amount 0.5; checkerboard: tex1 1, tex2 0.
  const Out m = Convert("Texture \"x\" \"float\" \"mix\"\n" +
                        Make("dielectric", "\"texture roughness\" \"x\""));
  const TexturePtr mix = TextureOf(m.material.spec, "specular_roughness")->inputs[0]->inputs[0];
  CHECK(mix->kind == TextureNode::Kind::kMix);
  CHECK_EQ(mix->inputs[0]->value[0], 0.0);
  CHECK_EQ(mix->inputs[1]->value[0], 1.0);
  CHECK_EQ(mix->inputs[2]->value[0], 0.5);
  const Out c = Convert("Texture \"x\" \"spectrum\" \"checkerboard\"\n" +
                        Make("diffuse", "\"texture reflectance\" \"x\""));
  const TexturePtr check = TextureOf(c.material.spec, "base_color");
  CHECK(check->kind == TextureNode::Kind::kChecker);
  CheckColor(check->inputs[0]->value, {1, 1, 1});
  CheckColor(check->inputs[1]->value, {0, 0, 0});
}

TEST(CheckerboardCarriesItsUvScaling) {
  const Out o = Convert(
      "Texture \"x\" \"spectrum\" \"checkerboard\" \"rgb tex1\" [ 0.3 0.3 0.2 ] "
      "\"rgb tex2\" [ 0.7 0.7 0.6 ] \"float uscale\" 20 \"float vscale\" 20\n" +
      Make("diffuse", "\"texture reflectance\" \"x\""));
  const TexturePtr check = TextureOf(o.material.spec, "base_color");
  CHECK_EQ(check->uv.a, 20.0);
  CHECK_EQ(check->uv.d, 20.0);
  CheckColor(check->inputs[0]->value, {0.3, 0.3, 0.2});
  CheckColor(check->inputs[1]->value, {0.7, 0.7, 0.6});
}

TEST(UnsupportedTexturesAreDroppedAndTheParameterKeepsItsDefault) {
  for (const char* cls : {"directionmix", "bilerp", "dots", "fbm", "marble", "ptex"}) {
    const Out o = Convert(std::string("Texture \"x\" \"spectrum\" \"") + cls + "\"\n" +
                          Make("diffuse", "\"texture reflectance\" \"x\""));
    CHECK(Mentions(o.dropped, cls));
    CheckColor(Color(o.material.spec, "base_color"), {0.5, 0.5, 0.5});
  }
  const Out cube = Convert("Texture \"x\" \"spectrum\" \"checkerboard\" \"integer dimension\" 3\n" +
                           Make("diffuse", "\"texture reflectance\" \"x\""));
  CHECK(Mentions(cube.dropped, "3D"));
  const Out odd = Convert("Texture \"x\" \"spectrum\" \"imagemap\" \"string filename\" \"a.png\" "
                          "\"string mapping\" \"conical\"\n" +
                          Make("diffuse", "\"texture reflectance\" \"x\""));
  CHECK(Mentions(odd.dropped, "unknown mapping"));
}

// ---------------------------------------------------------- texture mappings

namespace {

const TexcoordProjection& ProjectionOf(const Out& o) {
  static const TexcoordProjection none;
  const TexturePtr t = TextureOf(o.material.spec, "base_color");
  CHECK(t != nullptr);
  if (!t) return none;
  return t->kind == TextureNode::Kind::kChecker ? t->projection : t->image.projection;
}

}  // namespace

TEST(SphericalAndCylindricalMappingsProjectTheTextureSpacePosition) {
  // The texture space is the transform at the Texture directive; the projection
  // takes world positions, so it holds the inverse.
  for (const char* mapping : {"spherical", "cylindrical"}) {
    const Out o = Convert(std::string("AttributeBegin\nTranslate 1 2 3\nScale 2 2 2\n") +
                          "Texture \"x\" \"spectrum\" \"imagemap\" \"string filename\" \"a.png\" "
                          "\"string mapping\" \"" + mapping + "\" \"float uscale\" 4\n"
                          "AttributeEnd\n" + Make("diffuse", "\"texture reflectance\" \"x\""));
    const TexcoordProjection& p = ProjectionOf(o);
    CHECK(p.kind == (std::string(mapping) == "spherical" ? TexcoordProjection::Kind::kSpherical
                                                           : TexcoordProjection::Kind::kCylindrical));
    CheckColor(TransformPoint(p.from_world, {3, 4, 5}), {1, 1, 1}, 1e-12);
    // pbrt applies no uv scale to a projection.
    CHECK(IsIdentity(TextureOf(o.material.spec, "base_color")->image.uv));
    CHECK(o.dropped.empty());
  }
}

TEST(APlanarMappingKeepsItsAxesAndOffsets) {
  const Out o = Convert(
      "Texture \"x\" \"spectrum\" \"checkerboard\" \"string mapping\" \"planar\" "
      "\"vector v1\" [ 0 0 2 ] \"vector3 v2\" [ 1 1 0 ] \"float udelta\" 0.5 \"float vdelta\" -1\n" +
      Make("diffuse", "\"texture reflectance\" \"x\""));
  const TexcoordProjection& p = ProjectionOf(o);
  CHECK(p.kind == TexcoordProjection::Kind::kPlanar);
  CheckColor(p.s_axis, {0, 0, 2}, 0);
  CheckColor(p.t_axis, {1, 1, 0}, 0);
  CHECK_NEAR(p.s_offset, 0.5, 0);
  CHECK_NEAR(p.t_offset, -1, 0);
  const Out d = Convert("Texture \"x\" \"spectrum\" \"checkerboard\" \"string mapping\" \"planar\"\n" +
                        Make("diffuse", "\"texture reflectance\" \"x\""));
  CheckColor(ProjectionOf(d).s_axis, {1, 0, 0}, 0);
  CheckColor(ProjectionOf(d).t_axis, {0, 1, 0}, 0);
}

TEST(ProjectionsUndoTheRootMirror) {
  MaterialOptions options;
  options.world_mirrored = true;
  const Out o = Convert("Texture \"x\" \"spectrum\" \"checkerboard\" \"string mapping\" \"planar\"\n" +
                            Make("diffuse", "\"texture reflectance\" \"x\""),
                        "m", options);
  // A USD world point (x, y, z) is pbrt's (x, y, -z).
  CheckColor(TransformPoint(ProjectionOf(o).from_world, {1, 2, 3}), {1, 2, -3}, 0);
}

// ------------------------------------------------------------ colour spaces

TEST(RgbValuesAreTaggedWithTheirColourSpace) {
  const Out o = Convert("ColorSpace \"rec2020\"\n" +
                        Make("diffuse", "\"rgb reflectance\" [ 0.1 0.9 0.2 ]"));
  const SurfaceInput* in = o.material.spec.Find("base_color");
  CHECK(in != nullptr);
  CHECK_EQ(in->color_space, std::string("lin_rec2020"));
  CheckColor(in->value.constant, {0.1, 0.9, 0.2}, 0);  // values are kept as written
  const char* names[][2] = {{"srgb", ""}, {"dci-p3", "lin_p3d65"}, {"aces2065-1", "lin_ap0"},
                            {"ACES2065-1", "lin_ap0"}};
  for (const auto& n : names) {
    const Out c = Convert(std::string("ColorSpace \"") + n[0] + "\"\n" +
                          Make("diffuse", "\"rgb reflectance\" [ 0.5 0.5 0.5 ]"));
    CHECK_EQ(c.material.spec.Find("base_color")->color_space, std::string(n[1]));
  }
}

TEST(ColourSpacesAreScopedAndAttributesKeepTheirOwn) {
  const Out scoped = Convert("AttributeBegin\nColorSpace \"rec2020\"\nAttributeEnd\n" +
                             Make("diffuse", "\"rgb reflectance\" [ 0.5 0.5 0.5 ]"));
  CHECK(scoped.material.spec.Find("base_color")->color_space.empty());
  const Out attr = Convert("ColorSpace \"dci-p3\"\n"
                           "Attribute \"material\" \"rgb reflectance\" [ 0.5 0.4 0.3 ]\n"
                           "ColorSpace \"srgb\"\n" + Make("diffuse", ""));
  CHECK_EQ(attr.material.spec.Find("base_color")->color_space, std::string("lin_p3d65"));
  const Out unknown = Convert("ColorSpace \"adobe\"\n" +
                              Make("diffuse", "\"rgb reflectance\" [ 0.5 0.5 0.5 ]"));
  CHECK(unknown.material.spec.Find("base_color")->color_space.empty());
  CHECK(Mentions(unknown.dropped, "colour space"));
}

TEST(TextureConstantsAndDerivedColoursCarryTheTag) {
  const Out t = Convert("ColorSpace \"aces2065-1\"\n"
                        "Texture \"x\" \"spectrum\" \"scale\" \"rgb tex\" [ 0.2 0.3 0.4 ] "
                        "\"float scale\" 2\n" +
                        Make("diffuse", "\"texture reflectance\" \"x\""));
  const TexturePtr scale = TextureOf(t.material.spec, "base_color");
  CHECK(scale && scale->inputs[0]->kind == TextureNode::Kind::kConstant);
  CHECK_EQ(scale->inputs[0]->color_space, std::string("lin_ap0"));
  // A conductor's reflectance is its F0 (above about 0.5, where the F82 tint is
  // below 1): same values, same tag.
  const Out c = Convert("ColorSpace \"rec2020\"\n" +
                        Make("conductor", "\"rgb reflectance\" [ 0.9 0.6 0.7 ]"));
  CHECK_EQ(c.material.spec.Find("base_color")->color_space, std::string("lin_rec2020"));
  CheckColor(Color(c.material.spec, "base_color"), {0.9, 0.6, 0.7}, 1e-9);
  // The coated diffuse match works in Rec. 709: converted, untagged.
  const Out cd = Convert("ColorSpace \"rec2020\"\n" +
                         Make("coateddiffuse", "\"rgb reflectance\" [ 0.5 0.5 0.5 ]"));
  CHECK(cd.material.spec.Find("base_color")->color_space.empty());
  // Equal parameters in two colour spaces are two materials.
  MaterialDef a, b;
  a.type = b.type = "diffuse";
  b.color_space = "rec2020";
  CHECK(MaterialConverter::Key(a) != MaterialConverter::Key(b));
}

TEST(UndefinedMismatchedAndLoopingTexturesAreDropped) {
  CHECK(Mentions(Convert(Make("diffuse", "\"texture reflectance\" \"nope\"")).dropped, "not defined"));
  const Out type = Convert("Texture \"f\" \"float\" \"constant\"\n" +
                           Make("diffuse", "\"texture reflectance\" \"f\""));
  CHECK(Mentions(type.dropped, "float texture"));
  const Out loop = Convert("Texture \"a\" \"float\" \"scale\" \"texture tex\" \"a\"\n" +
                           Make("dielectric", "\"texture roughness\" \"a\""));
  CHECK(Mentions(loop.dropped, "refers to itself"));
}

// ------------------------------------------------------------------- alpha

namespace {
bool Alpha(const std::string& world, SurfaceValue* value, bool* hidden) {
  Problems problems;
  std::vector<Dropped> dropped;
  const SceneDescription scene = ParseOk("WorldBegin\n" + world + "\n");
  GeometryReport report{&problems, &dropped};
  MaterialConverter converter(scene, MaterialOptions(), &report);
  return converter.ConvertAlpha(scene.shapes[0], value, hidden);
}
}  // namespace

TEST(ShapeAlphaIsAnOpacity) {
  SurfaceValue v;
  bool hidden = true;
  CHECK(Alpha("Shape \"sphere\" \"float alpha\" 0.25", &v, &hidden));
  CHECK_EQ(v.constant[0], 0.25);
  CHECK(!hidden);
  CHECK(!Alpha("Shape \"sphere\" \"float alpha\" 1", &v, &hidden));
  CHECK(!Alpha("Shape \"sphere\"", &v, &hidden));
  CHECK(Alpha("Shape \"sphere\" \"float alpha\" 0", &v, &hidden));
  CHECK(hidden);
}

TEST(ShapeAlphaCanBeAFloatTexture) {
  SurfaceValue v;
  bool hidden = false;
  CHECK(Alpha("Texture \"a\" \"float\" \"checkerboard\"\nShape \"sphere\" \"texture alpha\" \"a\"",
              &v, &hidden));
  CHECK(v.texture != nullptr);
}

// ---------------------------------------------------------------- spectra

TEST(SpectrumPairsAreReducedWithWhiteMappedAndZeroOutside) {
  Vec3 rgb{};
  CHECK(SpectrumPairsToRgb({350, 1, 850, 1}, &rgb));
  CheckColor(rgb, {1, 1, 1}, 0.03);
  CHECK(SpectrumPairsToRgb({400, 1, 500, 1}, &rgb));
  CHECK(rgb[2] > rgb[0]);  // a violet-blue band
  CHECK(!SpectrumPairsToRgb({500, 1}, &rgb));
  CHECK(!SpectrumPairsToRgb({600, 1, 500, 1}, &rgb));
  CHECK(!SpectrumPairsToRgb({500, -1, 600, 1}, &rgb));
}

// --------------------------------------------------------------- subsurface

TEST(MultipleScatteringAlbedoIsVanDeHulsts) {
  CHECK_NEAR(MultipleScatteringAlbedo(1, 0), 1, 1e-15);
  CHECK_NEAR(MultipleScatteringAlbedo(0, 0), 0, 1e-15);
  const double s = std::sqrt(0.5);
  CHECK_NEAR(MultipleScatteringAlbedo(0.5, 0), (1 - s) * (1 - 0.139 * s) / (1 + 1.17 * s), 1e-15);
  // Forward scattering lets light in deeper: a darker surface.
  CHECK(MultipleScatteringAlbedo(0.9, 0.8) < MultipleScatteringAlbedo(0.9, 0));
}

TEST(SubsurfaceEffectiveAlbedoIncludesTheBoundary) {
  // pbrt-v4's rhoEff for single-scattering albedo 0.75 (an independent
  // evaluation of the same photon beam diffusion integrals).
  CHECK_NEAR(SubsurfaceEffectiveAlbedo(0.75, 0, 1.33), 0.15370, 2e-4);
  CHECK_NEAR(SubsurfaceEffectiveAlbedo(0.75, 0, 1.4), 0.13754, 2e-4);
  CHECK_NEAR(SubsurfaceEffectiveAlbedo(0.9, 0.5, 1.33), 0.15756, 2e-4);
  // Without a boundary it is close to van de Hulst's albedo (diffusion is
  // inaccurate at low albedo).
  for (double a : {0.75, 0.9})
    CHECK_NEAR(SubsurfaceEffectiveAlbedo(a, 0, 1) / MultipleScatteringAlbedo(a, 0), 1, 0.06);
  // Internal reflection darkens it, and it grows with the albedo.
  CHECK(SubsurfaceEffectiveAlbedo(0.75, 0, 1.33) < 0.6 * MultipleScatteringAlbedo(0.75, 0));
  CHECK(SubsurfaceEffectiveAlbedo(0.5, 0, 1.33) < SubsurfaceEffectiveAlbedo(0.9, 0, 1.33));
  CHECK_NEAR(SubsurfaceEffectiveAlbedo(0, 0, 1.33), 0, 0);
  CHECK_NEAR(SubsurfaceEffectiveAlbedo(1, 0, 1.33), 1, 0);  // clamped (diffusion gives 1.02)
}

TEST(SubsurfaceFromReflectanceAndMeanFreePath) {
  const Out o = Convert(Make("subsurface", "\"rgb reflectance\" [ 0.8 0.5 0.3 ] "
                                           "\"rgb mfp\" [ 2 1 0.5 ] \"float scale\" 0.5 "
                                           "\"float g\" 0.3"));
  CHECK_EQ(Float(o.material.spec, "subsurface_weight"), 1.0);
  CheckColor(Color(o.material.spec, "subsurface_color"), {0.8, 0.5, 0.3}, 0);
  CHECK_NEAR(Float(o.material.spec, "subsurface_radius"), 1, 1e-15);
  CheckColor(Color(o.material.spec, "subsurface_radius_scale"), {1, 0.5, 0.25}, 1e-15);
  CHECK_NEAR(Float(o.material.spec, "subsurface_scatter_anisotropy"), 0.3, 1e-15);
  CHECK_NEAR(Float(o.material.spec, "specular_ior"), 1.33, 1e-12);  // pbrt's default eta
  CHECK(o.dropped.empty());
}

TEST(SubsurfaceFromCoefficientsUsesTheMeanFreePathAndTheAlbedo) {
  const Out o = Convert(Make("subsurface", "\"rgb sigma_a\" [ 0.5 0.5 0.5 ] "
                                           "\"rgb sigma_s\" [ 1.5 1.5 1.5 ] \"float scale\" 2 "
                                           "\"float eta\" 1.4 \"float roughness\" 0.25"));
  // sigma_t = 2 (0.5 + 1.5) = 4 per unit: mean free path 0.25; albedo 0.75.
  CHECK_NEAR(Float(o.material.spec, "subsurface_radius"), 0.25, 1e-15);
  CheckColor(Color(o.material.spec, "subsurface_radius_scale"), {1, 1, 1}, 1e-15);
  const double a = SubsurfaceEffectiveAlbedo(0.75, 0, 1.4);
  CheckColor(Color(o.material.spec, "subsurface_color"), {a, a, a}, 1e-15);
  CHECK(!Has(o.material.spec, "subsurface_scatter_anisotropy"));
  CHECK_NEAR(Float(o.material.spec, "specular_ior"), 1.4, 1e-12);
  CHECK_NEAR(Float(o.material.spec, "specular_roughness"), std::sqrt(std::sqrt(0.25)), 1e-12);
}

TEST(SubsurfaceByMeasuredName) {
  const Out o = Convert(Make("subsurface", "\"string name\" \"Skin1\" \"float g\" 0.5"));
  Vec3 sa, ss;
  CHECK(MeasuredMedium("Skin1", &sa, &ss));
  CHECK_NEAR(ss[0], 0.74, 0);
  CHECK_NEAR(sa[2], 0.48, 0);
  // The red channel has the least extinction (0.772 per unit).
  CHECK_NEAR(Float(o.material.spec, "subsurface_radius"), 1 / 0.772, 1e-12);
  CHECK_NEAR(Color(o.material.spec, "subsurface_radius_scale")[2], 0.772 / 1.49, 1e-12);
  CHECK_NEAR(Color(o.material.spec, "subsurface_color")[0],
             SubsurfaceEffectiveAlbedo(0.74 / 0.772, 0, 1.33), 1e-12);
  CHECK(!Has(o.material.spec, "subsurface_scatter_anisotropy"));  // g is 0 for named media
  CHECK(Mentions(o.approximated, "g is not used"));
  CHECK(MeasuredMedium("Pacific Ocean Surface Water", &sa, &ss));
  CHECK(!MeasuredMedium("Skin3", &sa, &ss));
  const Out bad = Convert(Make("subsurface", "\"string name\" \"Skin3\""));
  CHECK(Mentions(bad.dropped, "measured medium"));
}

TEST(SubsurfaceDefaultsAndTextures) {
  // pbrt's default medium (whole milk) when nothing is given.
  const Out d = Convert(Make("subsurface", ""));
  CHECK_NEAR(Float(d.material.spec, "subsurface_radius"), 1 / (2.55 + 0.0011), 1e-12);
  // A textured reflectance is the subsurface colour; a textured mfp is not supported.
  const Out t = Convert("Texture \"r\" \"spectrum\" \"constant\" \"rgb value\" [ 0.5 0.4 0.3 ]\n"
                        "Texture \"m\" \"spectrum\" \"constant\" \"rgb value\" [ 1 1 1 ]\n" +
                        Make("subsurface", "\"texture reflectance\" \"r\" \"texture mfp\" \"m\""));
  CHECK(TextureOf(t.material.spec, "subsurface_color") != nullptr);
  CHECK(Mentions(t.dropped, "mfp"));
  CHECK_NEAR(Float(t.material.spec, "subsurface_radius"), 1, 0);
}

// --------------------------------------------------------- interior media

namespace {

struct MediumOut {
  bool ok = false;
  OpenPbrInteriorMedium medium;
  std::vector<Dropped> dropped, approximated;
};

MediumOut ConvertMedium(const std::string& world) {
  MediumOut out;
  Problems problems;
  const SceneDescription scene = ParseOk("WorldBegin\n" + world + "\n");
  GeometryReport report{&problems, &out.dropped, &out.approximated};
  MaterialConverter converter(scene, MaterialOptions(), &report);
  out.ok = converter.InteriorMedium("fog", 1, &out.medium);
  return out;
}

}  // namespace

TEST(AHomogeneousMediumIsOpenPbrsTransmissionVolume) {
  const MediumOut m = ConvertMedium(
      "MakeNamedMedium \"fog\" \"string type\" \"homogeneous\" \"rgb sigma_a\" [ 0.1 0.2 0.3 ] "
      "\"rgb sigma_s\" [ 0.4 0 0 ] \"float scale\" 2 \"float g\" 0.25");
  CHECK(m.ok && m.medium.present);
  // sigma_t = (1, 0.4, 0.6): depth 1 / max = 1, colour exp(-sigma_t depth).
  CHECK_NEAR(m.medium.transmission_depth, 1, 1e-15);
  CHECK_NEAR(m.medium.transmission_color[1], std::exp(-0.4), 1e-15);
  CheckColor(m.medium.transmission_scatter, {0.8, 0, 0}, 1e-15);
  CHECK_NEAR(m.medium.transmission_scatter_anisotropy, 0.25, 0);
  CHECK(m.dropped.empty());
}

TEST(MediumPresetsDefaultsAndUnsupportedTypes) {
  const MediumOut preset = ConvertMedium(
      "MakeNamedMedium \"fog\" \"string type\" \"homogeneous\" \"string preset\" \"Ketchup\"");
  CHECK(preset.ok);
  CHECK_NEAR(preset.medium.transmission_depth, 1 / (1.45 + 0.03), 1e-12);
  const MediumOut plain = ConvertMedium("MakeNamedMedium \"fog\" \"string type\" \"homogeneous\"");
  CHECK_NEAR(plain.medium.transmission_depth, 0.5, 1e-15);  // pbrt: sigma_a = sigma_s = 1
  const MediumOut cloud = ConvertMedium("MakeNamedMedium \"fog\" \"string type\" \"cloud\"");
  CHECK(!cloud.ok);
  CHECK(Mentions(cloud.dropped, "cloud"));
  const MediumOut missing = ConvertMedium("");
  CHECK(!missing.ok);
  const MediumOut glow = ConvertMedium(
      "MakeNamedMedium \"fog\" \"string type\" \"homogeneous\" \"rgb Le\" [ 1 1 1 ]");
  CHECK(Mentions(glow.dropped, "Le"));
}

int main() { return RUN_ALL_TESTS(); }
