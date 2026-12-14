// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// Helpers shared by the unit tests.

#ifndef USD_PBRT_TESTS_TEST_UTIL_H
#define USD_PBRT_TESTS_TEST_UTIL_H

#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <utility>

#include "pbrt/parser.h"
#include "test_support.h"
#include "usd_scene_import/io/math.h"
#include "usd_scene_import/io/problems.h"

namespace test_util {

using usd_pbrt::Mat4;
using usd_pbrt::ParseOptions;
using usd_pbrt::SceneDescription;
using usd_scene_import::Problems;
using usd_scene_import::Vec3;

inline bool MessageContains(const Problems& problems, const std::string& text) {
  for (const auto& p : problems)
    if (p.message.find(text) != std::string::npos) return true;
  return false;
}

// Parses `text` (which must hold WorldBegin) and returns the scene.
inline SceneDescription ParseOk(const std::string& text, Problems* problems = nullptr,
                                const ParseOptions& options = ParseOptions()) {
  SceneDescription scene;
  Problems local;
  const bool ok = usd_pbrt::ParsePbrtScene(text, options, &scene, problems ? problems : &local);
  CHECK(ok);
  return scene;
}

inline Vec3 Apply(const Mat4& m, Vec3 p) { return usd_scene_import::TransformPoint(m, p); }

inline void CheckPoint(const Vec3& a, const Vec3& b, double eps = 1e-9) {
  CHECK_NEAR(a[0], b[0], eps);
  CHECK_NEAR(a[1], b[1], eps);
  CHECK_NEAR(a[2], b[2], eps);
}

// A reader over an in-memory file set; files are keyed by the path the code
// asks for ("dir/name").
inline usd_pbrt::FileReader MemoryReader(std::map<std::string, std::string> files) {
  auto shared = std::make_shared<std::map<std::string, std::string>>(std::move(files));
  return [shared](const std::string& path, std::string* bytes, std::string* error) {
    auto it = shared->find(std::filesystem::path(path).lexically_normal().generic_string());
    if (it == shared->end()) {
      *error = "missing";
      return false;
    }
    *bytes = it->second;
    return true;
  };
}

inline ParseOptions MemoryFiles(std::map<std::string, std::string> files,
                                std::string root_dir = "") {
  ParseOptions options;
  options.root_dir = root_dir;
  options.base_dir = root_dir;
  options.reader = MemoryReader(std::move(files));
  return options;
}

}  // namespace test_util

#endif  // USD_PBRT_TESTS_TEST_UTIL_H
