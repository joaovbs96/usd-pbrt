// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// pbrt lights to physical values: the radiometry of every light type, spectra,
// area light emission, the area pbrt uses for `power`, and the PFM average of
// an image infinite light.

#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "pbrt/geometry.h"
#include "pbrt/lights.h"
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
  LightValues light;
  std::vector<Dropped> dropped;
};

Converted ConvertLight(const std::string& world, LightOptions options = LightOptions(),
                       const ParseOptions& parse = ParseOptions()) {
  Converted c;
  const SceneDescription scene = ParseOk("WorldBegin\n" + world + "\n", nullptr, parse);
  CHECK(!scene.lights.empty());
  c.dropped = scene.dropped;  // the parser's (spectrum files)
  Problems problems;
  GeometryReport report{&problems, &c.dropped};
  LightConverter converter(options, &report);
  c.ok = converter.Convert(scene.lights[0], &c.light);
  return c;
}

struct ConvertedArea {
  bool ok = false;
  AreaEmission emission;
  std::vector<Dropped> dropped;
};

ConvertedArea ConvertArea(const std::string& world, double area) {
  ConvertedArea c;
  const SceneDescription scene = ParseOk("WorldBegin\n" + world + "\n");
  CHECK(!scene.lights.empty());
  Problems problems;
  GeometryReport report{&problems, &c.dropped};
  LightConverter converter(LightOptions(), &report);
  c.ok = converter.ConvertArea(scene.lights[0], area, &c.emission);
  return c;
}

double Luminance(const Rgb& c) { return 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]; }

void CheckRgb(const Rgb& a, const Rgb& b, double eps = 1e-9) {
  for (int i = 0; i < 3; ++i) CHECK_NEAR(a[i], b[i], eps);
}

// A little-endian PFM with the rows given top to bottom.
std::string MakePfm(int w, int h, const std::vector<float>& rgb_top_down, bool gray = false) {
  std::string out = std::string(gray ? "Pf" : "PF") + "\n" + std::to_string(w) + " " +
                    std::to_string(h) + "\n-1.0\n";
  const int channels = gray ? 1 : 3;
  for (int y = h - 1; y >= 0; --y)
    for (int x = 0; x < w * channels; ++x) {
      const float f = rgb_top_down[static_cast<size_t>(y * w * channels + x)];
      char b[4];
      std::memcpy(b, &f, 4);
      out.append(b, 4);
    }
  return out;
}

bool HasDrop(const std::vector<usd_pbrt::Dropped>& list, const std::string& text) {
  for (const auto& d : list)
    if (d.what.find(text) != std::string::npos) return true;
  return false;
}

}  // namespace

// ---------------------------------------------------------------------------
// point and spot

TEST(ARgbPointLightIsItsRadiantIntensity) {
  const Converted c = ConvertLight("LightSource \"point\" \"rgb I\" [ 3 2 1 ]");
  CHECK(c.ok);
  CHECK(c.light.kind == LightValues::Kind::kPoint);
  CheckRgb(c.light.color, {3, 2, 1});
  CHECK_NEAR(c.light.intensity, 1, 1e-12);
  CheckPoint(c.light.position, {0, 0, 0});
}

TEST(ThePointLightDefaultIsWhiteAndScaleMultiplies) {
  const Converted c = ConvertLight("LightSource \"point\" \"float scale\" 2.5");
  CheckRgb(c.light.color, {1, 1, 1});
  CHECK_NEAR(c.light.intensity, 2.5, 1e-12);
}

TEST(PointPowerIsDividedByFourPi) {
  const Converted c = ConvertLight("LightSource \"point\" \"float power\" 100 \"float scale\" 2");
  CHECK_NEAR(c.light.intensity, 2 * 100 / (4 * kPi), 1e-9);
  // A power of zero or less is not used.
  CHECK_NEAR(ConvertLight("LightSource \"point\" \"float power\" 0").light.intensity, 1, 0);
  CHECK_NEAR(ConvertLight("LightSource \"point\" \"float power\" -3").light.intensity, 1, 0);
}

TEST(PointPowerLeavesTheColourAlone) {
  // pbrt normalises the spectrum's luminance, not the rgb multiplier.
  const Converted c =
      ConvertLight("LightSource \"point\" \"rgb I\" [ 4 2 0 ] \"float power\" 4");
  CheckRgb(c.light.color, {4, 2, 0});
  CHECK_NEAR(c.light.intensity, 1 / kPi, 1e-9);
}

TEST(APointLightIsPlacedByFromAndTheTransformButNotScaled) {
  const Converted c = ConvertLight(
      "Translate 1 2 3\nScale 5 5 5\nLightSource \"point\" \"point3 from\" [ 1 0 0 ] "
      "\"rgb I\" [ 1 1 1 ]");
  CheckPoint(c.light.position, {6, 2, 3});
  CHECK_NEAR(c.light.intensity, 1, 0);  // the scale of the transform does not change intensity
}

TEST(ABlackbodyLightHasUnitLuminanceAtItsColour) {
  const Converted warm = ConvertLight("LightSource \"point\" \"blackbody I\" 3000");
  CHECK_NEAR(Luminance(warm.light.color), 1, 1e-3);
  CHECK(warm.light.color[0] > warm.light.color[2] * 2);
  const Converted cool = ConvertLight("LightSource \"point\" \"blackbody I\" 9000 \"float scale\" 7");
  CHECK_NEAR(Luminance(cool.light.color), 1, 1e-3);
  CHECK(cool.light.color[2] > cool.light.color[0]);
  CHECK_NEAR(cool.light.intensity, 7, 1e-12);  // scale is the brightness, the colour has Y = 1
}

TEST(ASpotLightHasADirectionAndAConeWithSoftness) {
  const Converted c = ConvertLight(
      "Translate 0 5 0\nLightSource \"spot\" \"point3 from\" [ 0 0 0 ] \"point3 to\" [ 0 -2 0 ] "
      "\"float coneangle\" 40 \"float conedeltaangle\" 10 \"rgb I\" [ 2 2 2 ]");
  CHECK(c.ok);
  CHECK(c.light.kind == LightValues::Kind::kSpot);
  CheckPoint(c.light.position, {0, 5, 0});
  CheckPoint(c.light.direction, {0, -1, 0});
  CHECK_NEAR(c.light.cone_angle, 40, 1e-12);
  CHECK_NEAR(c.light.cone_softness, 0.25, 1e-12);
}

TEST(ASpotLightUsesPbrtsDefaults) {
  const Converted c = ConvertLight("LightSource \"spot\"");
  CheckPoint(c.light.direction, {0, 0, 1});
  CHECK_NEAR(c.light.cone_angle, 30, 0);
  CHECK_NEAR(c.light.cone_softness, 5.0 / 30, 1e-12);
}

TEST(TheSpotDirectionFollowsTheTransformRotation) {
  const Converted c = ConvertLight("Rotate 90 0 1 0\nLightSource \"spot\"");
  CheckPoint(c.light.direction, {1, 0, 0}, 1e-12);  // +z turned about +y points along +x
}

TEST(SpotPowerUsesTheFalloffSolidAngle) {
  const Converted c = ConvertLight(
      "LightSource \"spot\" \"float coneangle\" 40 \"float conedeltaangle\" 10 \"float power\" 10");
  const double cos_end = std::cos(40 * kPi / 180), cos_start = std::cos(30 * kPi / 180);
  const double k = 2 * kPi * ((1 - cos_start) + (cos_start - cos_end) / 2);
  CHECK_NEAR(c.light.intensity, 10 / k, 1e-9);
}

TEST(UnusableSpotLightsAreDropped) {
  const Converted same = ConvertLight("LightSource \"spot\" \"point3 from\" [1 1 1] \"point3 to\" [1 1 1]");
  CHECK(!same.ok);
  CHECK(!same.dropped.empty());
  CHECK(!ConvertLight("LightSource \"spot\" \"float coneangle\" 0").ok);
  const Converted wide = ConvertLight(
      "LightSource \"spot\" \"float coneangle\" 20 \"float conedeltaangle\" 30");
  CHECK(wide.ok);
  CHECK_NEAR(wide.light.cone_softness, 1, 0);  // the falloff cannot start before the axis
}

// ---------------------------------------------------------------------------
// distant

TEST(ADistantLightIsAnIrradianceAlongToMinusFrom) {
  const Converted c = ConvertLight(
      "LightSource \"distant\" \"point3 from\" [ 0 4 0 ] \"point3 to\" [ 0 0 0 ] \"rgb L\" [ 3 3 3 ]");
  CHECK(c.ok);
  CHECK(c.light.kind == LightValues::Kind::kDistant);
  CheckPoint(c.light.direction, {0, -1, 0});
  CheckRgb(c.light.color, {3, 3, 3});
  CHECK_NEAR(c.light.intensity, 1, 0);
}

TEST(TheDistantDefaultsAreWhiteAlongPlusZ) {
  const Converted c = ConvertLight("LightSource \"distant\"");
  CheckPoint(c.light.direction, {0, 0, 1});
  CheckRgb(c.light.color, {1, 1, 1});
}

TEST(DistantIlluminanceAndScaleMultiply) {
  const Converted c = ConvertLight(
      "LightSource \"distant\" \"float illuminance\" 5 \"float scale\" 3 \"rgb L\" [ 1 0.5 0.25 ]");
  CHECK_NEAR(c.light.intensity, 15, 1e-12);
  CheckRgb(c.light.color, {1, 0.5, 0.25});
}

TEST(ADistantLightFollowsTheTransformRotation) {
  const Converted c = ConvertLight("Rotate 90 0 1 0\nLightSource \"distant\"");
  CheckPoint(c.light.direction, {1, 0, 0}, 1e-12);
}

TEST(ADistantLightWithFromEqualToToIsDropped) {
  CHECK(!ConvertLight("LightSource \"distant\" \"point3 from\" [1 2 3] \"point3 to\" [1 2 3]").ok);
}

// ---------------------------------------------------------------------------
// infinite

TEST(AUniformInfiniteLightIsItsRadiance) {
  const Converted c = ConvertLight("LightSource \"infinite\" \"rgb L\" [ 0.2 0.3 0.4 ]");
  CHECK(c.light.kind == LightValues::Kind::kDome);
  CheckRgb(c.light.color, {0.2, 0.3, 0.4});
  CHECK_NEAR(c.light.intensity, 1, 0);
  CHECK_EQ(c.light.source, std::string("uniform"));
  const Converted bare = ConvertLight("LightSource \"infinite\" \"float scale\" 4");
  CheckRgb(bare.light.color, {1, 1, 1});
  CHECK_NEAR(bare.light.intensity, 4, 0);
}

TEST(InfiniteIlluminanceIsDividedByPi) {
  // pbrt: the radiance of a uniform dome that gives illuminance E on a patch facing up is E / pi.
  const Converted c =
      ConvertLight("LightSource \"infinite\" \"float illuminance\" 10 \"float scale\" 2");
  CHECK_NEAR(c.light.intensity, 2 * 10 / kPi, 1e-9);
}

TEST(AnInfiniteBlackbodyHasUnitLuminance) {
  const Converted c = ConvertLight("LightSource \"infinite\" \"blackbody L\" 5000");
  CHECK_NEAR(Luminance(c.light.color), 1, 1e-3);
}

TEST(AnImageInfiniteLightWithoutAReaderIsAWhiteUniformDome) {
  const Converted c = ConvertLight("LightSource \"infinite\" \"string filename\" \"sky.pfm\"");
  CHECK(c.ok);
  CHECK_EQ(c.light.source, std::string("image fallback"));
  CheckRgb(c.light.color, {1, 1, 1});
  CHECK_NEAR(c.light.intensity, 1, 0);
  CHECK(HasDrop(c.dropped, "not read"));
  // With an illuminance it keeps pbrt's uniform relation E / pi.
  const Converted e = ConvertLight(
      "LightSource \"infinite\" \"string filename\" \"sky.png\" \"float illuminance\" 3");
  CHECK_NEAR(e.light.intensity, 3 / kPi, 1e-9);
}

TEST(APfmImageLightIsAveragedIntoAUniformDome) {
  // 2 x 2: mean (1, 2, 3).
  const std::string pfm = MakePfm(2, 2, {0, 0, 0, 2, 4, 6, 1, 2, 3, 1, 2, 3});
  LightOptions options;
  options.root_dir = "scenes";
  options.reader = MemoryReader({{"scenes/sky.pfm", pfm}});
  const Converted c = ConvertLight(
      "LightSource \"infinite\" \"string filename\" \"sky.pfm\" \"float scale\" 2", options);
  CHECK_EQ(c.light.source, std::string("image mean"));
  CheckRgb(c.light.color, {1, 2, 3}, 1e-6);
  CHECK_NEAR(c.light.intensity, 2, 0);
  CHECK(HasDrop(c.dropped, "mean"));
}

TEST(PfmIlluminanceUsesPbrtsUpperHemisphereSum) {
  // A uniform map of radiance 1: half the pixels face up, their mean cosine is 1/2,
  // and pbrt weights the sum by 2 pi / N, giving pi / 2.
  const int n = 64;
  const std::string pfm = MakePfm(n, n, std::vector<float>(static_cast<size_t>(n * n * 3), 1.0f));
  Rgb mean;
  double k = 0;
  CHECK(PfmMean(pfm, &mean, &k));
  CheckRgb(mean, {1, 1, 1}, 1e-6);
  CHECK_NEAR(k, kPi / 2, 0.01);
  LightOptions options;
  options.reader = MemoryReader({{"sky.pfm", pfm}});
  const Converted c = ConvertLight(
      "LightSource \"infinite\" \"string filename\" \"sky.pfm\" \"float illuminance\" 5", options);
  CHECK_NEAR(c.light.intensity, 5 / k, 1e-9);
}

TEST(TheMeanOfAPfmIsReadFromTopToBottomRowsAsStored) {
  // Pixels are averaged whatever their order; a grey "Pf" image repeats its value.
  Rgb mean;
  double k = 0;
  CHECK(PfmMean(MakePfm(2, 1, {0.5f, 1.5f}, true), &mean, &k));
  CheckRgb(mean, {1, 1, 1}, 1e-6);
}

TEST(BrokenPfmFilesAreRefused) {
  Rgb mean;
  double k = 0;
  const std::string good = MakePfm(2, 2, std::vector<float>(12, 1.0f));
  CHECK(PfmMean(good, &mean, &k));
  CHECK(!PfmMean(good.substr(0, good.size() - 1), &mean, &k));  // truncated
  CHECK(!PfmMean(good + "x", &mean, &k));                       // trailing data
  CHECK(!PfmMean("P6\n2 2\n255\n", &mean, &k));
  CHECK(!PfmMean("PF\n0 2\n-1\n", &mean, &k));
  CHECK(!PfmMean("PF\n100000 100000\n-1\n", &mean, &k));
  CHECK(!PfmMean("", &mean, &k));
  std::vector<float> bad(12, 1.0f);
  bad[3] = std::nanf("");
  CHECK(!PfmMean(MakePfm(2, 2, bad), &mean, &k));
}

TEST(AnImageInfiniteLightThatCannotBeParsedFallsBack) {
  LightOptions options;
  options.reader = MemoryReader({{"sky.pfm", "not a pfm"}});
  const Converted c = ConvertLight("LightSource \"infinite\" \"string filename\" \"sky.pfm\"", options);
  CHECK_EQ(c.light.source, std::string("image fallback"));
}

TEST(TheEqualAreaMappingIsAreaPreservingAndCentredOnPlusZ) {
  CheckPoint(EqualAreaSquareToSphere(0.5, 0.5), {0, 0, 1}, 1e-12);
  const auto corner = EqualAreaSquareToSphere(0, 0);
  CHECK_NEAR(corner[2], -1, 1e-12);
  // Unit vectors, and equal numbers of cells on the two hemispheres.
  int up = 0;
  const int n = 33;  // odd: no cell centre lies on the equator's diamond
  for (int y = 0; y < n; ++y)
    for (int x = 0; x < n; ++x) {
      const auto d = EqualAreaSquareToSphere((x + 0.5) / n, (y + 0.5) / n);
      CHECK_NEAR(d[0] * d[0] + d[1] * d[1] + d[2] * d[2], 1, 1e-9);
      if (d[2] > 0) ++up;
    }
  CHECK(std::abs(up - n * n / 2) < n);
  // The middle of each edge is on the equator; the square's edge midpoints meet at -z via the corners.
  CHECK_NEAR(EqualAreaSquareToSphere(0.5, 0)[2], 0, 1e-12);
}

TEST(OtherLightTypesAreDropped) {
  Converted c = ConvertLight("LightSource \"goniometric\" \"string filename\" \"x.ies\"");
  CHECK(!c.ok);
  CHECK(HasDrop(c.dropped, "goniometric"));
  c = ConvertLight("LightSource \"projection\" \"string filename\" \"x.png\"");
  CHECK(!c.ok);
  CHECK(HasDrop(c.dropped, "projection"));
  c = ConvertLight("LightSource \"sparkle\"");
  CHECK(!c.ok);
  CHECK(!HasDrop(c.dropped, "sparkle"));  // an unknown name is not quoted back
}

// ---------------------------------------------------------------------------
// spectra

TEST(NamedIlluminantsHaveUnitLuminance) {
  Rgb d65, a, f2;
  CHECK(NamedIlluminantRgb("stdillum-D65", &d65));
  CheckRgb(d65, {1, 1, 1});
  CHECK(NamedIlluminantRgb("stdillum-A", &a));
  CHECK_NEAR(Luminance(a), 1, 1e-3);
  CHECK(a[0] > a[2] * 3);  // tungsten light is orange
  CHECK(NamedIlluminantRgb("stdillum-F2", &f2));
  CHECK_NEAR(Luminance(f2), 1, 1e-3);
  Rgb d50;
  CHECK(NamedIlluminantRgb("stdillum-D50", &d50));
  CHECK(d50[0] > 1 && d50[2] < 1);
  CHECK(NamedIlluminantRgb("illum-acesD60", &d50));
  for (int i = 1; i <= 12; ++i) {
    Rgb f;
    CHECK(NamedIlluminantRgb("stdillum-F" + std::to_string(i), &f));
    CHECK_NEAR(Luminance(f), 1, 1e-3);
  }
  CHECK(!NamedIlluminantRgb("metal-Cu-eta", &d50));
  CHECK(!NamedIlluminantRgb("stdillum-F13", &d50));
}

TEST(ANamedSpectrumOnALightIsReducedAndAnUnknownOneWarns) {
  const Converted a = ConvertLight("LightSource \"point\" \"spectrum I\" \"stdillum-A\"");
  CHECK(a.light.color[0] > a.light.color[2] * 3);
  CHECK(a.dropped.empty());
  const Converted file = ConvertLight("LightSource \"point\" \"spectrum I\" \"lamp.spd\"");
  CheckRgb(file.light.color, {1, 1, 1});
  CHECK(HasDrop(file.dropped, "spectrum"));
}

TEST(ASampledSpectrumIsReducedToItsColour) {
  const Converted flat = ConvertLight("LightSource \"point\" \"spectrum I\" [ 400 3 700 3 ]");
  // The equal-energy white is not D65: in linear sRGB it is (1.2, 0.95, 0.91).
  CheckRgb(flat.light.color, {1.205, 0.948, 0.909}, 0.06);
  CHECK_NEAR(Luminance(flat.light.color), 1, 1e-3);
  const Converted red = ConvertLight("LightSource \"point\" \"spectrum I\" [ 400 0 580 0 650 1 700 1 ]");
  CHECK(red.light.color[0] > 2 * red.light.color[2]);
  CHECK(!ConvertLight("LightSource \"point\" \"spectrum I\" [ 500 1 400 1 ]").dropped.empty());
  // An odd number of values, and no luminance, are not usable samples.
  CHECK(!ConvertLight("LightSource \"point\" \"spectrum I\" [ 500 1 600 ]").dropped.empty());
  CHECK(!ConvertLight("LightSource \"point\" \"spectrum I\" [ 500 0 600 0 ]").dropped.empty());
}

TEST(ASampledSpectrumIsZeroOutsideItsSamples) {
  // pbrt's PiecewiseLinearSpectrum returns 0 below the first and above the last
  // wavelength. A flat band from 500 to 600 nm is green-yellow with almost no
  // blue; holding the end values would extend it to the whole spectrum and give
  // the near-white of an equal-energy spectrum (blue 0.91).
  const Converted band = ConvertLight("LightSource \"point\" \"spectrum I\" [ 500 2 600 2 ]");
  CHECK(band.light.color[2] < 0.3);
  CHECK(band.light.color[1] > band.light.color[0]);
  CHECK_NEAR(Luminance(band.light.color), 1, 0.03);  // clamping to the gamut shifts Y a little
}

TEST(BadColoursAreIgnoredWithAWarning) {
  const Converted neg = ConvertLight("LightSource \"point\" \"rgb I\" [ -1 1 1 ]");
  CheckRgb(neg.light.color, {1, 1, 1});
  CHECK(!neg.dropped.empty());
  const Converted two = ConvertLight("LightSource \"point\" \"rgb I\" [ 1 1 ]");
  CheckRgb(two.light.color, {1, 1, 1});
  const Converted t = ConvertLight("LightSource \"point\" \"blackbody I\" -5");
  CheckRgb(t.light.color, {1, 1, 1});
  const Converted wrong = ConvertLight("LightSource \"point\" \"float I\" 4");
  CheckRgb(wrong.light.color, {1, 1, 1});
  CHECK(!wrong.dropped.empty());
}

TEST(ANegativeScaleIsIgnored) {
  const Converted c = ConvertLight("LightSource \"point\" \"float scale\" -2");
  CHECK_NEAR(c.light.intensity, 1, 0);
  CHECK(!c.dropped.empty());
}

TEST(LightColoursAreReadInTheirColourSpace) {
  // Rec. 2020 and P3 share D65 with Rec. 709: white stays white and a primary
  // goes through the change of primaries (Rec. 2020 green is outside Rec. 709,
  // so its red and blue are clamped, noted).
  const Converted white = ConvertLight("ColorSpace \"rec2020\"\nLightSource \"point\"");
  CheckRgb(white.light.color, {1, 1, 1}, 1e-4);
  const Converted green =
      ConvertLight("ColorSpace \"rec2020\"\nLightSource \"point\" \"rgb I\" [0 1 0]");
  CHECK_NEAR(green.light.color[1], 1.1329, 1e-3);
  CHECK_NEAR(green.light.color[0], 0, 0);
  const Converted p3 = ConvertLight("ColorSpace \"dci-p3\"\nLightSource \"point\" \"rgb I\" [1 0 0]");
  CHECK_NEAR(p3.light.color[0], 1.2249, 1e-3);
  // ACES2065-1: the default light is the ACES D60 illuminant, warmer than D65
  // (pbrt does not adapt it), with luminance 1.
  const Converted aces = ConvertLight("ColorSpace \"aces2065-1\"\nLightSource \"point\"");
  CHECK(aces.light.color[0] > aces.light.color[2]);
  CHECK_NEAR(Luminance(aces.light.color), 1, 2e-3);
  Rgb d60;
  CHECK(NamedIlluminantRgb("illum-acesD60", &d60));
  CheckRgb(aces.light.color, d60, 2e-3);
  // The colour space is part of the graphics state.
  const Converted scoped = ConvertLight(
      "AttributeBegin\nColorSpace \"aces2065-1\"\nAttributeEnd\nLightSource \"point\"");
  CheckRgb(scoped.light.color, {1, 1, 1}, 0);
}

TEST(IlluminantColourSpaceConversion) {
  Rgb out;
  CHECK(IlluminantRgbToLinearRec709({0.2, 0.5, 0.9}, "srgb", &out));
  CheckRgb(out, {0.2, 0.5, 0.9}, 0);
  CHECK(!IlluminantRgbToLinearRec709({1, 1, 1}, "adobe-rgb", &out));
  // AP0's white is (0.32168, 0.33767) in xy.
  CHECK(IlluminantRgbToLinearRec709({1, 1, 1}, "aces2065-1", &out));
  Rgb d60;  // the same white at luminance 1
  CHECK(NamedIlluminantRgb("illum-acesD60", &d60));
  CheckRgb(out, d60, 1e-9);
}

TEST(TheInfinitePortalIsReportedAndIgnored) {
  const Converted c = ConvertLight(
      "LightSource \"infinite\" \"rgb L\" [1 1 1] \"point3 portal\" [0 0 0 1 0 0 1 1 0 0 1 0]");
  CHECK(c.ok);
  CHECK(HasDrop(c.dropped, "portal"));
}

// ---------------------------------------------------------------------------
// area lights

TEST(ADiffuseAreaLightIsItsRadiance) {
  const ConvertedArea c = ConvertArea("AreaLightSource \"diffuse\" \"rgb L\" [ 17 12 4 ]", 1);
  CHECK(c.ok);
  CheckRgb(c.emission.color, {17, 12, 4});
  CHECK_NEAR(c.emission.luminance, 1, 0);
  CHECK(!c.emission.two_sided);
}

TEST(AreaLightScaleTwoSidedAndDefault) {
  const ConvertedArea c = ConvertArea(
      "AreaLightSource \"diffuse\" \"float scale\" 3 \"bool twosided\" true", 1);
  CheckRgb(c.emission.color, {1, 1, 1});
  CHECK_NEAR(c.emission.luminance, 3, 0);
  CHECK(c.emission.two_sided);
}

TEST(AreaLightPowerDependsOnAreaAndSides) {
  // pbrt: scale *= power / (sides * area * pi), per light (per triangle for a mesh).
  const ConvertedArea one = ConvertArea("AreaLightSource \"diffuse\" \"float power\" 20", 2);
  CHECK_NEAR(one.emission.luminance, 20 / (2 * kPi), 1e-9);
  const ConvertedArea two =
      ConvertArea("AreaLightSource \"diffuse\" \"float power\" 20 \"bool twosided\" true", 2);
  CHECK_NEAR(two.emission.luminance, 20 / (4 * kPi), 1e-9);
  const ConvertedArea scaled =
      ConvertArea("AreaLightSource \"diffuse\" \"float power\" 20 \"float scale\" 0.5", 2);
  CHECK_NEAR(scaled.emission.luminance, 0.5 * 20 / (2 * kPi), 1e-9);
  // The colour is not normalised by power.
  const ConvertedArea rgb =
      ConvertArea("AreaLightSource \"diffuse\" \"rgb L\" [4 2 1] \"float power\" 20", 2);
  CheckRgb(rgb.emission.color, {4, 2, 1});
}

TEST(AreaLightPowerWithoutAnAreaIsIgnored) {
  const ConvertedArea c = ConvertArea("AreaLightSource \"diffuse\" \"float power\" 20", 0);
  CHECK_NEAR(c.emission.luminance, 1, 0);
  CHECK(HasDrop(c.dropped, "power"));
}

TEST(AreaLightBlackbodyAndImage) {
  const ConvertedArea b = ConvertArea("AreaLightSource \"diffuse\" \"blackbody L\" 4000", 1);
  CHECK_NEAR(Luminance(b.emission.color), 1, 1e-3);
  const ConvertedArea image = ConvertArea("AreaLightSource \"diffuse\" \"string filename\" \"e.png\"", 1);
  CHECK(image.ok);
  CheckRgb(image.emission.color, {1, 1, 1});
  CHECK(HasDrop(image.dropped, "image"));
}

TEST(OtherAreaLightTypesAreDropped) {
  const ConvertedArea c = ConvertArea("AreaLightSource \"projection\"", 1);
  CHECK(!c.ok);
}

// ---------------------------------------------------------------------------
// the area pbrt uses for power

namespace {

double AreaOf(const std::string& shape, const std::string& prelude = "", bool* uneven = nullptr) {
  const SceneDescription scene = ParseOk("WorldBegin\n" + prelude + "\n" + shape + "\n");
  CHECK_EQ(scene.shapes.size(), size_t(1));
  Problems problems;
  std::vector<Dropped> dropped;
  GeometryReport report{&problems, &dropped};
  GeometryBuilder builder{GeometryOptions()};
  ShapeGeometry geometry;
  CHECK(builder.Build(scene.shapes[0], &report, &geometry));
  return PrimitiveArea(scene.shapes[0], geometry, uneven);
}

}  // namespace

TEST(QuadricAreasAreObjectSpaceAsInPbrt) {
  CHECK_NEAR(AreaOf("Shape \"sphere\" \"float radius\" 2"), 16 * kPi, 1e-9);
  // The transform's scale does not enter, which is what pbrt does.
  CHECK_NEAR(AreaOf("Shape \"sphere\" \"float radius\" 2", "Scale 3 3 3"), 16 * kPi, 1e-9);
  CHECK_NEAR(AreaOf("Shape \"sphere\" \"float zmin\" 0 \"float phimax\" 180"), kPi * 1 * 1, 1e-9);
  CHECK_NEAR(AreaOf("Shape \"disk\""), kPi, 1e-9);
  CHECK_NEAR(AreaOf("Shape \"disk\" \"float innerradius\" 0.5"), kPi * 0.75, 1e-9);
  CHECK_NEAR(AreaOf("Shape \"cylinder\" \"float radius\" 1"), 4 * kPi, 1e-9);
  CHECK_NEAR(AreaOf("Shape \"cylinder\" \"float zmin\" 3 \"float zmax\" 1 \"float phimax\" 90"),
             2 * kPi / 2, 1e-9);
}

TEST(MeshAreaIsTheMeanFaceAreaInWorldSpace) {
  const std::string quad =
      "Shape \"trianglemesh\" \"point3 P\" [0 0 0 2 0 0 2 1 0 0 1 0] "
      "\"integer indices\" [0 1 2 0 2 3]";
  bool uneven = true;
  CHECK_NEAR(AreaOf(quad, "", &uneven), 1, 1e-9);  // two triangles of area 1
  CHECK(!uneven);
  CHECK_NEAR(AreaOf(quad, "Scale 2 2 2"), 4, 1e-9);  // a mesh is in world space
  const std::string mixed =
      "Shape \"trianglemesh\" \"point3 P\" [0 0 0 2 0 0 0 2 0 4 0 0 4 4 0] "
      "\"integer indices\" [0 1 2 1 3 4]";
  CHECK_NEAR(AreaOf(mixed, "", &uneven), (2 + 4) / 2.0, 1e-9);
  CHECK(uneven);
}

int main() { return RUN_ALL_TESTS(); }
