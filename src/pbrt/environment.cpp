// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0

#include "pbrt/environment.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <system_error>

#include "pbrt/paths.h"
#include "usd_scene_import/io/equal_area.h"
#include "usd_scene_import/io/file_read.h"
#include "usd_scene_import/io/rgbe.h"

namespace fs = std::filesystem;

namespace usd_pbrt {

namespace {

const char kSuffix[] = ".latlong.hdr";
const char kFlipToken[] = ".zflip";

std::string Lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

bool EndsWith(const std::string& s, const std::string& suffix) {
  return s.size() >= suffix.size() &&
         s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool Fail(std::string* why, const char* text) {
  if (why) *why = text;
  return false;
}

}  // namespace

bool IsSafeEnvironmentSource(const std::string& source, std::string* why) {
  if (source.empty()) return Fail(why, "the image name is empty");
  if (source.size() > 1024) return Fail(why, "the image name is too long");
  for (unsigned char c : source) {
    if (c < 0x20 || c == 0x7f) return Fail(why, "the image name has a control character");
    if (std::string("\\:[]*?\"<>|").find(static_cast<char>(c)) != std::string::npos)
      return Fail(why, "the image name has a character that is not allowed in a relative path");
  }
  if (source[0] == '/') return Fail(why, "the image name is an absolute path");
  // A relative name may climb out of the scene's folder with leading ".."
  // segments, as pbrt's relative file names can; ".." after a named folder and
  // "." are refused, so the name is always in its normal form.
  size_t start = 0;
  bool climbing = true;
  while (start <= source.size()) {
    size_t end = source.find('/', start);
    if (end == std::string::npos) end = source.size();
    const std::string segment = source.substr(start, end - start);
    if (segment.empty()) return Fail(why, "the image name has an empty folder name");
    if (segment == "." || (segment == ".." && !climbing))
      return Fail(why, "the image name has a '.' or a misplaced '..' folder name");
    if (segment != "..") climbing = false;
    if (segment != ".." && (segment.back() == '.' || segment.back() == ' '))
      return Fail(why, "the image name has a name that ends in a dot or a space");
    start = end + 1;
  }
  const std::string lower = Lower(source);
  const size_t slash = lower.find_last_of('/');
  const std::string base = lower.substr(slash == std::string::npos ? 0 : slash + 1);
  if (base == ".pfm" || base == ".exr" || !(EndsWith(base, ".pfm") || EndsWith(base, ".exr")))
    return Fail(why, "the image is not a .pfm or .exr file");
  return true;
}

std::string EnvironmentPackagedPath(const EnvironmentRequest& request) {
  return request.source + (request.flip_z ? kFlipToken : "") + kSuffix;
}

bool ParseEnvironmentPackagedPath(const std::string& packaged, EnvironmentRequest* request,
                                  std::string* error) {
  if (!EndsWith(packaged, kSuffix)) {
    *error = "the packaged path does not end in .latlong.hdr";
    return false;
  }
  std::string rest = packaged.substr(0, packaged.size() - (sizeof(kSuffix) - 1));
  bool flip = false;
  if (EndsWith(rest, kFlipToken)) {
    flip = true;
    rest.resize(rest.size() - (sizeof(kFlipToken) - 1));
  }
  std::string why;
  if (!IsSafeEnvironmentSource(rest, &why)) {
    *error = "the packaged path is not an environment image of the scene: " + why;
    return false;
  }
  request->source = rest;
  request->flip_z = flip;
  return true;
}

bool EnvironmentSourceRelativeToRoot(const std::string& root_dir, const std::string& candidate,
                                std::string* source) {
  // Absolute first: the canonical form of a path that does not exist (yet) may
  // stay relative.
  std::error_code ec;
  const fs::path root =
      fs::weakly_canonical(fs::absolute(fs::u8path(root_dir.empty() ? "." : root_dir), ec), ec);
  if (ec) return false;
  const fs::path file = fs::weakly_canonical(fs::absolute(fs::u8path(candidate), ec), ec);
  if (ec) return false;
  const fs::path rel = file.lexically_relative(root);
  if (rel.empty() || rel.is_absolute()) return false;
  const std::string text = rel.generic_u8string();
  if (!IsSafeEnvironmentSource(text)) return false;
  *source = text;
  return true;
}

bool LocateEnvironmentSource(const std::string& scene_file, const EnvironmentRequest& request,
                             std::string* source_path, std::string* error) {
  const std::string dir = DirectoryOf(scene_file);
  const std::string path = dir.empty() ? request.source : dir + "/" + request.source;
  std::string why = usd_scene_import::NetworkPathRefusal(path);
  if (why.empty()) why = usd_scene_import::LocalFileRefusal(path);
  if (!why.empty()) {
    *error = "the environment image '" + request.source + "' is not read: " + why;
    return false;
  }
  std::error_code ec;
  if (!fs::is_regular_file(fs::u8path(path), ec)) {
    *error = "the environment image '" + request.source + "' does not exist next to the scene";
    return false;
  }
  *source_path = path;
  return true;
}

bool BuildEnvironmentHdr(const std::string& source_path, bool flip_z, const ImageReader& reader,
                         std::string* bytes, std::string* error) {
  FloatImage map;
  std::string read_error;
  if (!reader || !reader(source_path, &map, &read_error)) {
    *error = read_error.empty() ? "the environment image cannot be read" : read_error;
    return false;
  }
  if (map.width != map.height) {
    *error = "the environment image is not square (pbrt's equal-area maps are)";
    return false;
  }
  if (map.width > kMaxEnvironmentSide) {
    *error = "the environment image is larger than the size limit";
    return false;
  }
  FloatImage latlong;
  if (!usd_scene_import::EqualAreaToLatLong(map, usd_scene_import::DefaultLatLongWidth(map.width),
                                            flip_z, &latlong, error))
    return false;
  map = FloatImage();  // free the source before encoding
  std::string hdr = usd_scene_import::EncodeRadianceHdr(latlong);
  if (hdr.size() > kMaxEnvironmentHdrBytes) {
    *error = "the lat-long environment image would be larger than the size limit";
    return false;
  }
  *bytes = std::move(hdr);
  return true;
}

usd_scene_import::BoundedByteCache& EnvironmentCache() {
  // Never destroyed: assets handed out may outlive static destruction.
  static auto* cache =
      new usd_scene_import::BoundedByteCache(kEnvironmentCacheBytes, kEnvironmentCacheEntries);
  return *cache;
}

bool OpenEnvironmentHdr(const std::string& scene_file, const std::string& packaged,
                        const ImageReader& reader, std::shared_ptr<const std::string>* bytes,
                        std::string* error, bool* computed) {
  if (computed) *computed = true;  // a failure before the cache is a fresh one
  EnvironmentRequest request;
  if (!ParseEnvironmentPackagedPath(packaged, &request, error)) return false;
  std::string source;
  if (!LocateEnvironmentSource(scene_file, request, &source, error)) return false;

  std::error_code ec;
  const std::uintmax_t size = fs::file_size(fs::u8path(source), ec);
  if (ec || size > kMaxEnvironmentSourceBytes) {
    *error = ec ? "the environment image cannot be read"
                : "the environment image is larger than the size limit";
    return false;
  }
  const auto mtime = fs::last_write_time(fs::u8path(source), ec);
  if (ec) {
    *error = "the environment image cannot be read";
    return false;
  }
  // The parameters are the flip and the width, which follows from the size of
  // the source; the source is identified by its path, size and time.
  // The tick count goes through long long: its type may be wider (libc++).
  const long long ticks = static_cast<long long>(mtime.time_since_epoch().count());
  const std::string key = PathKey(source) + "|" + std::to_string(size) + "|" +
                          std::to_string(ticks) + "|" + (request.flip_z ? "flip" : "plain") +
                          "|auto|primaries";
  const usd_scene_import::CachedBytes cached = EnvironmentCache().GetOrCreate(
      key,
      [&]() {
        usd_scene_import::CachedBytes value;
        std::string hdr;
        if (BuildEnvironmentHdr(source, request.flip_z, reader, &hdr, &value.error))
          value.bytes = std::make_shared<const std::string>(std::move(hdr));
        return value;
      },
      computed);
  if (!cached.bytes) {
    *error = cached.error;
    return false;
  }
  *bytes = cached.bytes;
  return true;
}

}  // namespace usd_pbrt
