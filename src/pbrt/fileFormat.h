// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// SdfFileFormat plugin that reads pbrt-v4 scenes into USD layer data.
// Import only: pbrt files are never written.

#ifndef USD_PBRT_FILE_FORMAT_H
#define USD_PBRT_FILE_FORMAT_H

#include <iosfwd>
#include <string>

#include <pxr/base/tf/staticTokens.h>
#include <pxr/pxr.h>
#include <pxr/usd/sdf/fileFormat.h>

PXR_NAMESPACE_OPEN_SCOPE

// Target is "usd": UsdStage opens every layer, and Pcp every reference and
// payload, with ":SDF_FORMAT_ARGS:target=usd", and Sdf only finds a format
// whose target matches.
// clang-format off
#define USD_PBRT_FILE_FORMAT_TOKENS \
    ((Id, "pbrt"))                  \
    ((Version, "0.1"))                 \
    ((Target, "usd"))                  \
    ((Extension, "pbrt"))
// clang-format on

TF_DECLARE_PUBLIC_TOKENS(UsdPbrtFileFormatTokens, USD_PBRT_FILE_FORMAT_TOKENS);

TF_DECLARE_WEAK_AND_REF_PTRS(UsdPbrtFileFormat);

class UsdPbrtFileFormat : public SdfFileFormat {
 public:
  // True for files with the .pbrt extension. OpenUSD chooses the format from
  // the extension alone, so this does not decide what is opened; the checks
  // are in Read.
  bool CanRead(const std::string& file) const override;

  // Parses the whole file, authors the scene into a stage and transfers it
  // into `layer`. A file with no WorldBegin directive fails with an error
  // message.
  bool Read(SdfLayer* layer, const std::string& resolvedPath, bool metadataOnly) const override;
  bool ReadFromString(SdfLayer* layer, const std::string& str) const override;

  // Text output through the usda format (usdcat, ExportToString).
  bool WriteToString(const SdfLayer& layer, std::string* str,
                     const std::string& comment = std::string()) const override;
  bool WriteToStream(const SdfSpecHandle& spec, std::ostream& out, size_t indent) const override;

  // Writing pbrt-v4 scenes is not supported: posts an error and returns false.
  bool WriteToFile(const SdfLayer& layer, const std::string& filePath,
                   const std::string& comment = std::string(),
                   const FileFormatArguments& args = FileFormatArguments()) const override;

 protected:
  SDF_FILE_FORMAT_FACTORY_ACCESS;

  UsdPbrtFileFormat();
  ~UsdPbrtFileFormat() override;

 private:
  bool ReadText(SdfLayer* layer, const std::string& text, const std::string& source) const;
};

PXR_NAMESPACE_CLOSE_SCOPE

#endif  // USD_PBRT_FILE_FORMAT_H
