// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// File name handling for the files a pbrt scene names. No OpenUSD here.

#ifndef USD_PBRT_PATHS_H
#define USD_PBRT_PATHS_H

#include <functional>
#include <string>
#include <vector>

namespace usd_pbrt {

// Reads a file by path: bytes on success, otherwise false and an error text
// (which must not carry file content). The plugin passes a reader that opens
// local regular files only.
using FileReader =
    std::function<bool(const std::string& path, std::string* bytes, std::string* error)>;

// True for "/x", "\x", "C:/x" and "C:\x".
bool IsAbsolutePath(const std::string& path);

// The directory part of a path (up to the last '/' or '\'), "" when there is
// none.
std::string DirectoryOf(const std::string& path);

// Where a file named `ref` is looked for: next to the root scene file (pbrt
// resolves relative names against the scene file it was given), then next to
// the file that names it. An absolute `ref` is used as it is.
std::vector<std::string> CandidatePaths(const std::string& base_dir, const std::string& root_dir,
                                        const std::string& ref);

// A key that is equal for two spellings of one path (used to find Include
// cycles). Does not read the file.
std::string PathKey(const std::string& path);

// The file name without directory and without its last extension; a trailing
// ".gz" is removed first ("models/a.ply.gz" gives "a").
std::string FileStem(const std::string& path);

}  // namespace usd_pbrt

#endif  // USD_PBRT_PATHS_H
