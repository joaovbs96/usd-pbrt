# usd-pbrt

An OpenUSD file format plugin that opens [pbrt-v4](https://github.com/mmp/pbrt-v4)
scenes as USD layers.

![The BMW M6 scene, left to right: pbrt-v4 render, PrismRT render of the converted stage, and their difference](docs/images/bmw-m6.png)
<sub>Left: pbrt-v4. Middle: [PrismRT](https://github.com/joaovbs96/prism-rt), from the stage usd-pbrt makes of the same file. Right: the [LDR-FLIP](https://github.com/NVlabs/flip) difference. Credits: [below](#licence-and-credits).</sub>

- Open `.pbrt` files in `usdview`, `usdcat` or Python, or reference them from
  other stages. Import only: it does not write pbrt files.
- Triangle and PLY meshes, subdivision, spheres, cylinders, disks, curves and
  instances.
- Cameras, UsdLux lights, area lights, environment maps, motion blur and film
  settings.
- Materials as MaterialX OpenPBR, with textures, normal maps, bump,
  displacement and homogeneous media.
- A warning with the line number for each element it cannot convert.

Needs OpenUSD 26.08 built with MaterialX (not the `usd-core` pip package),
CMake 3.21+ and a C++17 compiler.

## Install

<!-- snippet: build -->
```
git clone --recurse-submodules https://github.com/joaovbs96/usd-pbrt.git
cd usd-pbrt
cmake --preset default -Dpxr_DIR=<usd> -DCMAKE_PREFIX_PATH=<usd>
cmake --build build --config Release --parallel
cmake --install build --config Release --prefix <prefix>
```

Use `--preset ninja` on Linux and macOS. `<usd>` is an OpenUSD built by
`build_usd.py`; other setups: [Building](docs/building.md).

## Use

Set `PXR_PLUGINPATH_NAME` to `<prefix>/plugin/usd/usdPbrt/resources`, with
OpenUSD [on the paths](docs/building.md#run-time-environment). In `examples/`:

<!-- snippet: run -->
```
usdview scene.pbrt
usdcat --flatten scene.pbrt -o scene.usda
```

[File format arguments](docs/conversion.md#file-format-arguments) control the
axis conversion, the environment map and error handling.

## Documentation

- [Building and testing](docs/building.md)
- [Conversion](docs/conversion.md): stage, shapes, cameras, lights, arguments
- [Materials](docs/materials.md) and their [formulas](docs/material-formulas.md)
- [Limitations](docs/limitations.md), [troubleshooting](docs/troubleshooting.md)
- [Contributing](CONTRIBUTING.md), [security](SECURITY.md)

## Licence and credits

Apache License 2.0 ([LICENSE](LICENSE), [NOTICE](NOTICE)). Binary distributions
also include the `LICENSE` and `NOTICE` of `external/core` and the third-party
licence texts that [NOTICE](NOTICE) names, including those inside `tinyexr.h`,
`tiny_obj_loader.h` and `tinyply.h`.

The image shows ["BMW M6 2006"](http://www.blendswap.com/blends/view/3557) by
tyrant monkey (CC0), from [pbrt-v4-scenes](https://github.com/mmp/pbrt-v4-scenes),
with the ["Sunflowers"](https://polyhaven.com/a/sunflowers) environment map by
Sergej Majboroda (CC0). It is a modified render; the scene is not in this
repository.
