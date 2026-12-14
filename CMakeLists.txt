# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20)

# A user-wide `vcpkg integrate install` adds vcpkg's MSBuild integration to every
# Visual Studio project unless the project opts out: include paths and a
# post-build step that copies vcpkg DLLs next to each target through PowerShell
# (applocal.ps1). The plugin takes its dependencies from the OpenUSD install, so
# neither is wanted, and the step depends on which PowerShell the machine has.
if(CMAKE_GENERATOR MATCHES "^Visual Studio")
  list(APPEND CMAKE_VS_GLOBALS "VcpkgEnabled=false")
endif()

project(usd_pbrt VERSION 1.0.0 LANGUAGES CXX)

# OpenUSD file format plugin that reads pbrt-v4 scenes. Built on
# usd-scene-import-core (git submodule in external/core).

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

option(BUILD_TESTING "Build the tests" ON)

if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/external/core/CMakeLists.txt")
  message(FATAL_ERROR "external/core is empty: run `git submodule update --init` "
                      "(usd-scene-import-core is a git submodule).")
endif()

if(MSVC)
  add_compile_options(/W4 /permissive- /utf-8 /Zc:__cplusplus)
  add_compile_definitions(NOMINMAX _USE_MATH_DEFINES _CRT_SECURE_NO_WARNINGS)
else()
  add_compile_options(-Wall -Wextra)
endif()

# The core: io (no OpenUSD) and usd libraries, CMake helpers. It finds OpenUSD
# and stops with a clear message when OpenUSD has no MaterialX.
add_subdirectory(external/core)

# The tests need the folder of zlib's shared library on PATH when the core was
# built with it; ask again here because find results are directory scoped.
find_package(ZLIB QUIET)

# Tokenizer, parser and scene description: no OpenUSD.
add_library(usd_pbrt_parser STATIC
  src/pbrt/tokenizer.cpp
  src/pbrt/parser.cpp
  src/pbrt/scene.cpp
  src/pbrt/paths.cpp
  src/pbrt/geometry.cpp
  src/pbrt/lights.cpp
  src/pbrt/environment.cpp
  src/pbrt/materials.cpp
  src/pbrt/metal_spectra.cpp
  src/pbrt/camera.cpp
  src/pbrt/coated_diffuse.cpp
  src/pbrt/motion.cpp)
target_include_directories(usd_pbrt_parser PUBLIC src)
target_link_libraries(usd_pbrt_parser PUBLIC usd_scene_import_io)

# The plugin library with its plugInfo.json.
# It holds the file format and the package resolver for the same extension (the
# resolver serves the lat-long images of environment lights from memory).
add_library(usdPbrt SHARED
  src/pbrt/author.cpp
  src/pbrt/environmentReader.cpp
  src/pbrt/fileFormat.cpp
  src/pbrt/packageResolver.cpp)
target_include_directories(usdPbrt PRIVATE src)
target_link_libraries(usdPbrt PRIVATE usd_pbrt_parser usd_scene_import_usd usdLux usdRender ar)
# .png alpha is read with the core's vendored stb_image (.exr through the core).
target_link_libraries(usdPbrt PRIVATE usd_scene_import_stb)
usd_scene_import_add_file_format_plugin(usdPbrt
  "${CMAKE_CURRENT_SOURCE_DIR}/src/pbrt/plugInfo.json.in" USD_PBRT_PLUGIN_DIR)

if(BUILD_TESTING)
  enable_testing()
  add_subdirectory(tests)
endif()
