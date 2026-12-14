// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// The image reader of the environment lights: .pfm and .exr through the core's
// readers.

#ifndef USD_PBRT_ENVIRONMENT_READER_H
#define USD_PBRT_ENVIRONMENT_READER_H

#include <string>

#include "pbrt/environment.h"

namespace usd_pbrt {

// Reads a local regular file as float RGB (top row first): only .pfm and .exr,
// only below the size limits, and never a network, device or non-regular path.
// The channels of an .exr are placed as OpenUSD's Hio places them: y as grey,
// a missing green or blue from the channel to its left, alpha dropped. The
// error never quotes file bytes. An .exr that carries chromaticities of another
// colour space is converted to Rec. 709 as pbrt-v4 does; on success `error`
// then holds a note about it (empty otherwise).
bool ReadEnvironmentImageFile(const std::string& path, FloatImage* image, std::string* error);

// Whether a local .png has an alpha channel that is not 1 everywhere (in its high byte), below the
// size limits; false when it cannot be read or has no alpha.
bool PngHasAlpha(const std::string& path);

// The colour space an .exr image file declares through its chromaticities, when it is not Rec. 709
// ("aces2065-1", "dci-p3", "rec2020", or "unknown"); empty for Rec. 709, no attribute,
// or a file that is not a local .exr.
std::string ExrColorSpaceNote(const std::string& path);

}  // namespace usd_pbrt

#endif  // USD_PBRT_ENVIRONMENT_READER_H
