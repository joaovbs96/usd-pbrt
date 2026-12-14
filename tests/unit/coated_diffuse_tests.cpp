// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// The albedo model of pbrt's coated diffuse material and its match to OpenPBR's
// base colour.

#include <cmath>

#include "pbrt/coated_diffuse.h"
#include "test_support.h"
#include "usd_scene_import/io/microfacet.h"

using namespace usd_pbrt;
using usd_scene_import::Vec3;

TEST(CoatWithoutAbsorptionConservesEnergyForAWhiteBase) {
  // Smooth coat of index 1.5, no absorption: light that enters either leaves
  // or returns to the white base, so the internal leave and return chances add
  // to one (e + k = 1) and, with all bounces, the albedo is the entry
  // transmission 1 - 0.04.
  const CoatedDiffuseTerms t = CoatedDiffuseHeadOnTerms(1.5, 0, 0);
  CHECK_NEAR(t.t0, 0.96, 1e-9);
  CHECK_NEAR(t.e + t.k, 1.0, 1e-6);
  // The diffuse internal reflectance of n = 1.5 is about 0.6.
  CHECK_NEAR(t.k, 0.596, 0.01);
  CHECK_NEAR(CoatedDiffuseAlbedo(1.0, 1.5, 0, 0, 2000), 0.96, 1e-4);
}

TEST(CoatThicknessAbsorbsLight) {
  const double thin = CoatedDiffuseAlbedo(0.8, 1.5, 0, 0.0, 10);
  const double thick = CoatedDiffuseAlbedo(0.8, 1.5, 0, 0.2, 10);
  CHECK(thick < thin);
  // The entry loses exp(-thickness) at normal incidence.
  CHECK_NEAR(CoatedDiffuseHeadOnTerms(1.5, 0, 0.2).t0, 0.96 * std::exp(-0.2), 1e-9);
}

TEST(CoatedAlbedoRisesWithTheBaseAndIsZeroForABlackBase) {
  CHECK_EQ(CoatedDiffuseAlbedo(0.0, 1.5, 0, 0.01, 10), 0.0);
  double last = 0;
  for (double r : {0.1, 0.3, 0.5, 0.7, 0.9}) {
    const double a = CoatedDiffuseAlbedo(r, 1.5, 0, 0.01, 10);
    CHECK(a > last);
    last = a;
  }
}

TEST(FewerBouncesLoseLight) {
  // max_depth 2 allows one base bounce: the albedo is t0 e R.
  const CoatedDiffuseTerms t = CoatedDiffuseHeadOnTerms(1.5, 0, 0.01);
  CHECK_NEAR(CoatedDiffuseAlbedo(0.9, 1.5, 0, 0.01, 2), t.t0 * t.e * 0.9, 1e-12);
  CHECK(CoatedDiffuseAlbedo(0.9, 1.5, 0, 0.01, 20) > CoatedDiffuseAlbedo(0.9, 1.5, 0, 0.01, 2));
}

TEST(RoughCoatLosesLittleEnergyAtLowRoughness) {
  // A nearly smooth microfacet interface behaves like the smooth one.
  const double smooth = CoatedDiffuseAlbedo(0.5, 1.5, 0, 0.01, 10);
  const double rough = CoatedDiffuseAlbedo(0.5, 1.5, 0.005, 0.01, 10);
  CHECK_NEAR(rough, smooth, 0.01);
  // A rough one stays within a sensible range.
  const double rougher = CoatedDiffuseAlbedo(0.5, 1.5, 0.5, 0.01, 10);
  CHECK(rougher > 0.2 && rougher < 0.5);
}

TEST(OpenPbrBaseColorMatchesTheTargetAlbedo) {
  // Inverting OpenPBR's base darkening b (1 - Kc) / (1 - b Kc) times the coat
  // throughput: feeding the albedo OpenPBR gives for base b back in must return b.
  const double eta = 1.5, alpha = 0.01;
  const double kc = 1 - (1 - std::pow((eta - 1) / (eta + 1), 2)) / (eta * eta);
  const double throughput = 1 - usd_scene_import::OpenPbrCoatDirAlbedo(1, eta, alpha);
  for (double b : {0.1, 0.4, 0.8}) {
    const double albedo = throughput * b * (1 - kc) / (1 - b * kc);
    int clamped = 0;
    const Vec3 back = OpenPbrBaseColorForCoatedAlbedo({albedo, albedo, albedo}, eta, alpha, &clamped);
    CHECK_NEAR(back[0], b, 1e-9);
    CHECK_EQ(clamped, 0);
  }
}

TEST(MatchedBaseColorIsClampedAndCounted) {
  int clamped = 0;
  // An albedo above what the coat lets through needs b above 1.
  const Vec3 c = OpenPbrBaseColorForCoatedAlbedo({0.99, 0.5, 0.0}, 1.5, 0.01, &clamped);
  CHECK_EQ(clamped, 1);
  CHECK_NEAR(c[0], 1.0, 1e-12);
  CHECK_NEAR(c[2], 0.0, 1e-12);
  clamped = 0;
  const Vec3 m = MatchCoatedDiffuseBaseColor({0.5, 0.25, 0.0}, 1.5, 0.01, 0.01, 10, &clamped);
  CHECK_EQ(clamped, 0);
  CHECK(m[0] > m[1] && m[1] > m[2]);
  // pbrt's diffuse layer under a coat and OpenPBR's both lose about half of a
  // 0.5 base (internal reflection returns most of it), so the match stays near 0.5.
  CHECK(m[0] > 0.4 && m[0] < 0.6);
}

TEST(CoatedAlbedoMatchesAlbedosMeasuredWithPbrt) {
  // Head-on diffuse albedos of pbrt-v4's CoatedDiffuseBxDF in a white furnace
  // (reflectance, eta, alpha, thickness, albedo), each pbrt value being the
  // measured total minus the coat's own specular reflection (the second number
  // of each pair). The model is a few-percent approximation of the random walk.
  struct Point {
    double r, eta, alpha, thickness, albedo;
  };
  const Point points[] = {
      {0.5, 1.5, 0.001, 0.01, 0.3037 - 0.0385}, {1, 1.5, 0.3, 0.01, 0.6565 - 0.0344},
      {0.9, 2, 0.1, 0.1, 0.3568 - 0.1067},     {0.75, 1.33, 0.1, 0.001, 0.5888 - 0.0198},
      {1, 2, 0.001, 0.01, 0.6831 - 0.1081},    {1, 1.5, 0.001, 0.1, 0.544 - 0.0385},
  };
  for (const Point& p : points)
    CHECK_NEAR(CoatedDiffuseAlbedo(p.r, p.eta, p.alpha, p.thickness, 10), p.albedo, 0.015);
  // maxdepth 100: the walk is not cut after five base bounces any more.
  CHECK_NEAR(CoatedDiffuseAlbedo(1, 1.5, 0.001, 0.01, 100) + 0.0385, 0.910, 0.01);
}

TEST(ASaturatedReflectanceIsEvaluatedOnItsSpectrum) {
  // pbrt-v4 furnace renders (uniform white environment, coat of index 1.5,
  // smooth, maxdepth 10) of a coated diffuse with reflectance (1, 0.378676,
  // 0.013473) gave the colour (0.742, 0.228, 0.034); the coat's own
  // reflection of 0.04 is part of that. Per channel the RGB model gives 0.825
  // for red; on the spectrum it is 0.70.
  const Vec3 a = CoatedDiffuseAlbedoRgb({1, 0.378676, 0.013473}, 1.5, 0.001, 0.01, 10);
  CHECK_NEAR(a[0] + 0.04, 0.742, 0.01);
  CHECK_NEAR(a[1] + 0.04, 0.228, 0.01);
  CHECK_NEAR(a[2], 0.0, 0.01);  // the spectrum's blue is below zero: clamped
  CHECK(a[0] < CoatedDiffuseAlbedo(1.0, 1.5, 0.001, 0.01, 10) - 0.08);
}

TEST(AGreyReflectanceKeepsItsPerChannelAlbedo) {
  const Vec3 a = CoatedDiffuseAlbedoRgb({0.5, 0.5, 0.5}, 1.5, 0.001, 0.01, 10);
  const double expected = CoatedDiffuseAlbedo(0.5, 1.5, 0.001, 0.01, 10);
  for (double c : a) CHECK_NEAR(c, expected, 2e-3);
  CHECK_NEAR(a[0] + 0.04, 0.3035, 0.01);  // the same furnace render with a grey base
}

TEST(HemisphericalAlbedoMatchesAlbedosMeasuredWithPbrt) {
  // Cosine-weighted hemispherical albedos of pbrt-v4's CoatedDiffuseBxDF in a
  // white furnace (coat index 1.5, thickness 0.01, maxdepth 10), integrated
  // from furnace renders at eight view angles between 0 and 85 degrees
  // (trapezoid rule, so each value is good to about half a percent): the coat's
  // reflection plus the diffuse part. Roughness 0.5 is alpha sqrt(0.5) and
  // roughness 0.01 is alpha 0.1.
  struct Point {
    double r, alpha, total;
  };
  const Point points[] = {
      {0.0, 0.70710678, 0.0297}, {0.2, 0.70710678, 0.0935}, {0.5, 0.70710678, 0.1998},
      {0.85, 0.70710678, 0.3434}, {0.0, 0.1, 0.0761},       {0.2, 0.1, 0.1575},
      {0.5, 0.1, 0.3235},         {0.85, 0.1, 0.6302},
  };
  for (const Point& p : points) {
    const CoatedDiffuseHemiTerms t = CoatedDiffuseHemisphericalTerms(1.5, p.alpha, 0.01);
    const double total =
        t.reflection + CoatedDiffuseHemisphericalAlbedo(p.r, 1.5, p.alpha, 0.01, 10);
    CHECK_NEAR(total, p.total, 0.015 * p.total + 0.002);
  }
}

TEST(HemisphericalTermsOfASmoothCoatAreFresnelAverages) {
  // A smooth coat reflects the cosine-weighted average of Fresnel's term, which
  // for index 1.5 is about 0.092; OpenPBR's coat agrees, so the totals differ
  // by almost nothing.
  const CoatedDiffuseHemiTerms t = CoatedDiffuseHemisphericalTerms(1.5, 0, 0);
  CHECK_NEAR(t.reflection, 0.092, 0.002);
  CHECK(CoatedDiffuseHemisphericalTerms(1.5, 0, 0).layer.t0 < 1 - t.reflection + 1e-9);
  CHECK_NEAR(CoatedDiffuseHemisphericalFit(1.5, 0.001, 0.01).offset, 0.0, 0.005);
}

TEST(HemisphericalMatchGivesOpenPbrTheSameTotalAsPbrt) {
  // OpenPBR's hemispherical total for the returned base colour (the coat's
  // albedo plus c b / (1 - kc b)) is pbrt's total, unless the base colour is
  // clamped.
  for (double alpha : {0.001, 0.1, 0.70710678}) {
    const CoatedDiffuseFit fit = CoatedDiffuseHemisphericalFit(1.5, alpha, 0.01);
    for (double r : {0.2, 0.5, 0.85}) {
      int clamped = 0;
      const double b =
          MatchCoatedDiffuseBaseColor({r, r, r}, 1.5, alpha, 0.01, 10, &clamped)[0];
      CHECK_EQ(clamped, 0);
      const double openpbr = fit.coat.reflection + fit.coat.c * b / (1 - fit.coat.kc * b);
      const double pbrt = fit.coat.reflection + fit.offset +
                          CoatedDiffuseHemisphericalAlbedo(r, 1.5, alpha, 0.01, 10);
      CHECK_NEAR(openpbr, pbrt, 1e-6);
    }
  }
}

TEST(HemisphericalBaseColorOfARoughCoatIsBelowTheHeadOnMatch) {
  // pbrt's rough coat darkens with the angle while OpenPBR's brightens, so the
  // head-on match is too bright on average. Values at roughness 0.5 (alpha
  // 0.707), reflectance 0.5: the head-on match gave 0.356.
  const double alpha = 0.70710678;
  CHECK(CoatedDiffuseHeadOnTerms(1.5, alpha, 0.01).t0 >
        CoatedDiffuseHemisphericalTerms(1.5, alpha, 0.01).layer.t0);
  const double d = CoatedDiffuseAlbedo(0.5, 1.5, alpha, 0.01, 10);
  const double head_on = OpenPbrBaseColorForCoatedAlbedo({d, d, d}, 1.5, alpha, nullptr)[0];
  CHECK_NEAR(head_on, 0.356, 0.01);
  const Vec3 b = MatchCoatedDiffuseBaseColor({0.5, 0.5, 0.5}, 1.5, alpha, 0.01, 10, nullptr);
  CHECK_NEAR(b[0], 0.333, 0.01);
  const Vec3 clear = MatchCoatedDiffuseBaseColor({0.5, 0.5, 0.5}, 1.5, 0.1, 0.01, 10, nullptr);
  CHECK_NEAR(clear[0], 0.469, 0.01);
}


TEST(ASmoothClearCoatOverAWhiteMirrorReflectsEverything) {
  CHECK_NEAR(CoatedConductorHemisphericalAlbedo(1, 1.5, 0, 0, 0, 100000), 1.0, 1e-6);
  CHECK_NEAR(CoatedConductorAlbedo(1, 1, 1.5, 0, 0, 0, 100000), 1.0, 1e-6);
}

TEST(CoatedConductorHeadOnIsTheSeriesOfASmoothSlab) {
  // F + (1 - F)^2 T R / (1 - F T R), T = exp(-2 thickness), head-on.
  const double f = 0.04, t = std::exp(-0.2), r = 0.8;
  CHECK_NEAR(CoatedConductorAlbedo(r, 1, 1.5, 0, 0, 0.1, 100000),
             f + (1 - f) * (1 - f) * t * r / (1 - f * t * r), 1e-4);
  // max_depth 2: one conductor bounce.
  CHECK_NEAR(CoatedConductorAlbedo(r, 1, 1.5, 0, 0, 0.1, 2), f + (1 - f) * (1 - f) * t * r, 1e-6);
}

TEST(CoatedConductorLosesLightToThicknessAndRoughness) {
  const double clear = CoatedConductorHemisphericalAlbedo(0.9, 1.5, 0, 0, 0, 10);
  CHECK(CoatedConductorHemisphericalAlbedo(0.9, 1.5, 0, 0, 0.01, 10) < clear);
  CHECK(CoatedConductorHemisphericalAlbedo(0.9, 1.5, 0.1, 0, 0, 10) < clear);
  CHECK(CoatedConductorHemisphericalAlbedo(0.9, 1.5, 0.3, 0, 0, 10) <
        CoatedConductorHemisphericalAlbedo(0.9, 1.5, 0.1, 0, 0, 10));
}

TEST(ARoughConductorUnderASmoothCoatLosesTrappedLight) {
  // Without absorption or a bounce limit a white conductor keeps its energy
  // apart from the microfacet losses; with pbrt's bounce limit the light the
  // coat traps above a rough conductor is lost.
  const double mirror = CoatedConductorHemisphericalAlbedo(0.9, 1.5, 0, 0, 0.01, 10);
  const double rough = CoatedConductorHemisphericalAlbedo(0.9, 1.5, 0, 0.22, 0.01, 10);
  CHECK(rough < mirror);
  CHECK(rough > 0.5 * mirror);
  CHECK_NEAR(CoatedConductorHemisphericalAlbedo(0.9, 1.5, 0, 0.0005, 0.01, 10), mirror, 1e-9);
}

TEST(OpenPbrMetalWithAWhiteTintHasSchlicksAlbedo) {
  for (double f0 : {0.0, 0.3, 0.9, 1.0})
    CHECK_NEAR(OpenPbrMetalAlbedo(f0, 1), f0 + (1 - f0) / 21, 1e-5);
  // A tint below 1 lowers the albedo.
  CHECK(OpenPbrMetalAlbedo(0.5, 0.5) < OpenPbrMetalAlbedo(0.5, 1));
}

TEST(CoatedConductorWeightCompensatesTheCoatsLosses) {
  const Vec3 gold{1, 0.754, 0.277}, tint{0.986, 1, 1};
  const CoatDarkening none{0, 1}, materialx{1, 1}, smooth{1, 0};
  bool clamped = true;
  // A smooth clear coat head-on without darkening: OpenPBR and the slab
  // nearly agree.
  const double w0 = MatchCoatedConductorSpecularWeight(gold, tint, 1.5, 0, 0, 0, 10, none, 1, &clamped);
  CHECK(!clamped);
  CHECK_NEAR(w0, 1.0, 0.01);
  // A thicker coat absorbs more and needs a lower weight.
  const double w1 =
      MatchCoatedConductorSpecularWeight(gold, tint, 1.5, 0.14, 0, 0.01, 10, none, 0, nullptr);
  const double w2 =
      MatchCoatedConductorSpecularWeight(gold, tint, 1.5, 0.14, 0, 0.1, 10, none, 0, nullptr);
  CHECK(w1 < 1);
  CHECK(w2 < w1);
  // OpenPBR's darkening already removes light: the weight is higher with it,
  // and higher with the rough-base K than with the smooth-base K.
  const double wm =
      MatchCoatedConductorSpecularWeight(gold, tint, 1.5, 0.14, 0, 0.01, 10, materialx, 0, nullptr);
  const double ws =
      MatchCoatedConductorSpecularWeight(gold, tint, 1.5, 0.14, 0, 0.01, 10, smooth, 0, nullptr);
  CHECK(ws >= w1);
  CHECK(wm >= ws);
  CHECK(wm <= 1);
}

int main() { return RUN_ALL_TESTS(); }
