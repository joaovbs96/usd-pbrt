// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0

#include "pbrt/environmentReader.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <system_error>
#include <vector>

#include "usd_scene_import/io/exr.h"
#include "usd_scene_import/io/file_read.h"

// PNG files are decoded by the vendored stb_image, kept private to this file.
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include "stb_image.h"
#ifdef _MSC_VER
#pragma warning(pop)
#pragma warning(disable : 4505)  // stb_image functions this file does not call
#endif

namespace fs = std::filesystem;

namespace usd_pbrt {

namespace {

bool HasExtension(const std::string& path, const char* extension) {
  const std::string e(extension);
  if (path.size() < e.size()) return false;
  for (size_t i = 0; i < e.size(); ++i)
    if (std::tolower(static_cast<unsigned char>(path[path.size() - e.size() + i])) != e[i])
      return false;
  return true;
}

// One of the colour spaces pbrt-v4 knows, by chromaticities (x, y of red, green, blue, white).
struct NamedSpace {
  const char* name;
  double c[8];
};
const NamedSpace kSpaces[] = {
    {"aces2065-1", {0.7347, 0.2653, 0.0, 1.0, 0.0001, -0.077, 0.32168, 0.33767}},
    {"dci-p3", {0.68, 0.32, 0.265, 0.690, 0.15, 0.06, 0.3127, 0.3290}},
    {"rec2020", {0.708, 0.292, 0.170, 0.797, 0.131, 0.046, 0.3127, 0.3290}},
    {"srgb", {0.64, 0.33, 0.3, 0.6, 0.15, 0.06, 0.3127, 0.3290}},
};

// pbrt's RGBColorSpace::Lookup: a relative tolerance of 1e-3 per coordinate.
const NamedSpace* LookupSpace(const float* c) {
  for (const NamedSpace& s : kSpaces) {
    bool match = true;
    for (int i = 0; i < 8; ++i) {
      const double a = c[i], b = s.c[i];
      if (!(a == b || std::abs((a - b) / b) < 1e-3)) match = false;
    }
    if (match) return &s;
  }
  return nullptr;
}

using Mat3 = std::array<double, 9>;

Mat3 Multiply(const Mat3& a, const Mat3& b) {
  Mat3 r{};
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j)
      for (int k = 0; k < 3; ++k) r[i * 3 + j] += a[i * 3 + k] * b[k * 3 + j];
  return r;
}

Mat3 Invert(const Mat3& m) {
  const double a = m[0], b = m[1], c = m[2], d = m[3], e = m[4], f = m[5], g = m[6], h = m[7],
               i = m[8];
  const double det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
  return {(e * i - f * h) / det, (c * h - b * i) / det, (b * f - c * e) / det,
          (f * g - d * i) / det, (a * i - c * g) / det, (c * d - a * f) / det,
          (d * h - e * g) / det, (b * g - a * h) / det, (a * e - b * d) / det};
}

// pbrt's RGBColorSpace::XYZFromRGB: the primaries scaled so that RGB (1, 1, 1) is the white point.
Mat3 XyzFromRgb(const double* c) {
  auto xyz = [](double x, double y, std::array<double, 3>* out) {
    *out = {x / y, 1.0, (1.0 - x - y) / y};
  };
  std::array<double, 3> r, g, b, w;
  xyz(c[0], c[1], &r);
  xyz(c[2], c[3], &g);
  xyz(c[4], c[5], &b);
  xyz(c[6], c[7], &w);
  const Mat3 primaries = {r[0], g[0], b[0], r[1], g[1], b[1], r[2], g[2], b[2]};
  const Mat3 inv = Invert(primaries);
  double s[3];
  for (int i = 0; i < 3; ++i) s[i] = inv[i * 3] * w[0] + inv[i * 3 + 1] * w[1] + inv[i * 3 + 2] * w[2];
  return {r[0] * s[0], g[0] * s[1], b[0] * s[2], r[1] * s[0], g[1] * s[1], b[1] * s[2],
          r[2] * s[0], g[2] * s[1], b[2] * s[2]};
}

// Where an OpenEXR channel goes in an RGBA pixel, as OpenUSD's Hio reads it
// (its OpenEXR plugin): by the name after the last dot, one letter compared
// without case to the first letter of red, green, blue, alpha or y, or the
// whole name to that word.
bool IsComponent(const std::string& channel, const char* component) {
  const size_t dot = channel.rfind('.');
  const std::string name = dot == std::string::npos ? channel : channel.substr(dot + 1);
  auto lower = [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); };
  if (name.size() == 1) return lower(name[0]) == lower(component[0]);
  const std::string word(component);
  if (name.size() != word.size()) return false;
  for (size_t i = 0; i < name.size(); ++i)
    if (lower(name[i]) != lower(word[i])) return false;
  return true;
}

bool ReadExr(const std::string& path, FloatImage* image, std::string* error) {
  std::string bytes;
  if (!usd_scene_import::ReadLocalFile(path, kMaxEnvironmentSourceBytes, &bytes, error)) return false;
  usd_scene_import::ExrLimits limits;
  limits.max_side = kMaxEnvironmentSide;
  usd_scene_import::ExrImage exr;
  std::string why;
  if (!usd_scene_import::ReadExr(bytes, limits, &exr, &why)) {
    *error = "the .exr image cannot be read: " + why;
    return false;
  }
  bytes.clear();
  bytes.shrink_to_fit();

  // pbrt-v4 takes the colour space of an EXR from its chromaticities attribute (aces2065-1,
  // dci-p3, rec2020 or srgb; anything else is read as sRGB). It renders the pixels as an
  // illuminant of that space and the film turns the result into Rec. 709 without adapting the
  // white point, which for a map is the RGB-to-XYZ matrix of the source space followed by
  // XYZ-to-Rec. 709. Reading the values as they are would take an AP0 map for Rec. 709.
  std::string conversion_note;
  Mat3 to_rec709{};
  bool convert = false;
  if (exr.header.has_chromaticities) {
    const NamedSpace* space = LookupSpace(exr.header.chromaticities);
    if (!space) {
      conversion_note = "the EXR chromaticities match no colour space pbrt knows; read as sRGB, as pbrt does";
    } else if (std::string(space->name) != "srgb") {
      to_rec709 = Multiply(Invert(XyzFromRgb(kSpaces[3].c)), XyzFromRgb(space->c));
      convert = true;
      conversion_note = std::string("the EXR is tagged ") + space->name +
                        " and was converted to linear Rec. 709 without chromatic adaptation, as pbrt does";
    }
  }

  // The channels as Hio places them, in the file's order: red (or, while red is free, y) in the
  // first slot, then green, blue and alpha; a later channel of the same slot replaces an earlier
  // one. A missing green is the red channel and a missing blue the green, else the red, else zero
  // (a luminance map reads as grey); a missing red is zero. Alpha is dropped: pbrt ignores it for
  // environment maps.
  int slot[4] = {-1, -1, -1, -1};
  const std::vector<usd_scene_import::ExrChannel>& channels = exr.header.channels;
  for (size_t c = 0; c < channels.size(); ++c) {
    const std::string& name = channels[c].name;
    const int index = static_cast<int>(c);
    if (IsComponent(name, "red") || (slot[0] == -1 && IsComponent(name, "y")))
      slot[0] = index;
    else if (IsComponent(name, "green"))
      slot[1] = index;
    else if (IsComponent(name, "blue"))
      slot[2] = index;
    else if (IsComponent(name, "alpha"))
      slot[3] = index;
  }
  for (int i = 0; i < 3; ++i)
    if (slot[i] >= 0 && channels[static_cast<size_t>(slot[i])].type == usd_scene_import::ExrPixelType::kUint) {
      *error = "the .exr image has a colour channel of unsigned integers";
      return false;
    }
  const int source[3] = {slot[0], slot[1] >= 0 ? slot[1] : slot[0],
                         slot[2] >= 0 ? slot[2] : (slot[1] >= 0 ? slot[1] : slot[0])};
  const int w = exr.header.width, h = exr.header.height;
  const size_t pixels = static_cast<size_t>(w) * static_cast<size_t>(h);
  std::vector<float> data(pixels * 3, 0.0f);
  for (int c = 0; c < 3; ++c) {
    if (source[c] < 0) continue;
    const std::vector<float>& plane = exr.planes[static_cast<size_t>(source[c])];
    for (size_t p = 0; p < pixels; ++p) data[p * 3 + static_cast<size_t>(c)] = plane[p];
  }
  exr.planes.clear();
  for (float v : data)
    if (!std::isfinite(v)) {
      *error = "the .exr image has a sample that is not a finite number";
      return false;
    }
  if (convert) {
    // pbrt clamps the source values to zero before it builds the spectrum; the result is kept
    // non-negative because the environment map is stored as RGBE.
    for (size_t p = 0; p + 2 < data.size(); p += 3) {
      const double v[3] = {std::max(0.0f, data[p]), std::max(0.0f, data[p + 1]),
                           std::max(0.0f, data[p + 2])};
      for (int i = 0; i < 3; ++i)
        data[p + i] = static_cast<float>(std::max(
            0.0, to_rec709[i * 3] * v[0] + to_rec709[i * 3 + 1] * v[1] + to_rec709[i * 3 + 2] * v[2]));
    }
  }
  image->width = w;
  image->height = h;
  image->rgb = std::move(data);
  *error = conversion_note;  // not a failure: a note for the caller
  return true;
}

}  // namespace

std::string ExrColorSpaceNote(const std::string& path) {
  if (!HasExtension(path, ".exr") || !usd_scene_import::NetworkPathRefusal(path).empty() ||
      !usd_scene_import::LocalFileRefusal(path).empty())
    return "";
  usd_scene_import::ExrHeader header;
  std::string error;
  if (!usd_scene_import::ReadExrHeaderFile(path, size_t(1) << 20, &header, &error) ||
      !header.has_chromaticities)
    return "";
  const NamedSpace* space = LookupSpace(header.chromaticities);
  if (space && std::string(space->name) == "srgb") return "";
  return space ? space->name : "unknown";
}

bool ReadEnvironmentImageFile(const std::string& path, FloatImage* image, std::string* error) {
  const bool pfm = HasExtension(path, ".pfm");
  const bool exr = HasExtension(path, ".exr");
  if (!pfm && !exr) {
    *error = "only .pfm and .exr environment images are read";
    return false;
  }
  std::string why = usd_scene_import::NetworkPathRefusal(path);
  if (why.empty()) why = usd_scene_import::LocalFileRefusal(path);
  if (!why.empty()) {
    *error = "the environment image is not read: " + why;
    return false;
  }
  std::error_code ec;
  if (!fs::is_regular_file(fs::u8path(path), ec)) {
    *error = "the environment image does not exist";
    return false;
  }
  if (pfm) {
    std::string bytes;
    if (!usd_scene_import::ReadLocalFile(path, kMaxEnvironmentSourceBytes, &bytes, error))
      return false;
    return usd_scene_import::ReadPfm(bytes, kMaxEnvironmentSide,
                                     size_t(kMaxEnvironmentSide) * kMaxEnvironmentSide, image,
                                     error);
  }
  const std::uintmax_t size = fs::file_size(fs::u8path(path), ec);
  if (ec || size > kMaxEnvironmentSourceBytes) {
    *error = "the .exr image is larger than the size limit";
    return false;
  }
  return ReadExr(path, image, error);
}

bool PngHasAlpha(const std::string& path) {
  if (!HasExtension(path, ".png") || !usd_scene_import::NetworkPathRefusal(path).empty() ||
      !usd_scene_import::LocalFileRefusal(path).empty())
    return false;
  std::error_code ec;
  if (!fs::is_regular_file(fs::u8path(path), ec) ||
      fs::file_size(fs::u8path(path), ec) > kMaxEnvironmentSourceBytes || ec)
    return false;
  std::string bytes, error;
  if (!usd_scene_import::ReadLocalFile(path, kMaxEnvironmentSourceBytes, &bytes, &error)) return false;
  const auto* data = reinterpret_cast<const stbi_uc*>(bytes.data());
  const int length = static_cast<int>(bytes.size());
  // Four channels as stb_image counts them: RGBA, or RGB or a palette with a tRNS chunk. A grey
  // image with alpha has two and gives false, as in OpenUSD's Hio, which also reads PNG files
  // with stb_image.
  int w = 0, h = 0, components = 0;
  if (!stbi_info_from_memory(data, length, &w, &h, &components) || components != 4) return false;
  if (w < 1 || h < 1 || w > kMaxEnvironmentSide || h > kMaxEnvironmentSide) return false;
  const size_t pixels = static_cast<size_t>(w) * static_cast<size_t>(h);
  bool translucent = false;
  if (stbi_is_16_bit_from_memory(data, length)) {
    // Only the high byte counts, as in Hio, which reads 16-bit files as 8 bits: an alpha of
    // 0xff00 or more is opaque.
    stbi_us* rgba = stbi_load_16_from_memory(data, length, &w, &h, &components, 4);
    if (!rgba) return false;
    for (size_t p = 0; p < pixels && !translucent; ++p) translucent = (rgba[p * 4 + 3] >> 8) != 0xff;
    stbi_image_free(rgba);
  } else {
    stbi_uc* rgba = stbi_load_from_memory(data, length, &w, &h, &components, 4);
    if (!rgba) return false;
    for (size_t p = 0; p < pixels && !translucent; ++p) translucent = rgba[p * 4 + 3] != 0xff;
    stbi_image_free(rgba);
  }
  return translucent;
}

}  // namespace usd_pbrt
