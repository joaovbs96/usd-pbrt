// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// pbrt-v4 scene files to a SceneDescription. No OpenUSD here.

#ifndef USD_PBRT_PARSER_H
#define USD_PBRT_PARSER_H

#include <string>
#include <string_view>
#include <vector>

#include "pbrt/paths.h"
#include "pbrt/scene.h"
#include "usd_scene_import/io/problems.h"

namespace usd_pbrt {

struct ParseOptions {
  // Opens the files named by Include and Import. Empty: those directives are
  // recorded and reported as not followed.
  FileReader reader;
  // Directory of the root scene file (relative names are also tried there).
  std::string root_dir;
  // The directory the root bytes came from, for the shapes that name files.
  std::string base_dir;
  // The root file itself, so that an Include of it is a cycle (empty: unknown).
  std::string root_file;
};

// Reads a pbrt scene held in `bytes`: the directive stream with its graphics
// state (transforms, attributes, named coordinate systems, object instancing)
// becomes shapes, objects, instances, the camera, the film and the lights.
// Include and Import files are read through `options.reader`, relative to the
// including file, with a cycle and a depth guard.
//
// Directives and parameters the reader does not use are recorded in
// `scene->dropped` with a warning. Returns false with an error in `problems`
// for a tokenizer error, a malformed directive, an Include without a file
// name or a root file with no WorldBegin. Messages carry line numbers and
// never quote the file's content.
bool ParsePbrtScene(std::string_view bytes, const ParseOptions& options, SceneDescription* scene,
                    usd_scene_import::Problems* problems);

// The same without file access.
bool ParsePbrtScene(std::string_view bytes, SceneDescription* scene,
                    usd_scene_import::Problems* problems);

// The numbers of a pbrt spectrum file (`"spectrum name" "file.spd"`), as
// pbrt-v4 reads them: numbers separated by white space, `#` starts a comment
// that runs to the end of the line, and the numbers are (wavelength in nm,
// value) pairs with strictly increasing wavelengths. False, with `pairs`
// cleared, for any other character, an odd count, no numbers or wavelengths
// that do not increase.
bool ParseSpectrumFile(std::string_view bytes, std::vector<double>* pairs);

// True for the names of pbrt-v4's built-in spectra (glass-*, metal-*-eta and
// -k, stdillum-*, illum-acesD60 and the camera sensor curves). A spectrum
// string that is not one of them names a file.
bool IsPbrtNamedSpectrum(const std::string& name);

}  // namespace usd_pbrt

#endif  // USD_PBRT_PARSER_H
