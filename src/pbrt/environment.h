// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// Image environment lights as lat-long images served from memory. No OpenUSD
// here.
//
// The dome light of an image `infinite` light names the asset
//
//   <scene>.pbrt[<source>.latlong.hdr]            or
//   <scene>.pbrt[<source>.zflip.latlong.hdr]
//
// where <source> is the image file of the light, a relative path with forward
// slashes below the folder of the scene file, ending in .pfm or .exr. The
// package resolver turns that name into a Radiance .hdr lat-long image made
// from the source (pbrt's equal-area square map resampled), without writing a
// file. `.zflip` says the map is read with its z axis mirrored (see
// ComputeDomeFrame in lights.h).

#ifndef USD_PBRT_ENVIRONMENT_H
#define USD_PBRT_ENVIRONMENT_H

#include <functional>
#include <memory>
#include <string>

#include "usd_scene_import/io/byte_cache.h"
#include "usd_scene_import/io/float_image.h"

namespace usd_pbrt {

using usd_scene_import::FloatImage;

// Reads an image file as float RGB, top row first. The plugin's reader opens
// local regular files only, in the formats it supports.
using ImageReader =
    std::function<bool(const std::string& path, FloatImage* image, std::string* error)>;

// Limits. A source above any of them is not used (the dome is uniform).
constexpr int kMaxEnvironmentSide = 4096;                    // pixels per side of the source
constexpr size_t kMaxEnvironmentSourceBytes = size_t(256) << 20;
constexpr size_t kMaxEnvironmentHdrBytes = size_t(48) << 20; // largest image served
constexpr size_t kEnvironmentCacheBytes = size_t(256) << 20; // all cached images together
constexpr size_t kEnvironmentCacheEntries = 8;

// What a packaged path stands for.
struct EnvironmentRequest {
  std::string source;  // relative path of the source image, forward slashes
  bool flip_z = false;
};

// The packaged part of the asset path for `request`.
std::string EnvironmentPackagedPath(const EnvironmentRequest& request);

// Parses a packaged path. The form is exactly <source>[.zflip].latlong.hdr with
// a source that passes IsSafeEnvironmentSource. False and `error` otherwise.
bool ParseEnvironmentPackagedPath(const std::string& packaged, EnvironmentRequest* request,
                                  std::string* error);

// True for a relative path of plain segments: forward slashes only, no empty or
// "." segment, ".." only as leading segments, no drive, scheme, bracket, control character or
// backslash, no segment that ends in a dot or a space, and ending in .pfm or
// .exr (any case).
bool IsSafeEnvironmentSource(const std::string& source, std::string* why = nullptr);

// The path of `candidate` relative to `root_dir` (it may climb out of the
// folder), with forward slashes and as IsSafeEnvironmentSource accepts it. False
// for a file with no relative path (another drive) or a name that is not
// accepted.
bool EnvironmentSourceRelativeToRoot(const std::string& root_dir, const std::string& candidate,
                                std::string* source);

// The source file of `request` for a scene in `scene_file` (an absolute path):
// the scene's folder joined with the source. False and `error` when the file is
// a network or device path, not a regular file or missing. This is all
// that resolving the path checks.
bool LocateEnvironmentSource(const std::string& scene_file, const EnvironmentRequest& request,
                             std::string* source_path, std::string* error);

// The lat-long .hdr bytes for a packaged path, from the process cache (keyed by
// source path, size, modification time, flip and width) or made now. False and
// `error` when the path is not valid, the source cannot be read, is not square
// or is above a limit. Nothing is written to disk.
// `computed` (optional) tells whether this call made the image (or the failure)
// rather than found it in the cache.
bool OpenEnvironmentHdr(const std::string& scene_file, const std::string& packaged,
                        const ImageReader& reader, std::shared_ptr<const std::string>* bytes,
                        std::string* error, bool* computed = nullptr);

// The same without the cache, from an already located source.
bool BuildEnvironmentHdr(const std::string& source_path, bool flip_z, const ImageReader& reader,
                         std::string* bytes, std::string* error);

// The process-wide cache of generated images (for tests).
usd_scene_import::BoundedByteCache& EnvironmentCache();

}  // namespace usd_pbrt

#endif  // USD_PBRT_ENVIRONMENT_H
