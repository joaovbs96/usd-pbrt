// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0

#include "pbrt/paths.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <system_error>

namespace usd_pbrt {

bool IsAbsolutePath(const std::string& path) {
  if (path.empty()) return false;
  if (path[0] == '/' || path[0] == '\\') return true;
  return path.size() >= 3 && std::isalpha(static_cast<unsigned char>(path[0])) &&
         path[1] == ':' && (path[2] == '/' || path[2] == '\\');
}

std::string DirectoryOf(const std::string& path) {
  const size_t slash = path.find_last_of("/\\");
  return slash == std::string::npos ? std::string() : path.substr(0, slash);
}

std::vector<std::string> CandidatePaths(const std::string& base_dir, const std::string& root_dir,
                                        const std::string& ref) {
  std::vector<std::string> out;
  if (ref.empty()) return out;
  if (IsAbsolutePath(ref)) {
    out.push_back(ref);
    return out;
  }
  auto join = [&](const std::string& dir) { return dir.empty() ? ref : dir + "/" + ref; };
  // pbrt resolves a relative name against the folder of the scene file it was
  // given; the folder of the including file is a fallback.
  out.push_back(join(root_dir));
  if (root_dir != base_dir) out.push_back(join(base_dir));
  return out;
}

std::string PathKey(const std::string& path) {
  std::error_code ec;
  std::filesystem::path p = std::filesystem::weakly_canonical(std::filesystem::path(path), ec);
  if (ec) p = std::filesystem::path(path).lexically_normal();
  std::string key = p.generic_string();
#ifdef _WIN32
  std::transform(key.begin(), key.end(), key.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
#endif
  return key;
}

std::string FileStem(const std::string& path) {
  const size_t slash = path.find_last_of("/\\");
  std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
  auto ends_with = [&](const char* suffix) {
    const std::string s(suffix);
    if (name.size() < s.size()) return false;
    for (size_t i = 0; i < s.size(); ++i)
      if (std::tolower(static_cast<unsigned char>(name[name.size() - s.size() + i])) != s[i])
        return false;
    return true;
  };
  if (ends_with(".gz")) name.resize(name.size() - 3);
  const size_t dot = name.find_last_of('.');
  if (dot != std::string::npos && dot > 0) name.resize(dot);
  return name;
}

}  // namespace usd_pbrt
