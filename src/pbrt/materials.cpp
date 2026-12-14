// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// Sources consulted (pbrt-v4, Apache 2.0): src/pbrt/materials.cpp and .h
// (parameter names and defaults, how each material builds its BxDF),
// src/pbrt/bxdfs.h and bxdfs.cpp (DiffuseTransmissionBxDF, ThinDielectricBxDF,
// LayeredBxDF), src/pbrt/textures.cpp (texture parameters, the 2D mapping and
// the checkerboard), src/pbrt/util/spectrum.cpp (named spectra) and
// pbrt.org/fileformat-v4, src/pbrt/media.cpp (the measured scattering
// coefficients, whose table is copied as data; see NOTICE),
// src/pbrt/bssrdf.cpp and src/pbrt/util/scattering.cpp (the photon beam
// diffusion table of the subsurface material and the Fresnel moment fits, whose
// coefficients are data). No pbrt code is copied.

#include "pbrt/materials.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <set>
#include <system_error>
#include <utility>

#include "pbrt/coated_diffuse.h"
#include "pbrt/metal_spectra.h"
#include "pbrt/paths.h"
#include "usd_scene_import/io/conductor.h"
#include "usd_scene_import/io/file_read.h"
#include "usd_scene_import/io/measured_bsdf.h"
#include "usd_scene_import/io/microfacet.h"
#include "usd_scene_import/io/number.h"
#include "usd_scene_import/io/radiometry.h"
#include "usd_scene_import/io/spectrum_uplift.h"

namespace usd_pbrt {

using usd_scene_import::BinaryTexture;
using usd_scene_import::ConstantColor;
using usd_scene_import::ConstantFloat;
using usd_scene_import::SurfaceInput;
using usd_scene_import::SurfaceSpec;
using usd_scene_import::TextureNode;
using usd_scene_import::TexturePtr;
using usd_scene_import::Vec3;

namespace {

using Op = TextureNode::Op;

bool Finite(double v) { return std::isfinite(v); }

Vec3 ClampVec(const Vec3& v, double lo, double hi) {
  return {std::clamp(v[0], lo, hi), std::clamp(v[1], lo, hi), std::clamp(v[2], lo, hi)};
}

TexturePtr Mul(TexturePtr a, double f) {
  return BinaryTexture(Op::kMultiply, std::move(a), ConstantFloat(f));
}

std::string Number(double v) { return FormatNumber(v); }

// MaterialX colour spaces of an 8-bit sRGB image and of linear Rec. 709 values.
constexpr const char* kSrgb = "srgb_texture";
constexpr const char* kLinear = "lin_rec709";

// The neutral grey of a material that cannot be converted.
constexpr Vec3 kGrey = {0.5, 0.5, 0.5};

// The cosine inside a coating of index `interface_eta` of light that meets it
// from outside at cosine `mu` (Snell's law): a conductor under pbrt's coat is
// lit and seen through the refracting interface, at these cosines only (above
// about 0.75 under a coat of index 1.5), while OpenPBR's coat layer is flat
// and evaluates the metal at the outside cosine.
double RefractedCosine(double mu, double interface_eta) {
  if (interface_eta == 1.0) return mu;
  return std::sqrt(std::max(0.0, 1 - (1 - mu * mu) / (interface_eta * interface_eta)));
}

// The cosine-weighted mean, over the outside directions, of a smooth conductor's
// reflectance at the refracted cosine: ConductorAlbedo for an uncoated one.
double RefractedConductorAlbedo(double eta, double k, double interface_eta) {
  if (interface_eta == 1.0) return usd_scene_import::ConductorAlbedo(eta, k);
  const int n = 2048;
  double sum = 0;
  for (int i = 0; i <= n; ++i) {
    const double mu = static_cast<double>(i) / n;
    const double w = (i == 0 || i == n) ? 1 : (i % 2 ? 4 : 2);
    sum += w * mu *
           usd_scene_import::ConductorFresnel(std::max(RefractedCosine(mu, interface_eta), 1e-9),
                                              eta, std::max(0.0, k));
  }
  return 2 * sum / (3.0 * n);
}

}  // namespace

std::string MaterialXColorSpace(const std::string& pbrt_color_space) {
  if (pbrt_color_space == "rec2020") return usd_scene_import::kColorSpaceLinearRec2020;
  if (pbrt_color_space == "dci-p3") return usd_scene_import::kColorSpaceLinearP3D65;
  if (pbrt_color_space == "aces2065-1") return usd_scene_import::kColorSpaceAcesAp0;
  return "";
}

const std::string& ParamColorSpace(const Param& p, const std::string& directive_color_space) {
  return p.color_space.empty() ? directive_color_space : p.color_space;
}

Vec3 MaterialConverter::ColorParam::Rec709() const {
  Vec3 out = value;
  usd_scene_import::ColorToLinearRec709(value, color_space, &out);
  return ClampVec(out, 0, 1e9);
}

bool NamedGlassIor(const std::string& name, double* eta) {
  // Refractive index at 589.3 nm (n_d) of the Schott glasses behind pbrt's
  // glass-* spectra (within 4e-4 of pbrt's tables there). pbrt traces these as
  // dispersive; one value is used here. pbrt's glass-F5, glass-F10 and
  // glass-F11 hold the data of the dense flints SF5, SF10 and SF11.
  static const std::map<std::string, double> table = {
      {"glass-BK7", 1.5168},  {"glass-BAF10", 1.6700}, {"glass-FK51A", 1.4866},
      {"glass-LASF9", 1.8503}, {"glass-F5", 1.6727},   {"glass-F10", 1.7283},
      {"glass-F11", 1.7847}};
  const auto it = table.find(name);
  if (it == table.end()) return false;
  *eta = it->second;
  return true;
}

bool SpectrumPairsToRgb(const std::vector<double>& pairs, Vec3* rgb) {
  if (pairs.size() < 4 || pairs.size() % 2 != 0) return false;
  std::vector<double> wavelengths, values;
  for (size_t i = 0; i < pairs.size(); i += 2) {
    wavelengths.push_back(pairs[i]);
    values.push_back(pairs[i + 1]);
  }
  usd_scene_import::Xyz xyz;
  if (!usd_scene_import::SpectrumToXyz(wavelengths, values,
                                       usd_scene_import::SpectrumEdge::kZero, &xyz))
    return false;
  // Equal-energy white is not the white of sRGB: divide it out so that a flat
  // spectrum of value v gives (v, v, v).
  const Vec3 white = usd_scene_import::XyzToLinearSrgb({1, 1, 1});
  const Vec3 c = usd_scene_import::XyzToLinearSrgb(xyz);
  for (size_t i = 0; i < 3; ++i) (*rgb)[i] = std::max(0.0, c[i] / white[i]);
  return true;
}

bool ReflectanceSpectrumToRgb(const std::vector<double>& pairs, Vec3* rgb) {
  if (pairs.size() < 4 || pairs.size() % 2 != 0) return false;
  std::vector<double> w, v;
  for (size_t i = 0; i < pairs.size(); i += 2) {
    if (!std::isfinite(pairs[i]) || !std::isfinite(pairs[i + 1]) || pairs[i + 1] < 0) return false;
    if (!w.empty() && !(pairs[i] > w.back())) return false;
    w.push_back(pairs[i]);
    v.push_back(pairs[i + 1]);
  }
  // pbrt's piecewise linear spectrum: linear between the samples, zero outside.
  auto reflectance = [&](double nm) {
    if (nm < w.front() || nm > w.back()) return 0.0;
    const size_t i = static_cast<size_t>(std::lower_bound(w.begin(), w.end(), nm) - w.begin());
    if (i == 0) return v.front();
    const double t = (nm - w[i - 1]) / (w[i] - w[i - 1]);
    return v[i - 1] + t * (v[i] - v[i - 1]);
  };
  // Under pbrt's RGB lights (shaped by D65) the film shows the reflectance weighted by D65;
  // a flat spectrum of value v gives (v, v, v).
  const Vec3 c = usd_scene_import::ReflectanceToLinearSrgb(reflectance);
  for (size_t i = 0; i < 3; ++i) (*rgb)[i] = std::max(0.0, c[i]);
  return true;
}

bool SpectralConductorInputs(const std::vector<double>& eta_pairs,
                             const std::vector<double>& k_pairs, double interface_eta, Vec3* f0,
                             Vec3* tint) {
  auto valid = [](const std::vector<double>& pairs) {
    if (pairs.size() < 4 || pairs.size() % 2 != 0) return false;
    for (size_t i = 0; i < pairs.size(); i += 2) {
      if (!std::isfinite(pairs[i]) || !std::isfinite(pairs[i + 1]) || pairs[i + 1] < 0)
        return false;
      if (i > 0 && !(pairs[i] > pairs[i - 2])) return false;
    }
    return true;
  };
  if (!valid(eta_pairs) || !valid(k_pairs) || !(interface_eta > 0) || !Finite(interface_eta))
    return false;
  // pbrt's piecewise linear spectrum: linear between the samples, zero outside.
  auto at = [](const std::vector<double>& p, double nm) {
    const size_t n = p.size() / 2;
    if (nm < p[0] || nm > p[2 * (n - 1)]) return 0.0;
    size_t i = 1;
    while (i < n - 1 && p[2 * i] < nm) ++i;
    const double t = (nm - p[2 * (i - 1)]) / (p[2 * i] - p[2 * (i - 1)]);
    return p[2 * (i - 1) + 1] + t * (p[2 * i + 1] - p[2 * (i - 1) + 1]);
  };
  auto fresnel = [&](double cos_i, double nm) {
    // An index of 0 + 0i (outside the samples) reflects everything.
    const double n = std::max(at(eta_pairs, nm) / interface_eta, 1e-6);
    return usd_scene_import::ConductorFresnel(cos_i, n, at(k_pairs, nm) / interface_eta);
  };
  // OpenPBR's F82 model: F0, and Schlick's curve scaled at cos = 1/7 to the real
  // value there. pbrt shows a reflectance under its D65-shaped RGB lights, so
  // both reflectance spectra are weighted by D65.
  const double mu = 1.0 / 7.0;
  const Vec3 r0 =
      usd_scene_import::ReflectanceToLinearSrgb([&](double nm) { return fresnel(1, nm); });
  // Under a coating the edge value is the conductor's reflectance at the cosine
  // refracted from 1/7.
  const double mu_inside = RefractedCosine(mu, interface_eta);
  const Vec3 r82 = usd_scene_import::ReflectanceToLinearSrgb(
      [&](double nm) { return fresnel(mu_inside, nm); });
  Vec3 albedo{-1, -1, -1};  // computed when a channel needs it
  for (size_t i = 0; i < 3; ++i) {
    // Gold's red is a little above 1 in Rec. 709 (outside its gamut).
    (*f0)[i] = std::clamp(r0[i], 0.0, 1.0);
    const double schlick = (*f0)[i] + (1 - (*f0)[i]) * std::pow(1 - mu, 5.0);
    (*tint)[i] = std::clamp(schlick > 0 ? r82[i] / schlick : 1.0, 0.0, 1.0);
    if (!(schlick > 0) || r82[i] <= schlick) continue;
    // The F82 model cannot raise the edge above Schlick's curve: the tint is 1
    // and F0 is fitted so that the curve's albedo is the exact one.
    if (albedo[0] < 0) {
      albedo = usd_scene_import::ReflectanceToLinearSrgb([&](double nm) {
        const double n = std::max(at(eta_pairs, nm) / interface_eta, 1e-6);
        return RefractedConductorAlbedo(n, at(k_pairs, nm) / interface_eta, interface_eta);
      });
    }
    (*f0)[i] = usd_scene_import::SchlickF0ForAlbedo(albedo[i], (*f0)[i]);
    (*tint)[i] = 1.0;
  }
  return true;
}

bool MeasuredMedium(const std::string& name, Vec3* sigma_a, Vec3* sigma_s) {
  // pbrt-v4's table (src/pbrt/media.cpp), as reduced scattering and absorption
  // coefficients; see NOTICE.
  struct Entry {
    const char* name;
    Vec3 sigma_prime_s, sigma_a;
  };
  static const Entry table[] = {
      // Jensen, Marschner, Levoy and Hanrahan, "A Practical Model for
      // Subsurface Light Transport", SIGGRAPH 2001.
      {"Apple", {2.29, 2.39, 1.97}, {0.0030, 0.0034, 0.046}},
      {"Chicken1", {0.15, 0.21, 0.38}, {0.015, 0.077, 0.19}},
      {"Chicken2", {0.19, 0.25, 0.32}, {0.018, 0.088, 0.20}},
      {"Cream", {7.38, 5.47, 3.15}, {0.0002, 0.0028, 0.0163}},
      {"Ketchup", {0.18, 0.07, 0.03}, {0.061, 0.97, 1.45}},
      {"Marble", {2.19, 2.62, 3.00}, {0.0021, 0.0041, 0.0071}},
      {"Potato", {0.68, 0.70, 0.55}, {0.0024, 0.0090, 0.12}},
      {"Skimmilk", {0.70, 1.22, 1.90}, {0.0014, 0.0025, 0.0142}},
      {"Skin1", {0.74, 0.88, 1.01}, {0.032, 0.17, 0.48}},
      {"Skin2", {1.09, 1.59, 1.79}, {0.013, 0.070, 0.145}},
      {"Spectralon", {11.6, 20.4, 14.9}, {0.00, 0.00, 0.00}},
      {"Wholemilk", {2.55, 3.21, 3.77}, {0.0011, 0.0024, 0.014}},
      // Narasimhan, Gupta, Donner, Ramamoorthi, Nayar and Jensen, "Acquiring
      // Scattering Properties of Participating Media by Dilution", SIGGRAPH 2006.
      {"Lowfat Milk", {0.89187, 1.5136, 2.532}, {0.002875, 0.00575, 0.0115}},
      {"Reduced Milk", {2.4858, 3.1669, 4.5214}, {0.0025556, 0.0051111, 0.012778}},
      {"Regular Milk", {4.5513, 5.8294, 7.136}, {0.0015333, 0.0046, 0.019933}},
      {"Espresso", {0.72378, 0.84557, 1.0247}, {4.7984, 6.5751, 8.8493}},
      {"Mint Mocha Coffee", {0.31602, 0.38538, 0.48131}, {3.772, 5.8228, 7.82}},
      {"Lowfat Soy Milk", {0.30576, 0.34233, 0.61664}, {0.0014375, 0.0071875, 0.035937}},
      {"Regular Soy Milk", {0.59223, 0.73866, 1.4693}, {0.0019167, 0.0095833, 0.065167}},
      {"Lowfat Chocolate Milk", {0.64925, 0.83916, 1.1057}, {0.0115, 0.0368, 0.1564}},
      {"Regular Chocolate Milk", {1.4585, 2.1289, 2.9527}, {0.010063, 0.043125, 0.14375}},
      {"Coke", {8.9053e-05, 8.372e-05, 0}, {0.10014, 0.16503, 0.2468}},
      {"Pepsi", {6.1697e-05, 4.2564e-05, 0}, {0.091641, 0.14158, 0.20729}},
      {"Sprite", {6.0306e-06, 6.4139e-06, 6.5504e-06}, {0.001886, 0.0018308, 0.0020025}},
      {"Gatorade", {0.0024574, 0.003007, 0.0037325}, {0.024794, 0.019289, 0.008878}},
      {"Chardonnay", {1.7982e-05, 1.3758e-05, 1.2023e-05}, {0.010782, 0.011855, 0.023997}},
      {"White Zinfandel", {1.7501e-05, 1.9069e-05, 1.288e-05}, {0.012072, 0.016184, 0.019843}},
      {"Merlot", {2.1129e-05, 0, 0}, {0.11632, 0.25191, 0.29434}},
      {"Budweiser Beer", {2.4356e-05, 2.4079e-05, 1.0564e-05}, {0.011492, 0.024911, 0.057786}},
      {"Coors Light Beer", {5.0922e-05, 4.301e-05, 0}, {0.006164, 0.013984, 0.034983}},
      {"Clorox", {0.0024035, 0.0031373, 0.003991}, {0.0033542, 0.014892, 0.026297}},
      {"Apple Juice", {0.00013612, 0.00015836, 0.000227}, {0.012957, 0.023741, 0.052184}},
      {"Cranberry Juice", {0.00010402, 0.00011646, 7.8139e-05}, {0.039437, 0.094223, 0.12426}},
      {"Grape Juice", {5.382e-05, 0, 0}, {0.10404, 0.23958, 0.29325}},
      {"Ruby Grapefruit Juice", {0.011002, 0.010927, 0.011036}, {0.085867, 0.18314, 0.25262}},
      {"White Grapefruit Juice", {0.22826, 0.23998, 0.32748}, {0.0138, 0.018831, 0.056781}},
      {"Shampoo", {0.0007176, 0.0008303, 0.0009016}, {0.014107, 0.045693, 0.061717}},
      {"Strawberry Shampoo", {0.00015671, 0.00015947, 1.518e-05}, {0.01449, 0.05796, 0.075823}},
      {"Head & Shoulders Shampoo", {0.023805, 0.028804, 0.034306}, {0.084621, 0.15688, 0.20365}},
      {"Lemon Tea Powder", {0.040224, 0.045264, 0.051081}, {2.4288, 4.5757, 7.2127}},
      {"Orange Powder", {0.00015617, 0.00017482, 0.0001762}, {0.001449, 0.003441, 0.007863}},
      {"Pink Lemonade Powder", {0.00012103, 0.00013073, 0.00012528}, {0.001165, 0.002366, 0.003195}},
      {"Cappuccino Powder", {1.8436, 2.5851, 2.1662}, {35.844, 49.547, 61.084}},
      {"Salt Powder", {0.027333, 0.032451, 0.031979}, {0.28415, 0.3257, 0.34148}},
      {"Sugar Powder", {0.00022272, 0.00025513, 0.000271}, {0.012638, 0.031051, 0.050124}},
      {"Suisse Mocha Powder", {2.7979, 3.5452, 4.3365}, {17.502, 27.004, 35.433}},
      {"Pacific Ocean Surface Water", {0.0001764, 0.00032095, 0.00019617}, {0.031845, 0.031324, 0.030147}},
  };
  for (const Entry& e : table) {
    if (name == e.name) {
      *sigma_a = e.sigma_a;
      *sigma_s = e.sigma_prime_s;
      return true;
    }
  }
  return false;
}

double MultipleScatteringAlbedo(double alpha, double g) {
  alpha = std::clamp(alpha, 0.0, 1.0);
  g = std::clamp(g, -1.0, 1.0);
  const double denom = 1 - g * alpha;
  if (!(denom > 0)) return 1;
  const double s = std::sqrt(std::max(0.0, (1 - alpha) / denom));
  return (1 - s) * (1 - 0.139 * s) / (1 + 1.17 * s);
}

namespace {

// The first and second moments of the Fresnel reflectance seen from inside a
// medium of relative index `eta`, as polynomial fits (d'Eon and Irving, "A
// Quantized-Diffusion Model for Rendering Translucent Materials", 2011; the
// coefficients pbrt-v4 uses).
double FresnelMoment1(double eta) {
  const double e2 = eta * eta, e3 = e2 * eta, e4 = e3 * eta, e5 = e4 * eta;
  if (eta < 1)
    return 0.45966 - 1.73965 * eta + 3.37668 * e2 - 3.904945 * e3 + 2.49277 * e4 - 0.68441 * e5;
  return -4.61686 + 11.1136 * eta - 10.4646 * e2 + 5.11455 * e3 - 1.27198 * e4 + 0.12746 * e5;
}

double FresnelMoment2(double eta) {
  const double e2 = eta * eta, e3 = e2 * eta, e4 = e3 * eta, e5 = e4 * eta;
  if (eta < 1)
    return 0.27614 - 0.87350 * eta + 1.12077 * e2 - 0.65095 * e3 + 0.07883 * e4 + 0.04860 * e5;
  const double r = 1 / eta, r2 = r * r, r3 = r2 * r;
  return -547.033 + 45.3087 * r3 - 218.725 * r2 + 458.843 * r + 404.557 * eta - 189.519 * e2 +
         54.9327 * e3 - 9.00603 * e4 + 0.63942 * e5;
}

using usd_scene_import::kPi;

// Henyey-Greenstein phase function for the cosine between the directions.
double HenyeyGreenstein(double cos_theta, double g) {
  const double d = 1 + g * g + 2 * g * cos_theta;
  return (1 - g * g) / (4 * kPi * d * std::sqrt(std::max(d, 1e-12)));
}

// Depth of the i-th of n stratified samples of an exponential distribution of
// rate `rate`.
double ExponentialSample(int i, int n, double rate) { return -std::log(1 - (i + 0.5) / n) / rate; }

// Radial reflectance profile of photon beam diffusion (Habel, Christensen and
// Jarosz, "Photon Beam Diffusion: A Hybrid Monte Carlo Method for Subsurface
// Scattering", 2013) for a medium of unit extinction and single-scattering
// albedo `rho` under a boundary of relative index `eta`, at radius `r`: the
// multiple-scattering dipole term (Grosjean's diffusion coefficient, the
// boundary's extrapolation distance and exitance from the Fresnel moments)
// plus the single-scattering term, each integrated along the refracted beam
// with 100 stratified depths.
double BeamDiffusionProfile(double rho, double g, double eta, double r) {
  const int n = 100;
  const double sigma_s = rho, sigma_a = 1 - rho;
  // Multiple scattering.
  const double sps = sigma_s * (1 - g), spt = sigma_a + sps, rhop = sps / spt;
  const double d_g = (2 * sigma_a + sps) / (3 * spt * spt);
  const double sigma_tr = std::sqrt(std::max(0.0, sigma_a / d_g));
  const double fm1 = FresnelMoment1(eta), fm2 = FresnelMoment2(eta);
  const double ze = -2 * d_g * (1 + 3 * fm2) / (1 - 2 * fm1);
  const double c_phi = 0.25 * (1 - 2 * fm1), c_e = 0.5 * (1 - 3 * fm2);
  double ms = 0;
  for (int i = 0; i < n; ++i) {
    const double zr = ExponentialSample(i, n, spt), zv = -zr + 2 * ze;
    const double dr = std::sqrt(r * r + zr * zr), dv = std::sqrt(r * r + zv * zv);
    const double er = std::exp(-sigma_tr * dr), ev = std::exp(-sigma_tr * dv);
    const double phi = (er / dr - ev / dv) / (4 * kPi * d_g);
    const double edn =
        (zr * (1 + sigma_tr * dr) * er / (dr * dr * dr) - zv * (1 + sigma_tr * dv) * ev / (dv * dv * dv)) /
        (4 * kPi);
    const double kappa = 1 - std::exp(-2 * spt * (dr + zr));
    ms += kappa * rhop * rhop * (phi * c_phi + edn * c_e);
  }
  // Single scattering (unit extinction), from below the critical angle.
  const double t_crit = r * std::sqrt(std::max(0.0, eta * eta - 1));
  double ss = 0;
  for (int i = 0; i < n; ++i) {
    const double t = t_crit + ExponentialSample(i, n, 1);
    const double d = std::sqrt(r * r + t * t), cos_o = t / d;
    // Leaving the medium: the reflectance seen from inside is that of index 1 / eta.
    ss += rho * std::exp(-(d + t_crit)) / (d * d) * HenyeyGreenstein(cos_o, g) *
          (1 - usd_scene_import::DielectricFresnel(cos_o, 1 / eta)) * cos_o;
  }
  return (ms + ss) / n;
}

}  // namespace

double SubsurfaceEffectiveAlbedo(double rho, double g, double eta) {
  rho = std::clamp(Finite(rho) ? rho : 0.0, 0.0, 1.0);
  g = std::clamp(Finite(g) ? g : 0.0, -0.99, 0.99);
  if (!(eta > 0) || !Finite(eta)) eta = 1.33;
  if (rho <= 0) return 0;
  // pbrt's radii: 0, then 2.5e-3 growing by 1.2 per step (64 in all, in units
  // of the mean free path). The radial profile 2 pi r R(r) is integrated with
  // a Catmull-Rom spline through those nodes.
  const int n = 64;
  double radius[n], f[n];
  radius[0] = 0;
  radius[1] = 2.5e-3;
  for (int i = 2; i < n; ++i) radius[i] = radius[i - 1] * 1.2;
  for (int i = 0; i < n; ++i)
    f[i] = 2 * kPi * radius[i] * BeamDiffusionProfile(rho, g, eta, radius[i]);
  double sum = 0;
  for (int i = 0; i + 1 < n; ++i) {
    const double w = radius[i + 1] - radius[i];
    const double d0 =
        i > 0 ? w * (f[i + 1] - f[i - 1]) / (radius[i + 1] - radius[i - 1]) : f[i + 1] - f[i];
    const double d1 =
        i + 2 < n ? w * (f[i + 2] - f[i]) / (radius[i + 2] - radius[i]) : f[i + 1] - f[i];
    sum += w * ((f[i] + f[i + 1]) / 2 + (d0 - d1) / 12);
  }
  return std::clamp(sum, 0.0, 1.0);
}

bool SubsurfaceFromCoefficients(const Vec3& sigma_a, const Vec3& sigma_s, double g, double eta,
                                OpenPbrSubsurface* out) {
  Vec3 path{};
  double longest = 0;
  for (size_t i = 0; i < 3; ++i) {
    const double a = std::max(0.0, Finite(sigma_a[i]) ? sigma_a[i] : 0.0);
    const double s = std::max(0.0, Finite(sigma_s[i]) ? sigma_s[i] : 0.0);
    const double t = a + s;
    path[i] = t > 0 ? 1 / t : -1;
    out->color[i] = t > 0 ? SubsurfaceEffectiveAlbedo(s / t, g, eta) : 1;
    if (t > 0) longest = std::max(longest, path[i]);
  }
  if (!(longest > 0) || !Finite(longest)) return false;
  out->radius = longest;
  for (size_t i = 0; i < 3; ++i) out->radius_scale[i] = path[i] > 0 ? path[i] / longest : 1;
  out->anisotropy = Finite(g) ? std::clamp(g, -1.0, 1.0) : 0;
  return true;
}

usd_scene_import::SurfaceSpec MaterialConverter::DefaultSpec() {
  SurfaceSpec spec;
  spec.SetColor("base_color", kGrey);
  spec.SetFloat("specular_weight", 0);
  return spec;
}

MaterialConverter::MaterialConverter(const SceneDescription& scene, MaterialOptions options,
                                     GeometryReport* report)
    : scene_(scene), options_(std::move(options)), report_(report) {}

std::string MaterialConverter::Key(const MaterialDef& def) {
  std::string key = def.type;
  for (const Param& p : def.params.items()) {
    key += "|" + p.type + " " + p.name + ":";
    for (double n : p.numbers) key += Number(n) + ",";
    for (const std::string& s : p.strings) key += "'" + s + "',";
    for (bool b : p.bools) key += b ? "T" : "F";
  }
  if (def.color_space != "srgb") key += "|cs:" + def.color_space;
  for (const Param& p : def.params.items())
    if (!p.color_space.empty() && p.color_space != def.color_space)
      key += "|" + p.name + ".cs:" + p.color_space;
  // A relative normal map name may resolve next to the file that names it.
  if (def.params.FindAny("normalmap")) key += "|dir:" + def.base_dir;
  // So may a measured material's BSDF file.
  if (def.type == "measured") key += "|dir:" + def.base_dir;
  return key;
}

// ----------------------------------------------------------------- textures

std::string MaterialConverter::ResolveFile(const std::string& base_dir, const std::string& file,
                                           bool* found) {
  *found = true;
  if (!options_.file_exists) return file;
  for (const std::string& candidate : CandidatePaths(base_dir, options_.root_dir, file)) {
    if (!options_.file_exists(candidate)) continue;
    std::error_code ec;
    std::filesystem::path absolute = std::filesystem::absolute(candidate, ec);
    if (ec) return candidate;
    return absolute.lexically_normal().generic_string();
  }
  *found = false;
  return file;
}

bool MaterialConverter::UvMapping(const TextureDef& def, usd_scene_import::Affine2* uv,
                                  usd_scene_import::TexcoordProjection* projection) {
  using Kind = usd_scene_import::TexcoordProjection::Kind;
  const std::string mapping = def.params.String("mapping", "uv");
  if (mapping == "spherical" || mapping == "cylindrical" || mapping == "planar") {
    // pbrt maps the point in texture space: the space of the transform at the
    // Texture directive (the inverse of that transform applied to the world
    // position). USD's world is pbrt's behind the handedness mirror on /Scene.
    usd_scene_import::Mat4 from_world;
    if (!usd_scene_import::Mat4Invert(def.object_to_world, &from_world)) {
      report_->Drop(def.line, "texture " + def.name + " has a singular transform for its " +
                                  mapping + " mapping; the texture is dropped");
      return false;
    }
    if (options_.world_mirrored)
      from_world = usd_scene_import::Mat4Multiply(from_world,
                                                  usd_scene_import::ScaleMatrix(1, 1, -1));
    projection->from_world = from_world;
    if (mapping == "spherical") {
      projection->kind = Kind::kSpherical;
    } else if (mapping == "cylindrical") {
      projection->kind = Kind::kCylindrical;
    } else {
      projection->kind = Kind::kPlanar;
      auto axis = [&](const char* name, const usd_scene_import::Vec3& fallback) {
        const std::vector<double>* v = def.params.Numbers(name, {"vector3"});
        if (v && v->size() == 3 && std::isfinite((*v)[0]) && std::isfinite((*v)[1]) &&
            std::isfinite((*v)[2]))
          return usd_scene_import::Vec3{(*v)[0], (*v)[1], (*v)[2]};
        if (def.params.FindAny(name))
          report_->Drop(def.line, "texture " + def.name + ": the planar mapping's " + name +
                                      " is not a vector3; the default is used");
        return fallback;
      };
      projection->s_axis = axis("v1", {1, 0, 0});
      projection->t_axis = axis("v2", {0, 1, 0});
      projection->s_offset = def.params.Float("udelta", 0);
      projection->t_offset = def.params.Float("vdelta", 0);
    }
    // pbrt's image lookup flips t and reads row 0 at the top: the projected
    // (s, t) are MaterialX's texture coordinates as they are.
    *uv = usd_scene_import::Affine2();
    return true;
  }
  if (mapping != "uv") {
    report_->Drop(def.line, "texture " + def.name + " uses an unknown mapping; the texture is "
                                "dropped");
    return false;
  }
  // pbrt's UVMapping: s = su u + du, t = sv v + dv. Its image lookup flips t, so
  // its texture space is MaterialX's own (v up from the bottom edge).
  *uv = usd_scene_import::ScaleOffset(def.params.Float("uscale", 1), def.params.Float("vscale", 1),
                                      def.params.Float("udelta", 0),
                                      def.params.Float("vdelta", 0));
  return true;
}

TexturePtr MaterialConverter::TextureParam(const TextureDef& def, const std::string& name,
                                           bool want_color, double default_float,
                                           const Vec3& default_color) {
  auto fallback = [&]() -> TexturePtr {
    return want_color ? ConstantColor(default_color) : ConstantFloat(default_float);
  };
  const Param* p = def.params.FindAny(name);
  if (!p) return fallback();
  if (p->type == "texture" && !p->strings.empty()) {
    TexturePtr t = Texture(p->strings[0], want_color, p->line);
    return t ? t : fallback();
  }
  if (p->type == "float" && !p->numbers.empty() && Finite(p->numbers[0])) {
    if (want_color) return ConstantColor({p->numbers[0], p->numbers[0], p->numbers[0]});
    return ConstantFloat(p->numbers[0]);
  }
  if (p->type == "rgb" && want_color && p->numbers.size() >= 3) {
    return ConstantColor(ClampVec({p->numbers[0], p->numbers[1], p->numbers[2]}, 0, 1e9),
                         MaterialXColorSpace(ParamColorSpace(*p, def.color_space)));
  }
  if (p->type == "spectrum" && want_color && !p->numbers.empty()) {
    Vec3 rgb;
    if (ReflectanceSpectrumToRgb(p->numbers, &rgb)) {
      report_->Note(p->line, "texture " + def.name + ": the sampled spectrum " + name +
                                 " is reduced to an RGB colour");
      return ConstantColor(rgb);
    }
  }
  report_->Drop(p->line, "texture " + def.name + ": the " + p->type + " parameter " + name +
                             " cannot be used here; the default is used");
  return fallback();
}

TexturePtr MaterialConverter::Texture(const std::string& name, bool want_color, int line) {
  auto& cache = want_color ? color_textures_ : float_textures_;
  if (auto it = cache.find(name); it != cache.end()) return it->second;
  // pbrt looks a texture up among those of the type the parameter needs.
  const std::string wanted = want_color ? "spectrum" : "float";
  const auto def_it = scene_.textures.find({wanted, name});
  if (def_it == scene_.textures.end()) {
    const std::string other = want_color ? "float" : "spectrum";
    if (scene_.textures.count({other, name}))
      report_->Drop(line, "texture " + name + " is a " + other + " texture used where a " + wanted +
                              " texture is needed; the default is used");
    else
      report_->Drop(line, "texture " + name + " is not defined; the default is used");
    return nullptr;
  }
  const TextureDef& def = def_it->second;
  // A float and a spectrum texture of one name are different textures.
  const std::string key = wanted + ":" + name;
  if (std::find(texture_stack_.begin(), texture_stack_.end(), key) != texture_stack_.end()) {
    report_->Drop(def.line, "texture " + name + " refers to itself; the default is used");
    return nullptr;
  }
  texture_stack_.push_back(key);
  TexturePtr result = BuildTexture(def, want_color);
  texture_stack_.pop_back();
  cache[name] = result;
  return result;
}

TexturePtr MaterialConverter::BuildTexture(const TextureDef& def, bool want_color) {
  const std::string& cls = def.tex_class;
  if (cls == "constant") return TextureParam(def, "value", want_color, 1, {1, 1, 1});
  if (cls == "scale") {
    TexturePtr tex = TextureParam(def, "tex", want_color, 1, {1, 1, 1});
    TexturePtr scale = TextureParam(def, "scale", false, 1, {1, 1, 1});
    return BinaryTexture(Op::kMultiply, tex, scale);
  }
  if (cls == "mix") {
    TexturePtr a = TextureParam(def, "tex1", want_color, 0, {0, 0, 0});
    TexturePtr b = TextureParam(def, "tex2", want_color, 1, {1, 1, 1});
    TexturePtr amount = TextureParam(def, "amount", false, 0.5, {0.5, 0.5, 0.5});
    return usd_scene_import::MixTexture(a, b, amount);
  }
  if (cls == "checkerboard") {
    if (def.params.Int("dimension", 2) != 2) {
      report_->Drop(def.line, "texture " + def.name +
                                  " is a 3D checkerboard, which is not supported; it is dropped");
      return nullptr;
    }
    usd_scene_import::Affine2 uv;
    usd_scene_import::TexcoordProjection projection;
    if (!UvMapping(def, &uv, &projection)) return nullptr;
    TexturePtr a = TextureParam(def, "tex1", want_color, 1, {1, 1, 1});
    TexturePtr b = TextureParam(def, "tex2", want_color, 0, {0, 0, 0});
    return usd_scene_import::CheckerTexture(a, b, uv, projection);
  }
  if (cls == "imagemap") {
    const std::string file = def.params.String("filename", "");
    if (file.empty()) {
      report_->Drop(def.line, "texture " + def.name + " has no filename; it is dropped");
      return nullptr;
    }
    usd_scene_import::ImageSource image;
    if (!UvMapping(def, &image.uv, &image.projection)) return nullptr;
    bool found = true;
    image.file = ResolveFile(def.base_dir, file, &found);
    if (!found) {
      report_->Drop(def.line, "the file of texture " + def.name +
                                  " was not found; the texture is dropped");
      return nullptr;
    }
    std::string ext = std::filesystem::path(file).extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    // pbrt's rules: floating-point files are linear; a PNG is decoded with
    // `encoding` (default sRGB); other 8-bit files (JPEG, TGA, BMP, ...) are
    // read through stb_image as sRGB whatever `encoding` says.
    const bool float_format = ext == ".exr" || ext == ".pfm" || ext == ".hdr";
    const bool png = ext == ".png";
    if (!float_format && !png && def.params.FindAny("encoding") &&
        def.params.String("encoding", "sRGB") != "sRGB")
      report_->Note(def.line, "texture " + def.name + ": pbrt reads a " + ext +
                                  " file as sRGB whatever its encoding; so does this reader");
    std::string float_tag;
    if (ext == ".exr" && options_.image_exr_space) {
      // pbrt reads the file's chromaticities. The file is not rewritten: the texture carries the
      // colour space tag instead, which the renderer converts to its working space with a
      // chromatic adaptation of the white point. For a reflectance texture that is the closer
      // match: pbrt fits an albedo spectrum in the file's colour space, so its (1, 1, 1) is a
      // flat spectrum, white under a D65 light. Only illuminants are converted without
      // adaptation.
      const std::string space = options_.image_exr_space(image.file);
      const std::string tag = MaterialXColorSpace(space);
      if (!space.empty() && tag.empty()) {
        report_->Note(def.line, "texture " + def.name + ": the EXR has chromaticities pbrt does not know; read as Rec. 709, as pbrt does");
      } else if (!tag.empty()) {
        float_tag = tag;
        report_->Note(def.line, "texture " + def.name + ": the EXR is tagged " + space +
                                    " and the texture carries that colour space");
      }
    }
    const std::string encoding = png ? def.params.String("encoding", "sRGB") : "sRGB";
    if (float_format || encoding == "linear") {
      image.color_space = float_tag.empty() ? kLinear : float_tag.c_str();
    } else if (encoding == "sRGB") {
      image.color_space = kSrgb;
    } else if (encoding.rfind("gamma", 0) == 0) {
      double gamma = 0;
      size_t used = 0;
      if (!usd_scene_import::ParseCNumber(std::string_view(encoding).substr(5), &gamma, &used))
        gamma = 0;
      const bool near18 = std::fabs(gamma - 1.8) < std::fabs(gamma - 2.2);
      image.color_space = near18 ? "g18_rec709" : "g22_rec709";
      if (std::fabs(gamma - (near18 ? 1.8 : 2.2)) > 1e-3)
        report_->Note(def.line, "texture " + def.name + ": encoding " + encoding +
                                    " is approximated by gamma " + (near18 ? "1.8" : "2.2"));
    } else {
      report_->Note(def.line, "texture " + def.name + ": encoding " + encoding +
                                  " is not known; the image is read as linear");
      image.color_space = kLinear;
    }
    const std::string wrap = def.params.String("wrap", "repeat");
    if (wrap == "repeat") {
      image.wrap_u = image.wrap_v = "periodic";
    } else if (wrap == "clamp") {
      image.wrap_u = image.wrap_v = "clamp";
    } else if (wrap == "black") {
      image.wrap_u = image.wrap_v = "constant";
    } else {
      report_->Note(def.line, "texture " + def.name + ": wrap " + wrap + " is read as repeat");
    }
    image.closest = def.params.String("filter", "bilinear") == "point";
    // A float texture reads the alpha of an RGBA image (dropped first when it is 1 everywhere), and the
    // mean of the colours of an RGB one, as pbrt's MIPMap does.
    const bool alpha = !want_color && png && options_.image_has_alpha && options_.image_has_alpha(image.file);
    TexturePtr tex = usd_scene_import::ImageTexture(
        image, want_color ? usd_scene_import::ImageChannels::kColor
                   : alpha    ? usd_scene_import::ImageChannels::kAlpha
                              : usd_scene_import::ImageChannels::kAverage);
    const double scale = def.params.Float("scale", 1);
    if (scale != 1) tex = Mul(tex, scale);
    if (def.params.Bool("invert", false)) {
      TexturePtr one = want_color ? ConstantColor({1, 1, 1}) : ConstantFloat(1);
      tex = BinaryTexture(Op::kMax, BinaryTexture(Op::kSubtract, one, tex), ConstantFloat(0));
    }
    return tex;
  }
  report_->Drop(def.line, "texture " + def.name + " of class " + cls +
                              " is not supported; the default is used");
  return nullptr;
}

// ----------------------------------------------------------------- parameters

MaterialConverter::ColorParam MaterialConverter::Color(const MaterialDef& def,
                                                       const std::string& name,
                                                       bool clamp_unit) {
  ColorParam out;
  const Param* p = def.params.FindAny(name);
  if (!p) return out;
  if (p->type == "rgb" && p->numbers.size() >= 3 && Finite(p->numbers[0]) &&
      Finite(p->numbers[1]) && Finite(p->numbers[2])) {
    out.state = State::kConstant;
    out.value = {p->numbers[0], p->numbers[1], p->numbers[2]};
    if (out.value[0] < 0 || out.value[1] < 0 || out.value[2] < 0)
      report_->Note(p->line, "negative values of " + name + " are set to 0");
    // pbrt clamps (refuses) in the colour space the values are given in.
    out.value = ClampVec(out.value, 0, clamp_unit ? 1 : 1e9);
    out.color_space = MaterialXColorSpace(ParamColorSpace(*p, def.color_space));
    return out;
  }
  if (p->type == "spectrum" && !p->numbers.empty()) {
    Vec3 rgb;
    if (ReflectanceSpectrumToRgb(p->numbers, &rgb)) {
      report_->Note(p->line, "the sampled spectrum " + name +
                                 " is reduced to an RGB colour, weighted by D65 (zero outside its samples)");
      out.state = State::kConstant;
      out.value = ClampVec(rgb, 0, clamp_unit ? 1 : 1e9);
      return out;
    }
  }
  if (p->type == "texture" && !p->strings.empty()) {
    out.texture = Texture(p->strings[0], true, p->line);
    out.state = out.texture ? State::kTexture : State::kInvalid;
    return out;
  }
  report_->Drop(p->line, "the " + p->type + " value of " + name +
                             " cannot be used as a colour; the default is used");
  out.state = State::kInvalid;
  return out;
}

MaterialConverter::FloatParam MaterialConverter::FloatOf(const MaterialDef& def,
                                                         const std::string& name) {
  FloatParam out;
  const Param* p = def.params.FindAny(name);
  if (!p) return out;
  if (p->type == "float" && !p->numbers.empty() && Finite(p->numbers[0])) {
    out.state = State::kConstant;
    out.value = p->numbers[0];
    return out;
  }
  if (p->type == "texture" && !p->strings.empty()) {
    out.texture = Texture(p->strings[0], false, p->line);
    out.state = out.texture ? State::kTexture : State::kInvalid;
    return out;
  }
  report_->Drop(p->line, "the " + p->type + " value of " + name +
                             " cannot be used as a float; the default is used");
  out.state = State::kInvalid;
  return out;
}

bool MaterialConverter::Eta(const MaterialDef& def, const std::string& name, double fallback,
                            double* eta) {
  *eta = fallback;
  const Param* p = def.params.FindAny(name);
  if (!p) return true;
  double value = 0;
  if (p->type == "float" && !p->numbers.empty()) {
    value = p->numbers[0];
  } else if (p->type == "spectrum" && !p->strings.empty()) {
    if (!NamedGlassIor(p->strings[0], &value)) {
      report_->Drop(p->line, "the named spectrum of " + name +
                                 " is not a glass this reader knows; " + Number(fallback) +
                                 " is used");
      return false;
    }
    report_->Note(p->line, p->strings[0] + " is a dispersive glass in pbrt; one index at "
                               "589 nm is used");
  } else if (p->type == "spectrum" && p->numbers.size() >= 4) {
    // Linear interpolation at 589 nm, held at the ends.
    const auto& n = p->numbers;
    value = n[n.size() - 1];
    if (589 <= n[0]) value = n[1];
    for (size_t i = 0; i + 3 < n.size(); i += 2) {
      if (589 >= n[i] && 589 <= n[i + 2]) {
        const double t = n[i + 2] > n[i] ? (589 - n[i]) / (n[i + 2] - n[i]) : 0;
        value = n[i + 1] + t * (n[i + 3] - n[i + 1]);
        break;
      }
    }
    report_->Note(p->line, "the sampled index " + name + " is read at 589 nm");
  } else {
    report_->Drop(p->line, "the " + p->type + " value of " + name + " cannot be used as an index "
                               "of refraction; " + Number(fallback) + " is used");
    return false;
  }
  if (!Finite(value) || value <= 0) {
    report_->Drop(p->line, "the index of refraction " + name + " is not positive; " +
                               Number(fallback) + " is used");
    return false;
  }
  *eta = value;
  return true;
}

namespace {

// The spectrum of a conductor's `eta` or `k` as (wavelength, value) pairs: one
// of pbrt's named metal spectra or sampled values, `default_name` when the
// parameter is missing. False for anything else (RGB values, textures,
// unknown names), which the per-channel path handles and reports.
bool ConductorSpectrumPairs(const MaterialDef& def, const std::string& name,
                            const char* default_name, std::vector<double>* pairs) {
  const Param* p = def.params.FindAny(name);
  if (!p) return PbrtMetalSpectrum(default_name, pairs);
  if (p->type != "spectrum") return false;
  if (!p->strings.empty()) return PbrtMetalSpectrum(p->strings[0], pairs);
  *pairs = p->numbers;
  return !pairs->empty();
}

}  // namespace

bool MaterialConverter::Spectrum3(const MaterialDef& def, const std::string& name,
                                  const char* metal_default, Vec3* out) {
  const bool is_eta = name.size() >= 3 && name.compare(name.size() - 3, 3, "eta") == 0;
  usd_scene_import::ComplexIor ior;
  usd_scene_import::FindNamedMetal(metal_default, &ior);
  *out = is_eta ? ior.eta : ior.k;
  const Param* p = def.params.FindAny(name);
  if (!p) return true;
  if (p->type == "rgb" && p->numbers.size() >= 3) {
    // The complex index is modelled per channel of linear Rec. 709.
    Vec3 rgb = {p->numbers[0], p->numbers[1], p->numbers[2]};
    const std::string space = MaterialXColorSpace(ParamColorSpace(*p, def.color_space));
    if (!space.empty()) {
      usd_scene_import::ColorToLinearRec709(rgb, space, &rgb);
      report_->Note(p->line, "the RGB " + name + " is converted to linear Rec. 709, where the "
                                 "conductor is modelled per channel");
    }
    *out = ClampVec(rgb, 0, 1e9);
    return true;
  }
  if (p->type == "spectrum" && !p->strings.empty()) {
    const std::string& s = p->strings[0];
    // metal-<name>-eta and metal-<name>-k
    if (s.rfind("metal-", 0) == 0) {
      const bool eta_name = s.size() > 4 && s.compare(s.size() - 4, 4, "-eta") == 0;
      const bool k_name = !eta_name && s.size() > 2 && s.compare(s.size() - 2, 2, "-k") == 0;
      if (eta_name || k_name) {
        const std::string metal = s.substr(6, s.size() - 6 - (eta_name ? 4 : 2));
        if (usd_scene_import::FindNamedMetal(metal, &ior)) {
          *out = eta_name ? ior.eta : ior.k;
          return true;
        }
      }
    }
    report_->Drop(p->line, "the named spectrum of " + name +
                               " is not a metal this reader knows; copper is used");
    return false;
  }
  if (p->type == "spectrum" && !p->numbers.empty()) {
    Vec3 rgb;
    if (SpectrumPairsToRgb(p->numbers, &rgb)) {
      report_->Note(p->line, "the sampled spectrum " + name + " is reduced to an RGB value");
      *out = rgb;
      return true;
    }
  }
  report_->Drop(p->line, "the " + p->type + " value of " + name +
                             " cannot be used here; copper is used");
  return false;
}

void MaterialConverter::SetColor(SurfaceSpec* spec, const char* input, const ColorParam& p) {
  if (p.state == State::kConstant) spec->SetColor(input, p.value, p.color_space);
  else if (p.state == State::kTexture)
    spec->SetTexture(input, SurfaceInput::Type::kColor, p.texture);
}

double MaterialConverter::Roughness(SurfaceSpec* spec, const MaterialDef& def,
                                    const std::string& prefix, const char* roughness_input,
                                    const char* anisotropy_input) {
  const FloatParam base = FloatOf(def, prefix + "roughness");
  const FloatParam u_param = FloatOf(def, prefix + "uroughness");
  const FloatParam v_param = FloatOf(def, prefix + "vroughness");
  const bool remap = def.params.Bool(prefix + "remaproughness", true);
  auto pick = [&](const FloatParam& axis) {
    return axis.state == State::kConstant || axis.state == State::kTexture ? axis : base;
  };
  const FloatParam u = pick(u_param), v = pick(v_param);

  if (u.state == State::kTexture || v.state == State::kTexture) {
    // pbrt: alpha = sqrt(roughness) when remapped, else roughness; OpenPBR:
    // roughness = sqrt(alpha).
    TexturePtr tex = u.state == State::kTexture ? u.texture : v.texture;
    if (u.state != v.state || (u.texture && v.texture && u.texture != v.texture))
      report_->Note(def.line, "a roughness texture on one axis only, or two different "
                              "textures: one texture is used for both axes");
    TexturePtr positive = BinaryTexture(Op::kMax, tex, ConstantFloat(0));
    spec->SetTexture(roughness_input, SurfaceInput::Type::kFloat,
                     BinaryTexture(Op::kPower, positive, ConstantFloat(remap ? 0.25 : 0.5)));
    return -1;
  }
  auto alpha = [&](const FloatParam& axis) {
    const double r = axis.state == State::kConstant ? std::max(0.0, axis.value) : 0.0;
    return remap ? std::sqrt(r) : r;
  };
  const usd_scene_import::OpenPbrRoughness conv =
      usd_scene_import::OpenPbrRoughnessFromAlphas(alpha(u), alpha(v));
  spec->SetFloat(roughness_input, conv.roughness);
  if (conv.anisotropy > 0) {
    spec->SetFloat(anisotropy_input, conv.anisotropy);
    if (conv.swapped_axes)
      report_->Note(def.line, "the surface is rougher along v than along u; OpenPBR puts "
                              "the anisotropy along the tangent, so it points the wrong way");
  }
  return conv.roughness;
}

void MaterialConverter::Conductor(SurfaceSpec* spec, const MaterialDef& def,
                                  const std::string& prefix, double interface_eta) {
  spec->SetFloat("base_metalness", 1);
  const ColorParam reflectance = Color(def, "reflectance", true);
  if (reflectance.state == State::kTexture) {
    TexturePtr f0 = reflectance.texture;
    if (interface_eta != 1.0) {
      // pbrt: eta = 1 and k = 2 sqrt(r) / sqrt(1 - r), both divided by the index of the
      // coating, so the F0 under the coating is ((n - 1)^2 + k^2) / ((n + 1)^2 + k^2) with
      // n = 1 / eta_i and k^2 = 4 r / ((1 - r) eta_i^2), r clamped to 0.9999.
      const double n = 1.0 / interface_eta;
      TexturePtr r = BinaryTexture(Op::kMin, reflectance.texture, ConstantFloat(0.9999));
      TexturePtr one = ConstantColor({1, 1, 1});
      TexturePtr k2 = BinaryTexture(
          Op::kDivide, Mul(r, 4.0 * n * n), BinaryTexture(Op::kSubtract, one, r));
      f0 = BinaryTexture(Op::kDivide,
                         BinaryTexture(Op::kAdd, k2, ConstantFloat((n - 1) * (n - 1))),
                         BinaryTexture(Op::kAdd, k2, ConstantFloat((n + 1) * (n + 1))));
    }
    spec->SetTexture("base_color", SurfaceInput::Type::kColor, f0);
    spec->SetColor("specular_color", {1, 1, 1});
    report_->Note(def.line, "a textured conductor reflectance sets base_color (divided by the "
                            "coating's index as pbrt does); the F82 tint is left at white");
    return;
  }
  usd_scene_import::ComplexIor ior;
  // The colour space of the result: the reflectance's (F0 is the reflectance
  // itself, the tint follows it channel by channel), Rec. 709 otherwise.
  std::string tag;
  Vec3& eta = ior.eta;
  Vec3& k = ior.k;
  if (reflectance.state == State::kConstant) {
    // pbrt: eta = 1 and k = 2 sqrt(r) / sqrt(1 - r), both divided by the index of
    // the medium above the conductor.
    eta = {1, 1, 1};
    k = usd_scene_import::ExtinctionFromReflectance(reflectance.value);
    tag = reflectance.color_space;
  } else {
    // pbrt evaluates the Fresnel term of spectral indices per wavelength, which
    // is not the Fresnel term of their per-channel averages (those give gold a
    // paler F0).
    std::vector<double> eta_pairs, k_pairs;
    Vec3 f0, tint;
    if (ConductorSpectrumPairs(def, prefix + "eta", "metal-Cu-eta", &eta_pairs) &&
        ConductorSpectrumPairs(def, prefix + "k", "metal-Cu-k", &k_pairs) &&
        SpectralConductorInputs(eta_pairs, k_pairs, interface_eta, &f0, &tint)) {
      spec->SetColor("base_color", f0, tag);
      spec->SetColor("specular_color", tint, tag);
      return;
    }
    Spectrum3(def, prefix + "eta", "Cu", &eta);
    Spectrum3(def, prefix + "k", "Cu", &k);
  }
  for (size_t i = 0; i < 3; ++i) {
    eta[i] /= interface_eta;
    k[i] /= interface_eta;
  }
  usd_scene_import::ConductorInputs in =
      usd_scene_import::ConductorOpenPbrInputs(ior, {1, 1, 1});
  if (interface_eta != 1.0) {
    // Under a coating: F0 as above, the edge tint from the reflectance at the
    // cosine refracted from 1/7 (see RefractedCosine), and where that tint
    // would exceed 1, F0 fitted to the refracted albedo.
    const Vec3 f0 = usd_scene_import::ConductorF0(ior);
    const double mu = 1.0 / 7.0;
    for (size_t i = 0; i < 3; ++i) {
      const double f0_i = std::clamp(f0[i], 0.0, 1.0);
      const double schlick = f0_i + (1 - f0_i) * std::pow(1 - mu, 5.0);
      const double edge = usd_scene_import::ConductorFresnel(RefractedCosine(mu, interface_eta),
                                                             ior.eta[i], std::max(0.0, ior.k[i]));
      in.base_color[i] = f0_i;
      in.specular_color[i] = std::clamp(schlick > 0 ? edge / schlick : 1.0, 0.0, 1.0);
      if (schlick > 0 && edge > schlick) {
        in.base_color[i] = usd_scene_import::SchlickF0ForAlbedo(
            RefractedConductorAlbedo(ior.eta[i], ior.k[i], interface_eta), f0_i);
        in.specular_color[i] = 1;
      }
    }
  }
  spec->SetColor("base_color", in.base_color, tag);
  spec->SetColor("specular_color", in.specular_color, tag);
}

void MaterialConverter::Maps(SurfaceSpec* spec, const MaterialDef& def) {
  const Param* normalmap = def.params.FindAny("normalmap");
  const Param* displacement = def.params.FindAny("displacement");
  if (def.type == "mix" || def.type == "interface") {
    // pbrt reads neither for these two; a mix takes the maps of the material it picks.
    for (const Param* p : {normalmap, displacement})
      if (p)
        report_->Note(p->line, "the " + p->name + " of a " + def.type +
                                   " material is not used (pbrt ignores it)");
    return;
  }
  // pbrt perturbs the shading frame before the BSDF is built, so the whole
  // layered BSDF, coat included, sees the perturbed normal.
  const bool coated = def.type == "coateddiffuse" || def.type == "coatedconductor";
  auto set_normal = [&](const TexturePtr& normal) {
    spec->SetTexture("geometry_normal", SurfaceInput::Type::kVector3, normal);
    if (coated) spec->SetTexture("geometry_coat_normal", SurfaceInput::Type::kVector3, normal);
  };
  std::string file;
  if (normalmap) {
    if (normalmap->type == "string" && !normalmap->strings.empty()) {
      file = normalmap->strings[0];
    } else {
      report_->Drop(normalmap->line, "a normalmap that is not a string (a file name) is "
                                     "ignored; the surface keeps its normals");
    }
  }
  if (!file.empty()) {
    // pbrt's NormalMap: the RGB of the image read as linear data, n = 2 rgb - 1,
    // in the frame (dp/du, n x dp/du, n) at the surface's own (u, 1 - v) with
    // repeat wrapping, so +y points along +v and v = 0 is the bottom row: the
    // OpenGL convention of MaterialX's normalmap. The texture mapping of the
    // material is not applied.
    if (displacement)
      report_->Note(displacement->line, "the displacement is not used: pbrt uses the normal map "
                                        "when a material has both");
    bool found = true;
    usd_scene_import::ImageSource image;
    image.file = ResolveFile(def.base_dir, file, &found);
    if (!found) {
      report_->Drop(normalmap->line, "the normal map file " + file +
                                         " was not found; the surface keeps its normals");
      return;
    }
    TexturePtr map = usd_scene_import::NormalMapTexture(
        usd_scene_import::ImageTexture(image, usd_scene_import::ImageChannels::kVector3), 1.0);
    set_normal(map);
    return;
  }
  if (!displacement) return;
  const FloatParam height = FloatOf(def, "displacement");
  if (height.state == State::kConstant) {
    // A constant offset has no slope; only pbrt's curvature term (displacement
    // times dn/du, dn/dv) could turn the normal, and on a plane or a sphere it
    // does not.
    if (height.value != 0)
      report_->Note(displacement->line, "a constant displacement does not change the shading "
                                        "normal here; it is not used");
    return;
  }
  if (height.state != State::kTexture) return;
  // pbrt's BumpMap offsets the surface along its normal by the texture value
  // (in scene units) and takes the normal of the offset surface by finite
  // differences in u and v: the normal tilts by the height's slope per unit
  // (u, v) over |dp/du|, the length of the shading tangent. MaterialX's bump
  // tilts it by that slope / 16 whatever the surface's size, so the height is
  // multiplied by the shape's per-face 16 / |dp/du| (kBumpScalePrimvar).
  set_normal(usd_scene_import::BumpTexture(
      BinaryTexture(Op::kMultiply, height.texture,
                    usd_scene_import::PrimvarTexture(kBumpScalePrimvar,
                                                     usd_scene_import::ValueType::kFloat)),
      1.0));
  report_->Note(displacement->line, "the displacement is a MaterialX bump of the height times "
                                    "16 / |dp/du| per face: the renderer's bump node filters the "
                                    "gradient, and pbrt's curvature term (displacement times "
                                    "dn/du, dn/dv) is left out");
}

bool MaterialConverter::Coefficients(const MaterialDef& def, const std::string& name,
                                     Vec3* out) {
  const Param* p = def.params.FindAny(name);
  if (!p) return false;
  const ColorParam c = Color(def, name, false);
  if (c.state == State::kConstant) {
    *out = c.Rec709();  // pbrt's RGBUnboundedSpectrum, per channel of Rec. 709
    return true;
  }
  if (c.state == State::kTexture)
    report_->Drop(p->line, "a texture for " + name + " is not supported (OpenPBR's subsurface "
                                                     "lengths are constants); its default is used");
  return false;
}

void MaterialConverter::Subsurface(SurfaceSpec* spec, const MaterialDef& def) {
  // pbrt's SubsurfaceMaterial: a dielectric interface (eta, roughness) over a
  // scattering medium given by a measured name, by sigma_a and sigma_s, or by
  // the reflectance it should show and the mean free path.
  double g = def.params.Float("g", 0);
  double scale = def.params.Float("scale", 1);
  if (!Finite(scale) || scale < 0) scale = 1;
  const std::string name = def.params.String("name", "");
  Vec3 sigma_a{0.0011, 0.0024, 0.014}, sigma_s{2.55, 3.21, 3.77};  // pbrt's default
  bool coefficients = true;
  double eta = 1.33;
  Eta(def, "eta", 1.33, &eta);
  if (!name.empty()) {
    if (!MeasuredMedium(name, &sigma_a, &sigma_s)) {
      report_->Drop(def.line, "the subsurface material names a measured medium pbrt does not "
                              "have; pbrt's default medium is used");
      sigma_a = {0.0011, 0.0024, 0.014};
      sigma_s = {2.55, 3.21, 3.77};
    }
    if (g != 0)
      report_->Note(def.line, "g is not used with named coefficients (they are reduced "
                              "scattering coefficients, so g is 0), as in pbrt");
    g = 0;
  } else if (def.params.FindAny("sigma_a") || def.params.FindAny("sigma_s")) {
    Vec3 a = sigma_a, s = sigma_s;
    const bool have_a = Coefficients(def, "sigma_a", &a);
    const bool have_s = Coefficients(def, "sigma_s", &s);
    if (!def.params.FindAny("sigma_a") || !def.params.FindAny("sigma_s"))
      report_->Drop(def.line, "a subsurface material needs both sigma_a and sigma_s (pbrt stops "
                              "with an error); the default is used for the missing one");
    if (have_a) sigma_a = a;
    if (have_s) sigma_s = s;
  } else if (def.params.FindAny("reflectance")) {
    coefficients = false;
    // The reflectance is the albedo the surface shows (pbrt inverts its
    // diffusion table to find the medium); OpenPBR's subsurface colour is the
    // same quantity. The mean free path is mfp times scale per channel.
    const ColorParam r = Color(def, "reflectance", true);
    SetColor(spec, "subsurface_color", r);
    Vec3 mfp{1, 1, 1};
    Coefficients(def, "mfp", &mfp);
    double longest = 0;
    for (double& m : mfp) {
      m = std::max(0.0, m * scale);
      longest = std::max(longest, m);
    }
    if (longest > 0) {
      spec->SetFloat("subsurface_radius", longest);
      spec->SetColor("subsurface_radius_scale",
                     {mfp[0] / longest, mfp[1] / longest, mfp[2] / longest});
    } else {
      report_->Drop(def.line, "a subsurface mean free path of 0 has no OpenPBR equivalent; "
                              "OpenPBR's default radius is used");
    }
    if (g != 0) spec->SetFloat("subsurface_scatter_anisotropy", std::clamp(g, -1.0, 1.0));
  }
  if (coefficients) {
    for (size_t i = 0; i < 3; ++i) {
      sigma_a[i] *= scale;
      sigma_s[i] *= scale;
    }
    OpenPbrSubsurface ss;
    if (SubsurfaceFromCoefficients(sigma_a, sigma_s, g, eta, &ss)) {
      spec->SetColor("subsurface_color", ss.color);
      spec->SetFloat("subsurface_radius", ss.radius);
      spec->SetColor("subsurface_radius_scale", ss.radius_scale);
      if (ss.anisotropy != 0) spec->SetFloat("subsurface_scatter_anisotropy", ss.anisotropy);
    } else {
      report_->Drop(def.line, "a subsurface medium without extinction has no OpenPBR "
                              "equivalent; OpenPBR's default radius is used");
    }
    report_->Note(def.line, "subsurface: the colour is the albedo of pbrt's photon beam "
                            "diffusion under the interface and the radius the mean free path "
                            "per channel; the renderer's own profile replaces pbrt's");
  }
  spec->SetFloat("subsurface_weight", 1);
  spec->SetFloat("specular_ior", eta);
  Roughness(spec, def, "", "specular_roughness", "specular_roughness_anisotropy");
  ReportUnusedParameters(def, {"name", "sigma_a", "sigma_s", "reflectance", "mfp", "g", "scale",
                               "eta", "roughness", "uroughness", "vroughness",
                               "remaproughness"});
}

void MaterialConverter::ReportUnusedParameters(const MaterialDef& def,
                                               const std::vector<std::string>& used) {
  const std::set<std::string> known(used.begin(), used.end());
  for (const Param& p : def.params.items()) {
    if (p.name == "type" || p.name == "displacement" || p.name == "normalmap") continue;
    if (!known.count(p.name))
      report_->Note(p.line, "the parameter " + p.name + " of a " + def.type +
                                " material is not used");
  }
}

// ------------------------------------------------------------------ materials

ConvertedMaterial MaterialConverter::Convert(const MaterialDef& def) {
  if (!def.name.empty()) {
    if (std::find(material_stack_.begin(), material_stack_.end(), def.name) !=
        material_stack_.end()) {
      report_->Drop(def.line, "material " + def.name + " mixes itself; it is replaced by grey");
      ConvertedMaterial grey;
      grey.spec = DefaultSpec();
      grey.supported = false;
      return grey;
    }
    material_stack_.push_back(def.name);
  }
  ConvertedMaterial out = ConvertGuarded(def);
  if (!def.name.empty()) material_stack_.pop_back();
  return out;
}

ConvertedMaterial MaterialConverter::ConvertGuarded(const MaterialDef& def) {
  ConvertedMaterial out;
  SurfaceSpec& spec = out.spec;
  const std::string& type = def.type;

  auto reflectance = [&](const char* input, const char* name, const Vec3& fallback) {
    const ColorParam c = Color(def, name, true);
    if (c.state == State::kConstant || c.state == State::kTexture) SetColor(&spec, input, c);
    else spec.SetColor(input, fallback);
    return c;
  };

  if (type == "diffuse") {
    reflectance("base_color", "reflectance", kGrey);
    spec.SetFloat("specular_weight", 0);
    ReportUnusedParameters(def, {"reflectance"});
  } else if (type == "coateddiffuse") {
    const ColorParam r = Color(def, "reflectance", true);
    const double roughness =
        Roughness(&spec, def, "", "coat_roughness", "coat_roughness_anisotropy");
    double eta = 1.5;
    Eta(def, "eta", 1.5, &eta);
    const FloatParam thickness_param = FloatOf(def, "thickness");
    double thickness = 0.01;
    if (thickness_param.state == State::kConstant) thickness = std::max(0.0, thickness_param.value);
    else if (thickness_param.state == State::kTexture)
      report_->Note(def.line, "a coating thickness texture is not used; 0.01 is assumed");
    const int max_depth = std::max(1, def.params.Int("maxdepth", 10));
    if (const Param* albedo = def.params.FindAny("albedo")) {
      const bool zero = albedo->type == "rgb" && albedo->numbers.size() >= 3 &&
                        albedo->numbers[0] == 0 && albedo->numbers[1] == 0 &&
                        albedo->numbers[2] == 0;
      if (!zero)
        report_->Drop(albedo->line, "the scattering medium of the coating (albedo, g) is not "
                                    "supported; the coating is clear");
    }
    const double alpha = roughness >= 0 ? roughness * roughness : 0.1;
    if (roughness < 0)
      report_->Note(def.line, "a textured coating roughness: the albedo match assumes alpha 0.1");
    if (r.state == State::kTexture) {
      // The hemispherical albedo series and OpenPBR's base darkening as nodes, per channel.
      const CoatedDiffuseFit fit = CoatedDiffuseHemisphericalFit(eta, alpha, thickness);
      const CoatedDiffuseTerms& t = fit.layer;
      const OpenPbrCoat& coat = fit.coat;
      const int bounces = std::clamp((max_depth + 1) / 2, 1, 1000);
      TexturePtr one = ConstantColor({1, 1, 1});
      // pbrt clamps the reflectance to [0, 1] before its layered walk (an
      // albedo image texture with a folded-in scale, then the material), so a
      // texture scaled above 1 saturates there at the albedo of reflectance 1.
      // Clamping only the matched base colour would let it reach 1 instead.
      TexturePtr reflect = BinaryTexture(
          Op::kMin, BinaryTexture(Op::kMax, r.texture, ConstantFloat(0)), ConstantFloat(1));
      TexturePtr rk = Mul(reflect, t.k);
      TexturePtr cut = BinaryTexture(Op::kSubtract, one,
                                     BinaryTexture(Op::kPower, rk, ConstantFloat(bounces)));
      TexturePtr series = BinaryTexture(Op::kDivide, cut, BinaryTexture(Op::kSubtract, one, rk));
      TexturePtr d = BinaryTexture(Op::kMultiply, Mul(reflect, t.t0 * t.e), series);
      // The coat's own reflection differs between the models; keep the totals equal.
      d = BinaryTexture(Op::kMax, BinaryTexture(Op::kAdd, d, ConstantFloat(fit.offset)),
                        ConstantFloat(0));
      TexturePtr denom = BinaryTexture(Op::kAdd, Mul(d, coat.kc), ConstantFloat(coat.c));
      TexturePtr b = BinaryTexture(Op::kDivide, d, denom);
      b = BinaryTexture(Op::kMin, BinaryTexture(Op::kMax, b, ConstantFloat(0)), ConstantFloat(1));
      spec.SetTexture("base_color", SurfaceInput::Type::kColor, b);
    } else {
      int clamped = 0;
      const Vec3 base = MatchCoatedDiffuseBaseColor(
          r.state == State::kConstant ? r.Rec709() : Vec3{0.5, 0.5, 0.5}, eta, alpha, thickness,
          max_depth, &clamped);
      spec.SetColor("base_color", base);
      if (clamped > 0)
        report_->Note(def.line, "the reflectance of a coated diffuse needs a base colour above "
                                "OpenPBR's range in " + std::to_string(clamped) +
                                    " channel(s); it is clamped");
    }
    report_->Note(def.line, "coateddiffuse: the base colour is matched to pbrt's "
                            "cosine-weighted hemispherical albedo (coat thickness, bounce "
                            "limit and the coat's interface folded in per RGB channel); "
                            "single directions and spectral reflectance are approximate");
    spec.SetFloat("specular_weight", 0);
    spec.SetFloat("coat_weight", 1);
    spec.SetFloat("coat_ior", eta);
    ReportUnusedParameters(def, {"reflectance", "roughness", "uroughness", "vroughness",
                                 "remaproughness", "eta", "thickness", "maxdepth", "nsamples",
                                 "albedo", "g"});
  } else if (type == "dielectric") {
    double eta = 1.5;
    Eta(def, "eta", 1.5, &eta);
    Roughness(&spec, def, "", "specular_roughness", "specular_roughness_anisotropy");
    spec.SetColor("base_color", {1, 1, 1});
    spec.SetFloat("transmission_weight", 1);
    spec.SetFloat("specular_ior", eta);
    ReportUnusedParameters(def, {"eta", "roughness", "uroughness", "vroughness",
                                 "remaproughness"});
  } else if (type == "thindielectric") {
    double eta = 1.5;
    Eta(def, "eta", 1.5, &eta);
    spec.SetColor("base_color", {1, 1, 1});
    spec.SetFloat("transmission_weight", 1);
    spec.SetFloat("specular_ior", eta);
    spec.SetFloat("specular_roughness", 0);
    spec.SetBool("geometry_thin_walled", true);
    ReportUnusedParameters(def, {"eta"});
  } else if (type == "conductor") {
    Conductor(&spec, def, "", 1.0);
    Roughness(&spec, def, "", "specular_roughness", "specular_roughness_anisotropy");
    ReportUnusedParameters(def, {"eta", "k", "reflectance", "roughness", "uroughness",
                                 "vroughness", "remaproughness"});
  } else if (type == "coatedconductor") {
    double interface_eta = 1.5;
    Eta(def, "interface.eta", 1.5, &interface_eta);
    Conductor(&spec, def, "conductor.", interface_eta);
    const double conductor_roughness =
        Roughness(&spec, def, "conductor.", "specular_roughness", "specular_roughness_anisotropy");
    const double coat_roughness =
        Roughness(&spec, def, "interface.", "coat_roughness", "coat_roughness_anisotropy");
    spec.SetFloat("coat_weight", 1);
    spec.SetFloat("coat_ior", interface_eta);
    if (const Param* p = def.params.FindAny("albedo"))
      report_->Drop(p->line, "the scattering medium of the coating (albedo, g) is not "
                             "supported; the coating is clear");
    const FloatParam thickness_param = FloatOf(def, "thickness");
    double thickness = 0.01;
    if (thickness_param.state == State::kConstant) thickness = std::max(0.0, thickness_param.value);
    else if (thickness_param.state == State::kTexture)
      report_->Note(def.line, "a coating thickness texture is not used; 0.01 is assumed");
    const int max_depth = std::max(1, def.params.Int("maxdepth", 10));
    const double alpha = coat_roughness >= 0 ? coat_roughness * coat_roughness : 0.1;
    const double conductor_alpha =
        conductor_roughness >= 0 ? conductor_roughness * conductor_roughness : 0.1;
    if (coat_roughness < 0 || conductor_roughness < 0)
      report_->Note(def.line, "a textured coating or conductor roughness: the coat match "
                              "assumes alpha 0.1 for it");
    // The width of the conductor's lobe seen from outside. In pbrt the light
    // refracts into the coat, reflects off the conductor and refracts out: a
    // tilt of the conductor's microfacets turns the outgoing direction eta times
    // as far as without the coat, and each crossing of the rough interface turns
    // it by about (eta - 1) times the facet tilt, less than a reflection would.
    // A Monte Carlo of that walk near normal incidence gives a lobe close to one
    // GGX surface of alpha = ((eta a_cond)^1.5 + (0.88 (eta - 1) a_coat)^1.5)^(1/1.5)
    // (within about 10 % for alphas up to 0.3 and eta from 1.3 to 2; the GGX
    // tails make the two parts add more than in quadrature). OpenPBR's coat
    // roughens the metal to alpha^2 = a_spec^2 + 2 a_coat^2, as if each crossing
    // were a full reflection: at eta 1.5 a glossy coated metal turns satin. The
    // OpenPBR roughnesses are chosen so that the roughened metal has pbrt's
    // width: the coat keeps pbrt's roughness when the conductor is rough enough,
    // and otherwise it is lowered to the roughest value that still allows it
    // (the specular roughness is then 0).
    double openpbr_coat_alpha = alpha;
    {
      const SurfaceInput* spec_in = spec.Find("specular_roughness");
      const SurfaceInput* coat_in = spec.Find("coat_roughness");
      const double base_scale = std::pow(interface_eta, 1.5);
      const double coat_scale = std::pow(0.88 * std::max(0.0, interface_eta - 1), 1.5);
      // The target alpha^2 from the two alphas.
      const auto target_of = [&](double a_cond, double a_coat) {
        return std::pow(base_scale * std::pow(a_cond, 1.5) + coat_scale * std::pow(a_coat, 1.5),
                        4.0 / 3.0);
      };
      const double target_c = target_of(conductor_alpha, alpha);
      openpbr_coat_alpha = std::sqrt(std::min(alpha * alpha, target_c / 2));
      if (conductor_roughness >= 0 && coat_roughness >= 0) {
        spec.SetFloat("coat_roughness", std::sqrt(openpbr_coat_alpha));
        spec.SetFloat("specular_roughness",
                      std::pow(std::max(0.0, target_c - 2 * alpha * alpha), 0.25));
      } else if (spec_in && coat_in) {
        // The same on the roughness graphs: alpha^1.5 is r^3 and alpha^2 is r^4.
        auto graph = [](const SurfaceInput* in) {
          return in->value.texture ? in->value.texture : ConstantFloat(in->value.constant[0]);
        };
        auto power = [](TexturePtr t, double e) {
          return BinaryTexture(Op::kPower, std::move(t), ConstantFloat(e));
        };
        TexturePtr spec_r = graph(spec_in), coat_r = graph(coat_in);
        TexturePtr ac2 = power(coat_r, 4);
        TexturePtr target = power(BinaryTexture(Op::kAdd, Mul(power(spec_r, 3), base_scale),
                                                Mul(power(coat_r, 3), coat_scale)),
                                  4.0 / 3.0);
        TexturePtr coat2 = BinaryTexture(Op::kMin, ac2, Mul(target, 0.5));
        TexturePtr spec2 = BinaryTexture(
            Op::kMax, BinaryTexture(Op::kSubtract, target, Mul(ac2, 2)), ConstantFloat(0));
        spec.SetTexture("coat_roughness", SurfaceInput::Type::kFloat, power(coat2, 0.25));
        spec.SetTexture("specular_roughness", SurfaceInput::Type::kFloat, power(spec2, 0.25));
      }
    }
    // pbrt's layered walk already traps light between the coat and the mirror-like
    // conductor; OpenPBR's coat darkening would remove it a second time. The
    // darkening is off and the losses of pbrt's coat (its rough interface,
    // thickness and bounce limit) are folded into the metal's specular_weight.
    Vec3 f0{0.9, 0.9, 0.9}, tint{1, 1, 1};
    const SurfaceInput* base = spec.Find("base_color");
    const SurfaceInput* edge = spec.Find("specular_color");
    if (base && !base->value.texture) f0 = base->value.constant;
    if (edge && !edge->value.texture) tint = edge->value.constant;
    bool clamped = false;
    const double weight = MatchCoatedConductorSpecularWeight(
        f0, tint, interface_eta, alpha, conductor_alpha, thickness, max_depth, CoatDarkening{0, 1},
        0, &clamped, openpbr_coat_alpha);
    spec.SetFloat("specular_weight", weight);
    spec.SetFloat("coat_darkening", 0);
    report_->Note(def.line, "coatedconductor: the conductor's index is divided by the coating's "
                            "as pbrt does and its colour is taken at the angles refracted into the "
                            "coating; the coat and specular roughnesses give OpenPBR's coat-roughened "
                            "metal the width of pbrt's refracted lobe; coat_darkening is 0 and "
                            "specular_weight matches pbrt's cosine-weighted hemispherical albedo in "
                            "luminance (coat thickness, bounce limit and the coat's interface folded "
                            "in); single directions and the colour are approximate");
    ReportUnusedParameters(
        def, {"interface.eta", "interface.roughness", "interface.uroughness",
              "interface.vroughness", "interface.remaproughness", "conductor.eta", "conductor.k",
              "conductor.roughness", "conductor.uroughness", "conductor.vroughness",
              "conductor.remaproughness", "reflectance", "thickness", "maxdepth", "nsamples",
              "albedo", "g"});
  } else if (type == "diffusetransmission") {
    ColorParam r = Color(def, "reflectance", true), t = Color(def, "transmittance", true);
    if (r.state != State::kConstant && r.state != State::kTexture) {
      r.state = State::kConstant;
      r.value = {0.25, 0.25, 0.25};
    }
    if (t.state != State::kConstant && t.state != State::kTexture) {
      t.state = State::kConstant;
      t.value = {0.25, 0.25, 0.25};
    }
    const FloatParam scale_param = FloatOf(def, "scale");
    double scale = 1;
    if (scale_param.state == State::kConstant) scale = scale_param.value;
    else if (scale_param.state == State::kTexture)
      report_->Note(def.line, "a scale texture on a diffuse transmission material is not used");
    // OpenPBR's thin-walled subsurface reflects 0.5 S (1 - g) and transmits
    // 0.5 S (1 + g) (S the subsurface colour, g the scatter anisotropy), so
    // S = R + T per channel and g = (T - R) / (T + R) on the means.
    spec.SetFloat("subsurface_weight", 1);
    spec.SetBool("geometry_thin_walled", true);
    spec.SetFloat("specular_weight", 0);
    if (r.state == State::kConstant && t.state == State::kConstant &&
        r.color_space != t.color_space) {
      // Different colour spaces (an Attribute default): both in Rec. 709.
      r.value = r.Rec709();
      t.value = t.Rec709();
      r.color_space.clear();
      t.color_space.clear();
    }
    if (r.state == State::kConstant && t.state == State::kConstant) {
      const Vec3 rs = ClampVec({r.value[0] * scale, r.value[1] * scale, r.value[2] * scale}, 0, 1),
                 ts = ClampVec({t.value[0] * scale, t.value[1] * scale, t.value[2] * scale}, 0, 1);
      const usd_scene_import::ThinWalledSubsurface sheet =
          usd_scene_import::ThinWalledSubsurfaceFromAlbedos(rs, ts);
      spec.SetColor("subsurface_color", sheet.color, r.color_space);
      spec.SetFloat("subsurface_scatter_anisotropy", sheet.anisotropy);
      spec.SetColor("base_color", rs, r.color_space);
    } else {
      TexturePtr rt =
          r.state == State::kTexture ? r.texture : ConstantColor(r.value, r.color_space);
      TexturePtr tt =
          t.state == State::kTexture ? t.texture : ConstantColor(t.value, t.color_space);
      TexturePtr sum = BinaryTexture(Op::kMin, BinaryTexture(Op::kAdd, Mul(rt, scale), Mul(tt, scale)),
                                     ConstantFloat(1));
      spec.SetTexture("subsurface_color", SurfaceInput::Type::kColor, sum);
      spec.SetFloat("subsurface_scatter_anisotropy", 0);
      report_->Note(def.line, "textured diffuse transmission: the reflection to transmission "
                              "split is fixed at one half");
    }
    report_->Note(def.line, "diffusetransmission is OpenPBR's thin-walled subsurface: the "
                            "reflected and transmitted colours share one tint, and their ratio "
                            "is one number (the means)");
    ReportUnusedParameters(def, {"reflectance", "transmittance", "scale"});
  } else if (type == "mix") {
    const Param* names = def.params.Find("materials", {"string"});
    auto mix = std::make_shared<usd_scene_import::SurfaceMix>();
    SurfaceSpec* slots[2] = {&mix->bg, &mix->fg};
    for (size_t i = 0; i < 2; ++i) {
      const auto it = names && i < names->strings.size()
                          ? scene_.named_materials.find(names->strings[i])
                          : scene_.named_materials.end();
      if (it == scene_.named_materials.end()) {
        report_->Drop(def.line, "a mix material names a material that is not defined; grey is "
                                "used for it");
        *slots[i] = DefaultSpec();
        out.supported = false;
      } else {
        *slots[i] = Convert(it->second).spec;
      }
    }
    const FloatParam amount = FloatOf(def, "amount");
    if (amount.state == State::kTexture) mix->amount.texture = amount.texture;
    else mix->amount.constant = {amount.state == State::kConstant ? amount.value : 0.5, 0, 0};
    mix->amount.constant[0] = std::clamp(mix->amount.constant[0], 0.0, 1.0);
    // pbrt picks materials[1] with the probability `amount`, which averages to this blend.
    spec.mix = mix;
    ReportUnusedParameters(def, {"materials", "amount"});
  } else if (type == "subsurface") {
    Subsurface(&spec, def);
  } else if (type == "interface") {
    spec = DefaultSpec();
    spec.SetFloat("geometry_opacity", 0);
    out.is_interface = true;
  } else if (type == "measured") {
    if (!Measured(&spec, def)) {
      spec = DefaultSpec();
      out.supported = false;
    }
  } else {
    report_->Drop(def.line, "the material type " +
                                (type.empty() ? std::string("(none)") : type) +
                                " is not supported; the neutral grey material is used");
    spec = DefaultSpec();
    out.supported = false;
  }
  if (out.supported) Maps(&spec, def);
  return out;
}

// ----------------------------------------------------------------- measured

bool MaterialConverter::Measured(SurfaceSpec* spec, const MaterialDef& def) {
  const std::string file = def.params.String("filename", "");
  ReportUnusedParameters(def, {"filename"});
  if (file.empty()) {
    report_->Drop(def.line, "the measured material has no filename; the neutral grey material "
                            "is used");
    return false;
  }
  if (!options_.reader) {
    report_->Drop(def.line, "the measured material's file was not read (no file access); the "
                            "neutral grey material is used");
    return false;
  }
  for (const std::string& candidate : CandidatePaths(def.base_dir, options_.root_dir, file)) {
    if (!usd_scene_import::NetworkPathRefusal(candidate).empty()) continue;
    const std::string key = PathKey(candidate);
    auto cached = measured_.find(key);
    if (cached == measured_.end()) {
      std::string bytes, read_error;
      if (!options_.reader(candidate, &bytes, &read_error)) continue;
      SurfaceSpec fit;
      std::string fit_error;
      if (!usd_scene_import::MeasuredBsdfToOpenPbr(bytes, &fit, &fit_error) && fit_error.empty())
        fit_error = "it cannot be read";
      cached = measured_.emplace(key, std::make_pair(std::move(fit), fit_error)).first;
    }
    if (!cached->second.second.empty()) {
      report_->Drop(def.line, "the measured material's file " + file + " cannot be used (" +
                                  cached->second.second + "); the neutral grey material is used");
      return false;
    }
    *spec = cached->second.first;
    report_->Note(def.line, usd_scene_import::kMeasuredBsdfNote);
    return true;
  }
  report_->Drop(def.line, "the measured material's file " + file +
                              " cannot be read; the neutral grey material is used");
  return false;
}

bool MaterialConverter::InteriorMedium(const std::string& name, int line,
                                       usd_scene_import::OpenPbrInteriorMedium* out) {
  const auto it = scene_.media.find(name);
  if (it == scene_.media.end()) {
    report_->Drop(line, "a MediumInterface names a medium that is not defined; ignored");
    return false;
  }
  const MediumDef& def = it->second;
  const std::string type = def.params.String("type", "");
  if (type != "homogeneous") {
    const bool known = type == "uniformgrid" || type == "rgbgrid" || type == "cloud" ||
                       type == "nanovdb";
    report_->Drop(def.line, known ? "a " + type + " medium is not supported (only homogeneous "
                                                  "media inside a shape are); it is dropped"
                                  : "a medium of an unknown type is dropped");
    return false;
  }
  // Coefficients as linear Rec. 709 (pbrt's RGBUnboundedSpectrum in the
  // medium's colour space, or a sampled spectrum).
  auto coefficient = [&](const char* param, const Vec3& fallback) {
    const Param* p = def.params.FindAny(param);
    if (!p) return fallback;
    if (p->type == "rgb" && p->numbers.size() >= 3) {
      Vec3 v{p->numbers[0], p->numbers[1], p->numbers[2]};
      usd_scene_import::ColorToLinearRec709(
          v, MaterialXColorSpace(ParamColorSpace(*p, def.color_space)), &v);
      return ClampVec(v, 0, 1e30);
    }
    if (p->type == "spectrum" && !p->numbers.empty()) {
      Vec3 v;
      if (SpectrumPairsToRgb(p->numbers, &v)) return v;
    }
    report_->Drop(p->line, std::string("the medium's ") + param +
                               " is not an RGB value or a sampled spectrum; its default is used");
    return fallback;
  };
  Vec3 sigma_a{1, 1, 1}, sigma_s{1, 1, 1};
  bool preset = false;
  const std::string preset_name = def.params.String("preset", "");
  if (!preset_name.empty()) {
    preset = MeasuredMedium(preset_name, &sigma_a, &sigma_s);
    if (!preset)
      report_->Drop(def.line, "a medium preset that pbrt does not have is ignored");
  }
  if (!preset) {
    sigma_a = coefficient("sigma_a", {1, 1, 1});
    sigma_s = coefficient("sigma_s", {1, 1, 1});
  }
  double scale = def.params.Float("scale", 1);
  if (!Finite(scale) || scale < 0) scale = 1;
  for (size_t i = 0; i < 3; ++i) {
    sigma_a[i] *= scale;
    sigma_s[i] *= scale;
  }
  if (const Param* le = def.params.FindAny("Le"))
    report_->Drop(le->line, "the emission of a medium (Le) is not supported; it is dropped");
  *out = usd_scene_import::InteriorMediumFromCoefficients(sigma_a, sigma_s,
                                                          def.params.Float("g", 0));
  return true;
}

usd_scene_import::TexturePtr MaterialConverter::DisplacementTexture(const std::string& name,
                                                                   int line) {
  return Texture(name, false, line);
}

bool UsesPositionProjection(const usd_scene_import::TexturePtr& texture) {
  if (!texture) return false;
  using Kind = usd_scene_import::TexcoordProjection::Kind;
  const usd_scene_import::TextureNode& t = *texture;
  if (t.kind == usd_scene_import::TextureNode::Kind::kImage && t.image.projection.kind != Kind::kUv)
    return true;
  if (t.kind == usd_scene_import::TextureNode::Kind::kChecker && t.projection.kind != Kind::kUv)
    return true;
  for (const usd_scene_import::TexturePtr& input : t.inputs)
    if (UsesPositionProjection(input)) return true;
  return false;
}

bool UsesSurfaceParametrisation(const usd_scene_import::TexturePtr& texture) {
  if (!texture) return false;
  using Kind = usd_scene_import::TexcoordProjection::Kind;
  using Node = usd_scene_import::TextureNode;
  const Node& t = *texture;
  if (t.kind == Node::Kind::kImage && t.image.projection.kind == Kind::kUv) return true;
  if (t.kind == Node::Kind::kChecker && t.projection.kind == Kind::kUv) return true;
  if (t.kind == Node::Kind::kNormalMap || t.kind == Node::Kind::kBump) return true;
  for (const usd_scene_import::TexturePtr& input : t.inputs)
    if (UsesSurfaceParametrisation(input)) return true;
  return false;
}

const char kBumpScalePrimvar[] = "pbrtBumpScale";

namespace {

bool ReadsBumpScale(const usd_scene_import::TexturePtr& texture) {
  if (!texture) return false;
  if (texture->kind == usd_scene_import::TextureNode::Kind::kPrimvar &&
      texture->primvar == kBumpScalePrimvar)
    return true;
  for (const usd_scene_import::TexturePtr& input : texture->inputs)
    if (ReadsBumpScale(input)) return true;
  return false;
}

}  // namespace

bool UsesBumpScale(const SurfaceSpec& spec) {
  for (const SurfaceInput& input : spec.inputs)
    if (ReadsBumpScale(input.value.texture)) return true;
  if (spec.mix)
    return UsesBumpScale(spec.mix->bg) || UsesBumpScale(spec.mix->fg) ||
           ReadsBumpScale(spec.mix->amount.texture);
  return false;
}

bool NeedsSurfaceParametrisation(const SurfaceSpec& spec) {
  for (const SurfaceInput& input : spec.inputs) {
    if (UsesSurfaceParametrisation(input.value.texture)) return true;
    if ((input.name == "specular_roughness_anisotropy" ||
         input.name == "coat_roughness_anisotropy") &&
        (input.value.texture || input.value.constant[0] > 0))
      return true;
  }
  if (UsesSurfaceParametrisation(spec.displacement)) return true;
  if (spec.mix)
    return NeedsSurfaceParametrisation(spec.mix->bg) ||
           NeedsSurfaceParametrisation(spec.mix->fg) ||
           UsesSurfaceParametrisation(spec.mix->amount.texture);
  return false;
}

bool MaterialConverter::ConvertAlpha(const Shape& shape, usd_scene_import::SurfaceValue* value,
                                     bool* hidden) {
  *hidden = false;
  const Param* p = shape.params.FindAny("alpha");
  if (!p) return false;
  if (p->type == "float" && !p->numbers.empty()) {
    const double a = p->numbers[0];
    if (!(a < 1)) return false;
    value->constant = {std::max(0.0, a), 0, 0};
    *hidden = a <= 0;
    return true;
  }
  if (p->type == "texture" && !p->strings.empty()) {
    TexturePtr tex = Texture(p->strings[0], false, p->line);
    if (!tex) return false;
    value->texture = tex;
    return true;
  }
  report_->Drop(p->line, "a shape alpha that is not a float or a float texture is ignored");
  return false;
}

}  // namespace usd_pbrt
