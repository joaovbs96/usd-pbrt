// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// Matching the albedo of pbrt's `coateddiffuse` to OpenPBR's `base_color`: a
// random-walk model of the layered BSDF (a diffuse base under a dielectric
// coat) and OpenPBR's coat darkening, matched on the cosine-weighted
// hemispherical albedo (what a surface averages under uniform light). The
// head-on versions are kept for reference. No OpenUSD here.

#ifndef USD_PBRT_COATED_DIFFUSE_H
#define USD_PBRT_COATED_DIFFUSE_H

#include "usd_scene_import/io/math.h"

namespace usd_pbrt {

using usd_scene_import::Vec3;

// Constants of a diffuse base under a dielectric coat seen head-on, in a
// random-walk model of a layered BSDF with no scattering in the coat: `t0` is
// the chance to enter and cross the coat once, `e` to leave after a diffuse
// bounce, `k` to come back to the base (internal reflection, two crossings).
// `thickness` is the optical thickness of the coat's absorption-only medium:
// each crossing at cosine mu is attenuated by exp(-thickness / mu).
struct CoatedDiffuseTerms {
  double t0 = 0, e = 0, k = 0;
};
CoatedDiffuseTerms CoatedDiffuseHeadOnTerms(double eta, double alpha, double thickness);

// Diffuse albedo seen head-on of a base with albedo `reflectance` (0 to 1)
// under that coat, after `max_depth` random-walk steps: the geometric series of
// base bounces cut after ceil(max_depth / 2) terms.
double CoatedDiffuseAlbedo(double reflectance, double eta, double alpha, double thickness,
                           int max_depth);

// The two constants of OpenPBR's diffuse base under a coat (coat_weight 1) seen
// head-on: base colour b has the albedo c b / (1 - kc b), where `c` is the coat's
// throughput times (1 - kc) and `kc` the coat's internal reflection. The coat's
// reflection is the specification's, with the exact Fresnel reflectance of its
// IOR (usd_scene_import::OpenPbrCoatDirAlbedo), as renderers that follow it
// layer the coat; MaterialX's analytic fit reflects far more at low IORs.
struct OpenPbrCoat {
  double c = 0, kc = 0;
  // The coat's own albedo (its reflection of light from outside).
  double reflection = 0;
};
OpenPbrCoat OpenPbrCoatTerms(double eta, double alpha);
// The same for the cosine-weighted hemispherical average over the view
// direction: `c` is (1 - hemispherical coat albedo) (1 - kc).
OpenPbrCoat OpenPbrHemisphericalCoatTerms(double eta, double alpha);

// The OpenPBR `base_color` whose head-on albedo under `coat_weight 1` equals
// `target`: OpenPBR darkens the base by b (1 - Kc) / (1 - b Kc) and the coat
// layer passes (1 - E_coat). Clamped to [0, 1]; `clamped` (may be null) counts
// the channels that were out of OpenPBR's range.
Vec3 OpenPbrBaseColorForCoatedAlbedo(const Vec3& target, double eta, double alpha, int* clamped);
// The same for the given coat terms (head-on or hemispherical).
Vec3 OpenPbrBaseColorForCoatedAlbedo(const Vec3& target, const OpenPbrCoat& coat, int* clamped);

// The colour (linear Rec. 709, channels at least 0) of the head-on diffuse albedo
// of a base with the RGB reflectance `reflectance`. pbrt renders spectrally: it
// turns the RGB reflectance into a smooth spectrum, so the bounces inside the
// layer multiply that spectrum and a saturated colour does not follow the
// per-channel products of an RGB renderer (a red of 1 loses energy where its
// spectrum is below 1). The albedo is evaluated per wavelength on a fitted
// spectrum and converted back to RGB; when no spectrum fits, per channel.
Vec3 CoatedDiffuseAlbedoRgb(const Vec3& reflectance, double eta, double alpha, double thickness,
                            int max_depth);

// The three layer constants averaged over the incident direction, cosine
// weighted: `t0` is the mean chance to enter and cross the coat (`e` and `k` do
// not depend on the incident direction), `reflection` the mean reflection of
// the coat's interface (pbrt's specular lobe of the layer).
struct CoatedDiffuseHemiTerms {
  CoatedDiffuseTerms layer;
  double reflection = 0;
};
CoatedDiffuseHemiTerms CoatedDiffuseHemisphericalTerms(double eta, double alpha, double thickness);

// Everything the base colour match needs, for the cosine-weighted hemispherical
// albedo: the pbrt layer constants, OpenPBR's coat terms, and `offset`, the
// difference between pbrt's coat reflection and OpenPBR's (added to the diffuse
// part so that the totals agree).
struct CoatedDiffuseFit {
  CoatedDiffuseTerms layer;
  OpenPbrCoat coat;
  double offset = 0;
};
CoatedDiffuseFit CoatedDiffuseHemisphericalFit(double eta, double alpha, double thickness);

// Diffuse part of the hemispherical albedo of a base with albedo `reflectance`
// (0 to 1): the series of CoatedDiffuseAlbedo with the averaged `t0`.
double CoatedDiffuseHemisphericalAlbedo(double reflectance, double eta, double alpha,
                                        double thickness, int max_depth);

// CoatedDiffuseAlbedoRgb with the hemispherical albedo.
Vec3 CoatedDiffuseHemisphericalAlbedoRgb(const Vec3& reflectance, double eta, double alpha,
                                         double thickness, int max_depth);

// The OpenPBR `base_color` that gives a coated base the same cosine-weighted
// hemispherical albedo as pbrt's `coateddiffuse`, coat reflection included:
// OpenPbrBaseColorForCoatedAlbedo of the diffuse part plus `offset`, with the
// hemispherical coat terms.
Vec3 MatchCoatedDiffuseBaseColor(const Vec3& reflectance, double eta, double alpha,
                                 double thickness, int max_depth, int* clamped);


// --- A conductor under a dielectric coat (pbrt's `coatedconductor`) -----------
//
// The conductor is a GGX microfacet mirror of roughness `conductor_alpha` and
// albedo `reflectance` at every angle. Light enters the coat, crosses it, is
// reflected by the conductor, crosses back and leaves or is reflected inside
// again (a rough conductor sends some of it past the critical angle, where the
// coat traps it); each crossing at cosine mu is attenuated by
// exp(-thickness / mu).

// Cosine-weighted hemispherical albedo of pbrt's coated conductor, the coat's
// interface reflection included, after `max_depth` random-walk steps.
double CoatedConductorHemisphericalAlbedo(double reflectance, double eta, double alpha,
                                          double conductor_alpha, double thickness,
                                          int max_depth);

// Cosine-weighted hemispherical albedo of OpenPBR's metal at normal-incidence
// colour `f0` and edge tint `tint` (the F82 model of MaterialX's
// generalized_schlick_bsdf), for a smooth surface.
double OpenPbrMetalAlbedo(double f0, double tint);

// The same for a single incident direction of cosine `incident`.
double CoatedConductorAlbedo(double reflectance, double incident, double eta, double alpha,
                             double conductor_alpha, double thickness, int max_depth);

// OpenPBR's base darkening under a coat, (1 - K) / (1 - E K) with E the metal's
// base_color times specular_weight. `weight` is coat_darkening. K is blended
// from the smooth-base K (the coat's Fresnel reflectance at the view
// direction) to the rough-base K, 1 - (1 - F0) / eta^2, by `rough_blend`:
// MaterialX's open_pbr_surface uses the rough-base K for every base (1).
struct CoatDarkening {
  double weight = 1;
  double rough_blend = 1;
};

// The OpenPBR `specular_weight` that gives a coated metal (coat_weight 1,
// coat_ior `eta`, coat roughness alpha `alpha`) with `base_color` f0 and
// `specular_color` tint the luminance (Rec. 709) of pbrt's coated conductor of
// the same metal albedo and roughness alpha `conductor_alpha`: pbrt's coat
// absorbs, and its interface passes and traps light differently from OpenPBR's
// coat layer. Matched on the
// cosine-weighted hemispherical albedo, or for one incident cosine `incident`
// when it is above 0. Clamped to [0, 1]; `clamped` (may be null) is set when
// the match needs more than 1. pbrt's conductor reflects the light refracted
// into the coat, so its albedo is that of the metal's curve at the refracted
// cosines. `openpbr_coat_alpha` is the alpha of OpenPBR's coat when it differs
// from pbrt's (below 0: `alpha`).
double MatchCoatedConductorSpecularWeight(const Vec3& f0, const Vec3& tint, double eta,
                                          double alpha, double conductor_alpha,
                                          double thickness, int max_depth,
                                          const CoatDarkening& darkening, double incident,
                                          bool* clamped, double openpbr_coat_alpha = -1);

}  // namespace usd_pbrt

#endif  // USD_PBRT_COATED_DIFFUSE_H
