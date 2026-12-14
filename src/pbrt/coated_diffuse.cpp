// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0

#include "pbrt/coated_diffuse.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <tuple>
#include <vector>

#include "usd_scene_import/io/microfacet.h"
#include "usd_scene_import/io/spectrum_uplift.h"

namespace usd_pbrt {

using usd_scene_import::DielectricFresnel;
using usd_scene_import::kPi;

namespace {

// Cosine-weighted hemisphere average of f(mu): the integral of f(mu) 2 mu dmu.
template <class F>
double CosineAverage(F f, int n) {
  double sum = 0;
  for (int i = 0; i < n; ++i) {
    const double mu = (i + 0.5) / n;
    sum += f(mu) * 2 * mu;
  }
  return sum / n;
}

// Smith Lambda of an isotropic GGX distribution at cosine mu.
double GgxLambda(double mu, double alpha) {
  const double tan2 = (1 - mu * mu) / std::max(mu * mu, 1e-12);
  return (std::sqrt(1 + alpha * alpha * tan2) - 1) / 2;
}

// A dielectric interface hit at cosine `mu` (relative index `eta`), integrated
// over the visible normals with an n x n stratified sample of the visible
// normal distribution (Heitz 2018). Calls visit(weight, |cos out|, reflected)
// for every reflected or refracted direction that stays on its side. An `eta`
// of 0 is a microfacet mirror (reflectance 1, nothing transmitted): a
// conductor whose Fresnel factor is applied separately.
template <class Visit>
void DielectricScatter(double mu, double eta, double alpha, Visit visit, int n = 32) {
  const double s = std::sqrt(std::max(0.0, 1 - mu * mu));
  double vx = alpha * s, vz = mu;
  const double vl = std::hypot(vx, vz);
  vx /= vl;
  vz /= vl;
  const double lam_o = GgxLambda(mu, alpha), g1 = 1 / (1 + lam_o), w = 1.0 / (n * n);
  for (int i = 0; i < n; ++i) {
    for (int j = 0; j < n; ++j) {
      const double r = std::sqrt((i + 0.5) / n), phi = 2 * kPi * (j + 0.5) / n;
      const double t1 = r * std::cos(phi), h = std::sqrt(std::max(0.0, 1 - t1 * t1));
      const double q = 0.5 * (1 + vz);
      const double t2 = (1 - q) * h + q * r * std::sin(phi);
      const double t3 = std::sqrt(std::max(0.0, 1 - t1 * t1 - t2 * t2));
      double mx = alpha * (-t2 * vz + t3 * vx), my = alpha * t1;
      double mz = std::max(1e-6, t2 * vx + t3 * vz);
      const double ml = std::sqrt(mx * mx + my * my + mz * mz);
      mx /= ml;
      my /= ml;
      mz /= ml;
      const double c = s * mx + mu * mz;
      const double fr = eta > 0 ? DielectricFresnel(c, eta) : 1.0;
      const double rz = 2 * c * mz - mu;
      if (rz > 0) visit(fr / (1 + lam_o + GgxLambda(rz, alpha)) / g1 * w, rz, true);
      if (eta <= 0) continue;
      const double sin2_t = (1 - c * c) / (eta * eta);
      if (sin2_t < 1) {
        const double tz = -mu / eta + (c / eta - std::sqrt(1 - sin2_t)) * mz;
        if (tz < 0) visit((1 - fr) / (1 + lam_o + GgxLambda(-tz, alpha)) / g1 * w, -tz, false);
      }
    }
  }
}

}  // namespace

OpenPbrCoat OpenPbrCoatTerms(double eta, double alpha) {
  OpenPbrCoat t;
  t.kc = 1 - (1 - std::pow((eta - 1) / (eta + 1), 2)) / (eta * eta);
  t.reflection = usd_scene_import::OpenPbrCoatDirAlbedo(1, eta, alpha);
  t.c = (1 - t.reflection) * (1 - t.kc);
  return t;
}

OpenPbrCoat OpenPbrHemisphericalCoatTerms(double eta, double alpha) {
  OpenPbrCoat t = OpenPbrCoatTerms(eta, alpha);
  t.reflection = usd_scene_import::OpenPbrCoatAlbedo(eta, alpha);
  t.c = (1 - t.reflection) * (1 - t.kc);
  return t;
}

CoatedDiffuseTerms CoatedDiffuseHeadOnTerms(double eta, double alpha, double thickness) {
  static std::map<std::tuple<double, double, double>, CoatedDiffuseTerms> cache;
  const auto key = std::make_tuple(eta, alpha, thickness);
  if (auto it = cache.find(key); it != cache.end()) return it->second;
  const auto tr = [thickness](double mu) { return std::exp(-thickness / std::max(mu, 1e-9)); };
  CoatedDiffuseTerms terms;
  if (alpha < 1e-3) {
    // A perfectly smooth interface.
    const auto fi = [eta](double mu) { return DielectricFresnel(mu, 1 / eta); };
    terms.t0 = (1 - DielectricFresnel(1, eta)) * std::exp(-thickness);
    terms.e = CosineAverage([&](double mu) { return tr(mu) * (1 - fi(mu)); }, 2048);
    terms.k = CosineAverage([&](double mu) { return tr(mu) * tr(mu) * fi(mu); }, 2048);
  } else {
    DielectricScatter(1, eta, alpha, [&](double w, double mu, bool refl) {
      if (!refl) terms.t0 += w * tr(mu);
    });
    const int nmu = 32;
    for (int i = 0; i < nmu; ++i) {
      const double mu = std::sqrt((i + 0.5) / nmu);  // cosine-distributed inner directions
      DielectricScatter(mu, 1 / eta, alpha, [&](double w, double out, bool refl) {
        if (refl) terms.k += tr(mu) * w * tr(out) / nmu;
        else terms.e += tr(mu) * w / nmu;
      });
    }
  }
  cache[key] = terms;
  return terms;
}

CoatedDiffuseHemiTerms CoatedDiffuseHemisphericalTerms(double eta, double alpha,
                                                       double thickness) {
  static std::map<std::tuple<double, double, double>, CoatedDiffuseHemiTerms> cache;
  const auto key = std::make_tuple(eta, alpha, thickness);
  if (auto it = cache.find(key); it != cache.end()) return it->second;
  CoatedDiffuseHemiTerms out;
  out.layer = CoatedDiffuseHeadOnTerms(eta, alpha, thickness);
  out.layer.t0 = 0;
  const int n = 32;
  for (int i = 0; i < n; ++i) {
    const double mu = std::sqrt((i + 0.5) / n);  // cosine-distributed incident directions
    if (alpha < 1e-3) {
      const double f = DielectricFresnel(mu, eta);
      const double cos_t = std::sqrt(1 - (1 - mu * mu) / (eta * eta));
      out.reflection += f / n;
      out.layer.t0 += (1 - f) * std::exp(-thickness / cos_t) / n;
    } else {
      DielectricScatter(mu, eta, alpha, [&](double w, double cos_out, bool refl) {
        if (refl) out.reflection += w / n;
        else out.layer.t0 += w * std::exp(-thickness / std::max(cos_out, 1e-9)) / n;
      });
    }
  }
  cache[key] = out;
  return out;
}

CoatedDiffuseFit CoatedDiffuseHemisphericalFit(double eta, double alpha, double thickness) {
  const CoatedDiffuseHemiTerms t = CoatedDiffuseHemisphericalTerms(eta, alpha, thickness);
  CoatedDiffuseFit fit;
  fit.layer = t.layer;
  fit.coat = OpenPbrHemisphericalCoatTerms(eta, alpha);
  fit.offset = t.reflection - fit.coat.reflection;
  return fit;
}

namespace {

double LayerAlbedo(const CoatedDiffuseTerms& t, double reflectance, int max_depth) {
  const int bounces = std::clamp((max_depth + 1) / 2, 1, 1000);
  double sum = 0, x = 1;
  for (int i = 0; i < bounces; ++i) {
    sum += x;
    x *= reflectance * t.k;
  }
  return t.t0 * t.e * reflectance * sum;
}

}  // namespace

double CoatedDiffuseAlbedo(double reflectance, double eta, double alpha, double thickness,
                           int max_depth) {
  return LayerAlbedo(CoatedDiffuseHeadOnTerms(eta, alpha, thickness), reflectance, max_depth);
}

double CoatedDiffuseHemisphericalAlbedo(double reflectance, double eta, double alpha,
                                        double thickness, int max_depth) {
  return LayerAlbedo(CoatedDiffuseHemisphericalTerms(eta, alpha, thickness).layer, reflectance,
                     max_depth);
}

Vec3 OpenPbrBaseColorForCoatedAlbedo(const Vec3& target, double eta, double alpha, int* clamped) {
  return OpenPbrBaseColorForCoatedAlbedo(target, OpenPbrCoatTerms(eta, alpha), clamped);
}

Vec3 OpenPbrBaseColorForCoatedAlbedo(const Vec3& target, const OpenPbrCoat& coat, int* clamped) {
  Vec3 out{};
  for (size_t i = 0; i < 3; ++i) {
    const double d = target[i];
    const double b = d / (coat.c + coat.kc * d);
    if (clamped && (b > 1.005 || b < -0.005)) ++*clamped;
    out[i] = std::clamp(b, 0.0, 1.0);
  }
  return out;
}

namespace {

template <class Albedo>
Vec3 AlbedoRgb(const Vec3& reflectance, Albedo albedo) {
  Vec3 r{};
  for (size_t i = 0; i < 3; ++i) r[i] = std::clamp(reflectance[i], 0.0, 1.0);
  Vec3 target{};
  usd_scene_import::SigmoidSpectrum spectrum;
  // A grey has a flat spectrum, which is the per-channel case (and black has
  // no sigmoid spectrum).
  const bool grey = r[0] == r[1] && r[1] == r[2];
  if (!grey && usd_scene_import::FitSigmoidSpectrum(r, &spectrum)) {
    // The layers multiply the reflectance with itself at each wavelength; the
    // colour is taken from the resulting spectrum. Channels below zero (outside
    // the gamut) are zero in RGB.
    target = usd_scene_import::ReflectanceToLinearSrgb(
        [&](double nm) { return albedo(spectrum(nm)); });
    for (double& c : target) c = std::max(c, 0.0);
  } else {
    for (size_t i = 0; i < 3; ++i) target[i] = albedo(r[i]);
  }
  return target;
}

}  // namespace

Vec3 CoatedDiffuseAlbedoRgb(const Vec3& reflectance, double eta, double alpha, double thickness,
                            int max_depth) {
  return AlbedoRgb(reflectance, [&](double r) {
    return CoatedDiffuseAlbedo(r, eta, alpha, thickness, max_depth);
  });
}

Vec3 CoatedDiffuseHemisphericalAlbedoRgb(const Vec3& reflectance, double eta, double alpha,
                                         double thickness, int max_depth) {
  return AlbedoRgb(reflectance, [&](double r) {
    return CoatedDiffuseHemisphericalAlbedo(r, eta, alpha, thickness, max_depth);
  });
}

Vec3 MatchCoatedDiffuseBaseColor(const Vec3& reflectance, double eta, double alpha,
                                 double thickness, int max_depth, int* clamped) {
  const CoatedDiffuseFit fit = CoatedDiffuseHemisphericalFit(eta, alpha, thickness);
  Vec3 target =
      CoatedDiffuseHemisphericalAlbedoRgb(reflectance, eta, alpha, thickness, max_depth);
  for (double& c : target) c = std::max(c + fit.offset, 0.0);
  return OpenPbrBaseColorForCoatedAlbedo(target, fit.coat, clamped);
}


namespace {

// pbrt's coated conductor as a chain over the inner cosine of the light
// arriving down at the conductor, on `kBins` equal bins. Light enters the coat
// from outside, crosses it, is reflected by the conductor (a GGX microfacet
// mirror whose albedo is applied per bounce), crosses back and leaves through
// the interface or is reflected down again; every crossing at cosine mu is
// attenuated by exp(-thickness / mu). The first pass is evaluated at the exact
// directions (the exit chance changes sharply at the critical angle); later
// passes go through the bins: `exit[b]` is the chance that light arriving in
// bin b leaves after one conductor reflection, `back[b][j]` that it comes down
// again in bin j.
constexpr int kBins = 128;
struct CoatedConductorChain {
  double reflection = 0;
  double first_exit = 0;
  std::vector<double> first_back;
  std::vector<double> exit;
  std::vector<std::vector<double>> back;
};

int Bin(double mu) { return std::clamp(int(mu * kBins), 0, kBins - 1); }

// `incident`: the cosine of a single incident direction, or 0 for the
// cosine-weighted hemisphere.
const CoatedConductorChain& CoatedConductorPaths(double eta, double alpha, double conductor_alpha,
                                                 double thickness, double incident) {
  static std::map<std::tuple<double, double, double, double, double>, CoatedConductorChain> cache;
  const auto key = std::make_tuple(eta, alpha, conductor_alpha, thickness, incident);
  if (auto it = cache.find(key); it != cache.end()) return it->second;
  const auto tr = [thickness](double m) { return std::exp(-thickness / std::max(m, 1e-9)); };
  // Light going up at inner cosine mu with weight w (after its crossing):
  // what leaves, and what comes back down to the conductor, by bin.
  const auto pass = [&](double mu, double w, double* out, std::vector<double>& down, int n) {
    if (alpha < 1e-3) {
      const double f = DielectricFresnel(mu, 1 / eta);
      *out += w * (1 - f);
      down[Bin(mu)] += w * f * tr(mu);
    } else {
      DielectricScatter(mu, 1 / eta, alpha, [&](double v, double cos_out, bool refl) {
        if (refl) down[Bin(cos_out)] += w * v * tr(cos_out);
        else *out += w * v;
      }, n);
    }
  };
  // Light arriving down at the conductor at cosine mu with weight w: its
  // reflection, crossing up and pass through the interface.
  const auto bounce = [&](double mu, double w, double* out, std::vector<double>& down, int n) {
    if (conductor_alpha < 1e-3) {
      pass(mu, w * tr(mu), out, down, n);
    } else {
      DielectricScatter(mu, 0, conductor_alpha, [&](double v, double cos_out, bool) {
        pass(cos_out, w * v * tr(cos_out), out, down, n);
      }, n);
    }
  };
  CoatedConductorChain c;
  c.first_back.assign(kBins, 0);
  c.exit.assign(kBins, 0);
  c.back.assign(kBins, std::vector<double>(kBins, 0));
  const int n = incident > 0 ? 1 : 32;
  for (int i = 0; i < n; ++i) {
    // Cosine-distributed incident directions.
    const double mu = incident > 0 ? incident : std::sqrt((i + 0.5) / n);
    if (alpha < 1e-3) {
      const double f = DielectricFresnel(mu, eta);
      const double cos_t = std::sqrt(1 - (1 - mu * mu) / (eta * eta));
      c.reflection += f / n;
      bounce(cos_t, (1 - f) * tr(cos_t) / n, &c.first_exit, c.first_back, 16);
    } else {
      DielectricScatter(mu, eta, alpha, [&](double w, double cos_out, bool refl) {
        if (refl) c.reflection += w / n;
        else bounce(cos_out, w * tr(cos_out) / n, &c.first_exit, c.first_back, 6);
      }, 16);
    }
  }
  for (int b = 0; b < kBins; ++b) bounce((b + 0.5) / kBins, 1, &c.exit[b], c.back[b], 12);
  return cache[key] = c;
}

}  // namespace

double CoatedConductorAlbedo(double reflectance, double incident, double eta, double alpha,
                             double conductor_alpha, double thickness, int max_depth) {
  const CoatedConductorChain& c =
      CoatedConductorPaths(eta, alpha, conductor_alpha, thickness, incident);
  const int bounces = std::clamp((max_depth + 1) / 2, 1, 1000);
  double sum = reflectance * c.first_exit;
  std::vector<double> down(kBins), next(kBins);
  for (int b = 0; b < kBins; ++b) down[b] = c.first_back[b] * reflectance;
  for (int i = 1; i < bounces; ++i) {
    std::fill(next.begin(), next.end(), 0.0);
    double left = 0;
    for (int b = 0; b < kBins; ++b) {
      if (down[b] == 0) continue;
      sum += down[b] * reflectance * c.exit[b];
      for (int j = 0; j < kBins; ++j) next[j] += down[b] * reflectance * c.back[b][j];
      left += down[b];
    }
    down.swap(next);
    if (left < 1e-12) break;
  }
  return c.reflection + sum;
}

double CoatedConductorHemisphericalAlbedo(double reflectance, double eta, double alpha,
                                          double conductor_alpha, double thickness,
                                          int max_depth) {
  return CoatedConductorAlbedo(reflectance, 0, eta, alpha, conductor_alpha, thickness, max_depth);
}

namespace {

double OpenPbrMetalReflectance(double mu, double f0, double tint) {
  // MaterialX mx_fresnel_hoffman_schlick: Schlick's curve minus a term that
  // puts the reflectance at cosine 1/7 to tint times Schlick's value there.
  const double mu_max = 1.0 / 7.0;
  const double factor = 1 / (mu_max * std::pow(1 - mu_max, 6));
  const double a = (f0 + (1 - f0) * std::pow(1 - mu_max, 5)) * (1 - tint) * factor;
  return std::max(0.0, f0 + (1 - f0) * std::pow(1 - mu, 5) - a * mu * std::pow(1 - mu, 6));
}

}  // namespace

double OpenPbrMetalAlbedo(double f0, double tint) {
  return CosineAverage([&](double mu) { return OpenPbrMetalReflectance(mu, f0, tint); }, 2048);
}

double MatchCoatedConductorSpecularWeight(const Vec3& f0, const Vec3& tint, double eta,
                                          double alpha, double conductor_alpha,
                                          double thickness, int max_depth,
                                          const CoatDarkening& darkening, double incident,
                                          bool* clamped, double openpbr_coat_alpha) {
  const double coat_alpha = openpbr_coat_alpha >= 0 ? openpbr_coat_alpha : alpha;
  // OpenPBR's coat: its reflection, and the metal albedo seen through it.
  const double reflection =
      incident > 0 ? usd_scene_import::OpenPbrCoatDirAlbedo(incident, eta, coat_alpha)
                   : usd_scene_import::OpenPbrCoatAlbedo(eta, coat_alpha);
  const double kr = OpenPbrCoatTerms(eta, coat_alpha).kc;
  const auto metal_at = [&](size_t i, double mu) { return OpenPbrMetalReflectance(mu, f0[i], tint[i]); };
  // K at view cosine mu: the smooth-base K (the coat's Fresnel reflectance)
  // blended to the rough-base K.
  const auto k_at = [&](double mu) {
    return (1 - darkening.rough_blend) * DielectricFresnel(mu, eta) + darkening.rough_blend * kr;
  };
  // The average over view directions of metal(mu) darkening(mu), for weight w.
  const auto darkened = [&](size_t i, double w) {
    const auto f = [&](double mu) {
      const double k = k_at(mu);
      const double d = (1 - k) / (1 - w * f0[i] * k);
      return metal_at(i, mu) * (1 + darkening.weight * (d - 1));
    };
    return incident > 0 ? f(incident) : CosineAverage(f, 512);
  };
  const Vec3 lum{0.2126, 0.7152, 0.0722};
  double target = 0;
  for (size_t i = 0; i < 3; ++i) {
    // pbrt's conductor has the albedo of OpenPBR's metal at the cosines refracted
    // into the coat (its reflectance at the refracted incident cosine for one
    // direction).
    const auto inside = [&](double mu) {
      return metal_at(i, std::sqrt(std::max(0.0, 1 - (1 - mu * mu) / (eta * eta))));
    };
    const double metal = incident > 0 ? inside(incident) : CosineAverage(inside, 2048);
    target += lum[i] * CoatedConductorAlbedo(metal, incident, eta, alpha, conductor_alpha,
                                                   thickness, max_depth);
  }
  const auto model = [&](double w) {
    double y = 0;
    for (size_t i = 0; i < 3; ++i) y += lum[i] * (reflection + (1 - reflection) * w * darkened(i, w));
    return y;
  };
  if (clamped) *clamped = model(1) < target;
  if (model(1) <= target) return 1;
  if (model(0) >= target) return 0;
  double lo = 0, hi = 1;
  for (int i = 0; i < 50; ++i) {
    const double mid = (lo + hi) / 2;
    (model(mid) < target ? lo : hi) = mid;
  }
  return (lo + hi) / 2;
}

}  // namespace usd_pbrt
