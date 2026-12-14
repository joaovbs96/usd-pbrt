// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// SceneDescription to USD prims.

#ifndef USD_PBRT_AUTHOR_H
#define USD_PBRT_AUTHOR_H

#include <functional>
#include <string>

#include <pxr/pxr.h>
#include <pxr/usd/usd/stage.h>

#include "pbrt/environment.h"
#include "pbrt/geometry.h"
#include "pbrt/scene.h"
#include "usd_scene_import/io/problems.h"

namespace usd_pbrt {

struct AuthorOptions {
  // Put pbrt's left-handed to USD's right-handed conversion (a Z mirror) on
  // /Scene. Off: the scene is authored as written and a left-handed camera
  // frame is flipped instead, which mirrors the image.
  bool convert_coordinates = true;
  GeometryOptions geometry;
  // True when a texture file exists (empty: texture names are kept as written
  // and not checked).
  std::function<bool(const std::string& path)> texture_exists;
  // The image of an `infinite` light becomes a lat-long image served from
  // memory under the name `<scene_file>[<source>.latlong.hdr]`
  // (environment.h); off, or without a scene file name, it is a uniform dome of
  // the image's mean. `image_reader` reads the .pfm and .exr sources.
  bool image_environment = false;
  // The scene file's full path, like the paths of the textures: a stage exported to another folder
  // keeps its dome.
  std::string scene_file;
  ImageReader image_reader;
  // True when a .png has an alpha channel that is not 1 everywhere (empty: none has).
  std::function<bool(const std::string& path)> image_has_alpha;
  // The non-Rec. 709 colour space an .exr texture file declares (empty: none or unknown).
  std::function<std::string(const std::string& path)> image_exr_space;
};

// Authors the scene into an empty in-memory stage.
//
//   /Scene                    default prim; carries the handedness conversion
//   /Scene/Shapes/<name>      shapes (meshes, spheres, curves) and object instances
//   /Scene/Prototypes/<name>  one Xform per ObjectBegin, invisible in place
//   /Scene/Cameras/Camera     the perspective camera
//   /Scene/Materials/<name>   one MaterialX open_pbr_surface material per distinct pbrt
//                             material (named ones by their name), with the emission of
//                             an area light and the alpha of a shape folded in
//   /Scene/Lights/<Type>[_n]  Point, Spot, Distant and Dome lights, in file order; the dome of
//                             an image light has the image as an in-memory asset
//   /Scene/Render             UsdRenderSettings with the film resolution
//
// Warnings about what was dropped are appended to `problems` and kept in the
// layer metadata (customLayerData["pbrt"]).
void AuthorScene(const SceneDescription& scene, const AuthorOptions& options,
                 const PXR_NS::UsdStageRefPtr& stage, usd_scene_import::Problems* problems);

}  // namespace usd_pbrt

#endif  // USD_PBRT_AUTHOR_H
