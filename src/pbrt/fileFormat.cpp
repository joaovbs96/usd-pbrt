// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0

#include "pbrt/fileFormat.h"

#include <filesystem>
#include <ostream>
#include <system_error>

#include <pxr/base/tf/diagnostic.h>
#include <pxr/base/tf/pathUtils.h>
#include <pxr/base/tf/registryManager.h>
#include <pxr/base/tf/stringUtils.h>
#include <pxr/base/tf/type.h>
#include <pxr/usd/usd/stage.h>

#include "pbrt/author.h"
#include "pbrt/environmentReader.h"
#include "pbrt/paths.h"
#include "pbrt/parser.h"
#include "pbrt/scene.h"
#include "usd_scene_import/io/file_read.h"
#include "usd_scene_import/io/problems.h"
#include "usd_scene_import/usd/format_support.h"

PXR_NAMESPACE_OPEN_SCOPE

TF_DEFINE_PUBLIC_TOKENS(UsdPbrtFileFormatTokens, USD_PBRT_FILE_FORMAT_TOKENS);

TF_REGISTRY_FUNCTION(TfType) { SDF_DEFINE_FILE_FORMAT(UsdPbrtFileFormat, SdfFileFormat); }

UsdPbrtFileFormat::UsdPbrtFileFormat()
    : SdfFileFormat(UsdPbrtFileFormatTokens->Id, UsdPbrtFileFormatTokens->Version,
                    UsdPbrtFileFormatTokens->Target,
                    UsdPbrtFileFormatTokens->Extension.GetString()) {}

UsdPbrtFileFormat::~UsdPbrtFileFormat() = default;

bool UsdPbrtFileFormat::CanRead(const std::string& file) const {
  return TfStringToLower(TfGetExtension(file)) == UsdPbrtFileFormatTokens->Extension.GetString();
}

bool UsdPbrtFileFormat::Read(SdfLayer* layer, const std::string& resolvedPath,
                                bool /*metadataOnly*/) const {
  std::string bytes, error;
  if (!usd_scene_import::OpenAssetBytes(resolvedPath, usd_scene_import::kMaxSourceBytes, &bytes,
                                        &error)) {
    TF_RUNTIME_ERROR("%s", error.c_str());
    return false;
  }
  return ReadText(layer, bytes, resolvedPath);
}

bool UsdPbrtFileFormat::ReadFromString(SdfLayer* layer, const std::string& str) const {
  return ReadText(layer, str, "<string>");
}

namespace {

// The file format arguments the plugin understands. They only switch how the
// scene is converted; none of them names a file or widens what is read.
//   convertCoordinates = 1 (default) | 0   handedness conversion on /Scene
//   environmentMap = image (default) | uniform
//                                          the dome of an image infinite light has
//                                          the image (served from memory by the
//                                          package resolver) or is uniform
bool ConvertCoordinatesArgument(const SdfFileFormat::FileFormatArguments& args,
                                const std::string& source) {
  auto it = args.find("convertCoordinates");
  if (it == args.end()) return true;
  const std::string value = TfStringToLower(it->second);
  if (value == "1" || value == "true") return true;
  if (value == "0" || value == "false") return false;
  TF_WARN("%s: the file format argument convertCoordinates must be 0 or 1; using 1",
          source.c_str());
  return true;
}

// environmentMap: false (and `error`) for a value other than image or uniform.
bool EnvironmentMapArgument(const SdfFileFormat::FileFormatArguments& args, bool* image,
                            std::string* error) {
  *image = true;
  auto it = args.find("environmentMap");
  if (it == args.end()) return true;
  const std::string value = TfStringToLower(it->second);
  if (value == "image") return true;
  if (value == "uniform") {
    *image = false;
    return true;
  }
  *error = "the file format argument environmentMap must be image or uniform";
  return false;
}

// A texture file must be a local regular file, like every file the scene names.
bool LocalFileExists(const std::string& path) {
  if (!usd_scene_import::NetworkPathRefusal(path).empty()) return false;
  std::error_code ec;
  return std::filesystem::is_regular_file(std::filesystem::path(path), ec);
}

bool ReadLocalBytes(const std::string& path, std::string* bytes, std::string* error) {
  return usd_scene_import::ReadLocalFile(path, usd_scene_import::kMaxSourceBytes, bytes, error);
}

}  // namespace

bool UsdPbrtFileFormat::ReadText(SdfLayer* layer, const std::string& text,
                                    const std::string& source) const {
  // invalidValues is checked first: an unknown value is an error and the
  // layer does not open.
  usd_scene_import::ErrorPolicy policy = usd_scene_import::ErrorPolicy::kDrop;
  std::string argument_error;
  if (!usd_scene_import::ErrorPolicyFromArguments(layer->GetFileFormatArguments(), &policy,
                                                  &argument_error)) {
    TF_RUNTIME_ERROR("%s: %s", source.c_str(), argument_error.c_str());
    return false;
  }
  bool image_environment = true;
  if (!EnvironmentMapArgument(layer->GetFileFormatArguments(), &image_environment,
                              &argument_error)) {
    TF_RUNTIME_ERROR("%s: %s", source.c_str(), argument_error.c_str());
    return false;
  }
  usd_scene_import::Problems problems;
  usd_pbrt::SceneDescription scene;

  // Files the scene names (Include, Import, plymesh) are read only from the
  // folder of the scene file and the places the file itself names, as local
  // regular files. A scene read from a string has no folder and no file access.
  usd_pbrt::ParseOptions parse;
  usd_pbrt::AuthorOptions author;
  const bool from_file = source != "<string>";
  if (from_file) {
    parse.reader = ReadLocalBytes;
    parse.root_dir = usd_pbrt::DirectoryOf(source);
    parse.base_dir = parse.root_dir;
    parse.root_file = source;
    author.geometry.reader = ReadLocalBytes;
    author.geometry.root_dir = parse.root_dir;
    author.texture_exists = LocalFileExists;
    // The image of an infinite light is served from memory under the scene's
    // own name; a scene read from a string has no such name.
    author.image_environment = image_environment;
    author.scene_file = TfNormPath(source);
    author.image_reader = usd_pbrt::ReadEnvironmentImageFile;
    author.image_has_alpha = usd_pbrt::PngHasAlpha;
    author.image_exr_space = usd_pbrt::ExrColorSpaceNote;
  }
  author.convert_coordinates = ConvertCoordinatesArgument(layer->GetFileFormatArguments(), source);

  const bool ok = usd_pbrt::ParsePbrtScene(text, parse, &scene, &problems);
  if (!ok) {
    usd_scene_import::PostProblems(problems, source);
    return false;
  }
  UsdStageRefPtr stage = usd_scene_import::CreateSceneStage();
  usd_pbrt::AuthorScene(scene, author, stage, &problems);
  // refuse: anything the conversion dropped or could not read refuses the file.
  const bool kept = usd_scene_import::ApplyErrorPolicy(&problems, policy);
  usd_scene_import::PostProblems(problems, source);
  if (!kept) return false;
  return usd_scene_import::TransferStage(stage, layer);
}

bool UsdPbrtFileFormat::WriteToString(const SdfLayer& layer, std::string* str,
                                         const std::string& comment) const {
  return usd_scene_import::WriteLayerAsUsda(layer, str, comment);
}

bool UsdPbrtFileFormat::WriteToStream(const SdfSpecHandle& spec, std::ostream& out,
                                         size_t indent) const {
  return usd_scene_import::WriteSpecAsUsda(spec, out, indent);
}

bool UsdPbrtFileFormat::WriteToFile(const SdfLayer&, const std::string& filePath,
                                       const std::string&, const FileFormatArguments&) const {
  usd_scene_import::PostWriteNotSupported("pbrt-v4 scenes", filePath);
  return false;
}

PXR_NAMESPACE_CLOSE_SCOPE
