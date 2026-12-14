# Building and testing

## Requirements

- OpenUSD 26.08 built with MaterialX 1.39.0 or later (`usdMtlx`). Imaging
  (`hio`) is needed only by the test that reads the maps as a renderer does.
- CMake 3.21 (the Python, `hio` and regression tests need 3.22), a C++17
  compiler, Ninja on Linux and macOS.
- The `external/core` submodule (usd-scene-import-core).
- Optional: zlib for `.ply.gz`; OpenUSD's Python for the tests and examples.

Build OpenUSD from its sources with:

<!-- snippet: build -->
```
python build_scripts/build_usd.py --materialx --imaging <usd>
```

## Build and test

<!-- snippet: build -->
```
git submodule update --init
```

<!-- snippet: build -->
```
# Windows
cmake --preset default -Dpxr_DIR=<usd> -DCMAKE_PREFIX_PATH=<usd>
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
# Linux, macOS
cmake --preset ninja -Dpxr_DIR=<usd> -DCMAKE_PREFIX_PATH=<usd>
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

Dependencies are found through `-D` options and `CMAKE_PREFIX_PATH` (a
`;`-separated list of install prefixes):

- `pxr_DIR` (or `OPENUSD_ROOT` in the environment), `CMAKE_PREFIX_PATH`.
- `TBB_DIR`: only for an OpenUSD built with oneTBB; otherwise CMake can find a
  different TBB.
- `OpenSubdiv_DIR`, `MaterialX_DIR`, `Python3_ROOT_DIR`, `ZLIB_ROOT`: when not
  found next to OpenUSD.

Test options, also `-D`: `BUILD_TESTING` (on), `USD_SCENE_IMPORT_PYTHON` (a
Python that imports `pxr`), `USD_SCENE_IMPORT_RUNTIME_DIRS` (extra library
folders for the tests), `USD_SCENE_IMPORT_TEST_SCENES` (the
[test scenes](#test-scenes)).

To keep the paths off the command line, put them in a `CMakeUserPresets.json`
next to `CMakePresets.json` (git ignores it) and configure with
`cmake --preset local`; inherit `default` instead of `ninja` on Windows:

<!-- snippet: text -->
```json
{
  "version": 3,
  "configurePresets": [
    { "name": "local", "inherits": "ninja",
      "cacheVariables": { "pxr_DIR": "<usd>", "CMAKE_PREFIX_PATH": "<usd>" } }
  ]
}
```

## Install

<!-- snippet: build -->
```
cmake --install build --config Release --prefix <prefix>
```

`PXR_PLUGINPATH_NAME` must name `<prefix>/plugin/usd/usdPbrt/resources`. To use
the build tree instead:

<!-- snippet: run -->
```
export PXR_PLUGINPATH_NAME=<repo>/build/plugin/Release/usdPbrt/resources
```

## Run-time environment

The plugin works only with the OpenUSD that built it.

- `PATH`: `<usd>/bin`; on Windows also `<usd>\lib` and the TBB and zlib
  folders.
- `LD_LIBRARY_PATH` (Linux) or `DYLD_LIBRARY_PATH` (macOS): `<usd>/lib` and the
  other library folders. macOS strips `DYLD_LIBRARY_PATH` from protected
  shells; set it on the command line.
- `PYTHONPATH`: `<usd>/lib/python`. `usdview` also needs PySide6 and PyOpenGL.

## Tests

The tests set their own paths.

- `pbrt_parser`, `pbrt_scene`, `pbrt_materials`, ...: the parser and
  conversion, without OpenUSD. `pbrt_environment_hio`: maps through `hio`.
- `pbrt_test_*`: stages in Python, arguments, examples and the code blocks of
  these docs.
- `pbrt_regression_<scene>` (label `regression`): converts each scene in
  `tests/regression/scenes`, compares it with `tests/regression/goldens`, runs
  `usdchecker` and checks key values.
- `pbrt_test_real_scenes`, `pbrt_test_extended_scenes`: the
  [test scenes](#test-scenes); skipped without them.

When a change alters the output on purpose, rerun with
`USD_SCENE_IMPORT_UPDATE_GOLDEN=1`, review and commit the golden files. A new
regression scene is a `.pbrt` file in `tests/regression/scenes` plus a
`check_<scene>` function in `tests/regression/run_regression.py`.

Files in `tests/data` and `tests/regression/scenes` were made for these tests
and have this repository's licence.

### Test scenes

Real scenes from [Benedikt Bitterli's rendering resources](https://benedikt-bitterli.me/resources/)
and [pbrt-v4-scenes](https://github.com/mmp/pbrt-v4-scenes) are not in this
repository; each has its own licence. Download them with the tool in
[prism-rt-test-data](https://github.com/joaovbs96/prism-rt-test-data), then set
`PRISM_TEST_DATA_CACHE` to its cache folder, or `USD_SCENE_IMPORT_TEST_SCENES`
to a folder with `<scene>/pbrt-v4/<scene>/scene-v4.pbrt` and
`pbrt-v4-scenes/<scene>/`.
