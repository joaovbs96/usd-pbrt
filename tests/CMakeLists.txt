# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

# --- Tokenizer, parser, shapes and camera unit tests (no OpenUSD) -----------------
foreach(_name parser scene shape camera lights materials coated_diffuse environment motion)
  add_executable(usd_pbrt_${_name}_tests unit/${_name}_tests.cpp)
  target_include_directories(usd_pbrt_${_name}_tests PRIVATE
    "${USD_SCENE_IMPORT_CORE_DIR}/tests" "${CMAKE_CURRENT_SOURCE_DIR}/../src"
    "${CMAKE_CURRENT_SOURCE_DIR}/unit")
  target_link_libraries(usd_pbrt_${_name}_tests PRIVATE usd_pbrt_parser)
  add_test(NAME pbrt_${_name} COMMAND usd_pbrt_${_name}_tests)
  list(APPEND _unit_tests pbrt_${_name})
endforeach()
# The PLY reader reads gzip files through zlib when the build has it, and every
# test links the library that holds it.
if(ZLIB_FOUND)
  usd_scene_import_zlib_runtime_dir(_zlib_dir)
  if(_zlib_dir AND CMAKE_VERSION VERSION_GREATER_EQUAL 3.22)
    set_tests_properties(${_unit_tests} PROPERTIES ENVIRONMENT_MODIFICATION
      "PATH=path_list_prepend:${_zlib_dir}")
  endif()
endif()

if(ZLIB_FOUND)
  set(_have_zlib 1)
else()
  set(_have_zlib 0)
endif()

# --- The environment image as a host reads it (OpenUSD's Hio) ------------------
# Needs an OpenUSD with imaging (the hio library) and CMake 3.22 for the test
# environment.
if(TARGET hio AND NOT CMAKE_VERSION VERSION_LESS 3.22)
  add_executable(usd_pbrt_environment_usd_tests unit/environment_usd_tests.cpp)
  target_include_directories(usd_pbrt_environment_usd_tests PRIVATE
    "${USD_SCENE_IMPORT_CORE_DIR}/tests")
  target_link_libraries(usd_pbrt_environment_usd_tests PRIVATE usd_scene_import_usd hio usdLux)
  if(MSVC)
    target_compile_options(usd_pbrt_environment_usd_tests PRIVATE ${USD_SCENE_IMPORT_PXR_MSVC_QUIET})
  endif()
  usd_scene_import_test_environment(_hio_env PLUGIN_DIRS "${USD_PBRT_PLUGIN_DIR}")
  add_test(NAME pbrt_environment_hio COMMAND usd_pbrt_environment_usd_tests)
  set_tests_properties(pbrt_environment_hio PROPERTIES ENVIRONMENT_MODIFICATION "${_hio_env}")
endif()

# --- The environment image reader on its own (no OpenUSD) -----------------------
# .exr files of one to four channels, alpha among them, half and float, tagged
# colour spaces and undecodable compressions, read as float RGB; .png alpha.
# The reader writes into heap blocks sized from the image, so on Linux the test
# runs with glibc's malloc checker, which aborts on a write past the end of a
# block (not with a sanitizer, which brings its own allocator).
add_executable(usd_pbrt_environment_exr_read_tests
  unit/environment_exr_read_tests.cpp "${CMAKE_CURRENT_SOURCE_DIR}/../src/pbrt/environmentReader.cpp")
target_include_directories(usd_pbrt_environment_exr_read_tests PRIVATE
  "${USD_SCENE_IMPORT_CORE_DIR}/tests" "${CMAKE_CURRENT_SOURCE_DIR}/../src")
target_link_libraries(usd_pbrt_environment_exr_read_tests PRIVATE usd_pbrt_parser usd_scene_import_stb)
target_compile_definitions(usd_pbrt_environment_exr_read_tests PRIVATE
  USD_PBRT_IMAGE_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data/images")
add_test(NAME pbrt_environment_exr_read COMMAND usd_pbrt_environment_exr_read_tests)
set(_exr_read_env "")
if(ZLIB_FOUND)
  usd_scene_import_zlib_runtime_dir(_zlib_dir)
  if(_zlib_dir)
    list(APPEND _exr_read_env "PATH=path_list_prepend:${_zlib_dir}")
  endif()
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_CXX_FLAGS MATCHES "-fsanitize")
  find_library(USD_PBRT_MALLOC_DEBUG_LIBRARY NAMES libc_malloc_debug.so.0)
  if(USD_PBRT_MALLOC_DEBUG_LIBRARY)
    list(APPEND _exr_read_env "LD_PRELOAD=set:${USD_PBRT_MALLOC_DEBUG_LIBRARY}"
                              "MALLOC_CHECK_=set:3")
  endif()
endif()
if(_exr_read_env AND NOT CMAKE_VERSION VERSION_LESS 3.22)
  set_tests_properties(pbrt_environment_exr_read PROPERTIES
    ENVIRONMENT_MODIFICATION "${_exr_read_env}")
endif()

# --- Plugin tests (Python + OpenUSD) -------------------------------------------
# The plugin is loaded from the build tree. Tests run on the OpenUSD the plugin
# was built against.
usd_scene_import_add_python_tests(
  PREFIX pbrt_
  TESTS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/python"
  DATA_DIR "${CMAKE_CURRENT_SOURCE_DIR}/data"
  PLUGIN_DIRS "${USD_PBRT_PLUGIN_DIR}"
  ENVIRONMENT
    "USD_SCENE_IMPORT_TEST_SCENES=set:${USD_SCENE_IMPORT_TEST_SCENES}"
    "USD_SCENE_IMPORT_HAVE_ZLIB=set:${_have_zlib}")

# --- Regression suite (label: regression) -------------------------------------
# One test per synthetic scene in regression/scenes: converted, compared with its
# golden file, checked with usdchecker and held to targeted values
# (regression/run_regression.py).
if(USD_SCENE_IMPORT_PYTHON AND NOT CMAKE_VERSION VERSION_LESS 3.22)
  usd_scene_import_test_environment(_regression_env PLUGIN_DIRS "${USD_PBRT_PLUGIN_DIR}")
  list(APPEND _regression_env
    "PYTHONPATH=path_list_prepend:${USD_SCENE_IMPORT_CORE_DIR}/tests/python"
    "USD_SCENE_IMPORT_HAVE_ZLIB=set:${_have_zlib}")
  file(GLOB _regression_scenes CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/regression/scenes/*.pbrt")
  foreach(_scene ${_regression_scenes})
    get_filename_component(_stem "${_scene}" NAME_WE)
    add_test(NAME pbrt_regression_${_stem}
      COMMAND "${USD_SCENE_IMPORT_PYTHON}" -B
              "${CMAKE_CURRENT_SOURCE_DIR}/regression/run_regression.py" ${_stem}
      WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/regression")
    set_tests_properties(pbrt_regression_${_stem} PROPERTIES
      LABELS regression ENVIRONMENT_MODIFICATION "${_regression_env}")
  endforeach()
endif()
