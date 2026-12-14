# Limitations

The plugin imports pbrt-v4 only. Everything it drops (except some
[render settings](#render-settings)) gives a warning with the line number and
is listed in the [layer metadata](conversion.md#layer-metadata).

## Not converted

- Cameras: `spherical` (no camera).
- Materials: `hair` (grey).
- Textures: `bilerp`, `directionmix`, `ptex`, 3D `checkerboard`, procedural
  (`fbm`, `marble`, `windy`, ...).
- Lights: `goniometric`, `projection`, portals, images on area lights, area
  lights on instanced shapes.
- Media: grid, cloud and NanoVDB media, emission, the camera medium, most
  exterior media.
- Shapes: `cone`, degree-2 curves. Film: `sensor` other than `cie1931`,
  `whitebalance`.

## Approximated

- Spectra become RGB (no dispersion); light colours are clamped to Rec. 709.
- `realistic` camera: perspective plus one exposure value.
- Spot light edges differ by up to about 15 % (different falloff curves).
- Material `displacement` becomes bump; shape displacement keeps no
  tessellation rate.
- `subsurface` becomes OpenPBR subsurface; `measured` becomes one fitted lobe
  ([measured](materials.md#measured)).
- Bilinear patches and PLY quads are polygons; curve types (`flat`, `ribbon`)
  are lost.

Material differences: [materials.md](materials.md#differences-from-pbrt-v4).

## Render settings

- `Integrator` `maxdepth` is kept as a [renderer hint](conversion.md#renderer-hints).
- `regularize`, `Film` `maxcomponentvalue` and integrators other than path
  tracers (`bdpt`, `mlt`, `sppm`, ...) give a warning: pbrt's image can differ.
- `Sampler`, `PixelFilter`, `Accelerator` and `Option` are only listed as
  `ignored`.

None of these refuse a file under `invalidValues=refuse`.

## Dependencies of the stage

- Image environment maps need the loaded plugin, also after flattening
  ([environment maps](conversion.md#environment-maps)).
- Materials are MaterialX OpenPBR networks.
