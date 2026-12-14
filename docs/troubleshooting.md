# Troubleshooting

## The `.pbrt` file does not open

`PXR_PLUGINPATH_NAME` must name the folder with `plugInfo.json`
([Install](building.md#install)). List the folders OpenUSD reads:

<!-- snippet: text -->
```
TF_DEBUG=PLUG_INFO_SEARCH usdcat --flatten scene.pbrt             # bash, zsh
$env:TF_DEBUG = "PLUG_INFO_SEARCH"; usdcat --flatten scene.pbrt   # PowerShell
```

If the folder is listed, the library did not load:

- "Entry point not found", 0xc0000139 or an undefined symbol: another OpenUSD
  was loaded. Put the OpenUSD that built the plugin first on `PATH` and
  `PYTHONPATH` (`usdcat --version`); the `usd-core` wheel does not work.
- A missing DLL, `.so` or `.dylib`: add OpenUSD, TBB and zlib to the
  [loader path](building.md#run-time-environment). Find it with
  `dumpbin /dependents`, `ldd` or `otool -L`.
- A crash on `import pxr`: use OpenUSD's Python (and virtual environment), and
  check for a second TBB (`TBB_DIR`).

## CMake fails

- `external/core is empty`: run `git submodule update --init`.
- `usdMtlx` is missing: build OpenUSD with MaterialX.
- OpenSubdiv is not found: pass the OpenUSD folder as `CMAKE_PREFIX_PATH` too.

## Objects or materials are missing

Read the warnings, or print the report with
[examples/open_stage.py](../examples/open_stage.py). To stop at the first
problem:

<!-- snippet: run -->
```
usdview "scene.pbrt:SDF_FORMAT_ARGS:invalidValues=refuse"
```

pbrt-v3 files are not supported; `.ply.gz` needs zlib; paths resolve relative
to the main file, then the including file. See [Limitations](limitations.md).

## The environment is black, white or uniform

The plugin must be loaded, also for a flattened `.usda`. DWAA, DWAB and HTJ2K
`.exr` files cannot be read. Maps must be square `.pfm` or `.exr`
([environment maps](conversion.md#environment-maps)). For a file that works
without the plugin:

<!-- snippet: run -->
```
usdcat --flatten "scene.pbrt:SDF_FORMAT_ARGS:environmentMap=uniform" -o scene_uniform.usda
```
