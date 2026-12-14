// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// Package resolver for the .pbrt extension. The scene is the "package" and the
// lat-long environment images its "packaged files": an asset path
// `scene.pbrt[maps/sky.pfm.latlong.hdr]` resolves to itself when the source image exists
// next to the scene, and opens as the Radiance image made from it. Every
// consumer that opens textures through USD's asset system (Hio, hence Storm)
// reads it; nothing is written to disk.
//
// Ar calls these functions from any thread.

#include <memory>
#include <string>

#include <pxr/base/tf/diagnostic.h>
#include <pxr/pxr.h>
#include <pxr/usd/ar/definePackageResolver.h>
#include <pxr/usd/ar/packageResolver.h>

#include "pbrt/environment.h"
#include "pbrt/environmentReader.h"
#include "usd_scene_import/usd/memory_asset.h"

PXR_NAMESPACE_OPEN_SCOPE

class UsdPbrtPackageResolver final : public ArPackageResolver {
 public:
  UsdPbrtPackageResolver() = default;

  // The packaged path itself when it has the exact form and its source is a
  // regular local file below the scene's folder; otherwise "".
  std::string Resolve(const std::string& resolvedPackagePath,
                      const std::string& packagedPath) override {
    usd_pbrt::EnvironmentRequest request;
    std::string error, source;
    if (!usd_pbrt::ParseEnvironmentPackagedPath(packagedPath, &request, &error) ||
        !usd_pbrt::LocateEnvironmentSource(resolvedPackagePath, request, &source, &error))
      return std::string();
    return packagedPath;
  }

  std::shared_ptr<ArAsset> OpenAsset(const std::string& resolvedPackagePath,
                                     const std::string& resolvedPackagedPath) override {
    std::shared_ptr<const std::string> bytes;
    std::string error;
    bool fresh = false;
    if (!usd_pbrt::OpenEnvironmentHdr(resolvedPackagePath, resolvedPackagedPath,
                                      usd_pbrt::ReadEnvironmentImageFile, &bytes, &error,
                                      &fresh)) {
      // Once per source state: the cache remembers failures.
      if (fresh) TF_WARN("pbrt environment image: %s", error.c_str());
      return nullptr;
    }
    return usd_scene_import::MakeMemoryAsset(std::move(bytes));
  }

  // Nothing in these functions is cached per scope.
  void BeginCacheScope(VtValue*) override {}
  void EndCacheScope(VtValue*) override {}
};

AR_DEFINE_PACKAGE_RESOLVER(UsdPbrtPackageResolver, ArPackageResolver);

PXR_NAMESPACE_CLOSE_SCOPE
