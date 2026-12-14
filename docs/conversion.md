# Conversion

What the plugin makes of a pbrt-v4 scene. Materials: [materials.md](materials.md).
What is not converted: [limitations.md](limitations.md).

## The stage

<!-- snippet: text -->
```
/Scene                       default prim (Xform), with the handedness conversion
  /Shapes/<name>             one prim per Shape, one Xform per ObjectInstance
  /Prototypes/<name>         one Xform per ObjectBegin (invisible in place)
  /Cameras/Camera            the camera
  /Materials/<name>          one open_pbr_surface per distinct material
  /Lights/<Type>[_n]         Point, Spot, Distant and Dome lights, in file order
  /Render/Settings           resolution, camera, pixel aspect ratio, data window
  /Render/Products/Main      the render product (none without a camera)
  /Render/Vars/color         the colour output
```

- `upAxis` Y, `metersPerUnit` 1. The same file always gives the same stage.
- Prims are named after the PLY file, the `NamedMaterial` or the shape type;
  repeats get `_1`, `_2`.
- Meshes, includes and spectra are read into the stage; image textures are
  referenced.
- The layout and metadata change only in a new major version.

### Layer metadata

`customLayerData["pbrt"]` is the import report: `version`, `includes`,
`dropped` and `approximated` (with line numbers), `ignored` directives, prim
counts, `maxDepth`, `animatedPrims` and a few others.
[examples/open_stage.py](../examples/open_stage.py) prints it.

### Renderer hints

`prism:paths:maxDepth` (int) on `/Scene/Render/Settings` is the `Integrator`'s
`maxdepth` plus one (pbrt's default 5 gives 6), for PrismRT. Other renderers
ignore it.

## Shapes

| pbrt | USD |
| --- | --- |
| `trianglemesh`, `plymesh` (ASCII, binary, `.ply.gz` with zlib) | `Mesh`; PLY quads stay quads |
| `bilinearmesh` | `Mesh` of quads |
| `loopsubdiv` | `Mesh`, scheme `loop`; `levels` is not kept |
| `sphere` | `Sphere`, or a `Mesh` (64 x 32 when whole) when partial, reversed, or when its material needs UVs or tangents |
| `cylinder`, `disk` | `Mesh` (open tube; `innerradius` kept) |
| `curve` | `BasisCurves`, cubic `bezier` and `bspline` with widths and `N` |

Meshes and spheres are `doubleSided`; all shapes keep their own transform. `alpha` becomes
[opacity](materials.md#opacity). Unused parameters are listed in `dropped`.

## Handedness, instances, motion, includes

- pbrt is left-handed: `/Scene` gets `xformOp:scale = (1, 1, -1)`, unless the
  camera transform already flips handedness. `convertCoordinates=0` turns this
  off (the image is then mirrored). `ReverseOrientation` and authored normals
  keep pbrt's front side.
- `ObjectBegin` becomes a prototype in `/Scene/Prototypes`; each
  `ObjectInstance` a native USD instance.
- `ActiveTransform` and `TransformTimes` give time samples at the two times
  (default 0 and 1) on moving shapes, instances and the camera; the camera gets
  `shutter:open` and `shutter:close`. Lights keep their start transform.
- All pbrt-v4 transform and attribute directives are supported. `Include` and
  `Import` resolve relative to the main file, then the including file (depth
  16). pbrt-v3 files are not supported.

## Colour

Material colours keep the file's `ColorSpace` as a tag: `srgb` (default)
`lin_rec709`, `rec2020` `lin_rec2020`, `dci-p3` `lin_p3d65`, `aces2065-1`
`lin_ap0`. Light colours are converted to linear Rec. 709. Spectra become RGB
([Units and colour](materials.md#units-and-colour)).

## Camera and film

The camera is `/Scene/Cameras/Camera`.

- `perspective`: `fov` covers the shorter screen axis; `lensradius` and
  `focaldistance` give `fStop` and focus distance.
- `orthographic`: same screen window, no lens.
- `realistic`: a perspective camera with the lens file's field of view and
  focus, and one `exposure` for the lens light loss (no vignetting).
- `screenwindow` and `frameaspectratio` are supported.

Film: `xresolution`, `yresolution` (default 1280 x 720) give `resolution`;
another screen aspect gives `pixelAspectRatio`; `cropwindow` or `pixelbounds`
give `dataWindowNDC`; `iso` and the shutter give the camera `exposure`.

## Lights

Light values are kept, so brightness matches pbrt.

| pbrt | USD |
| --- | --- |
| `point` | `SphereLight` with `treatAsPoint` |
| `spot` | The same with `ShapingAPI` (cone and softness) |
| `distant` | `DistantLight` |
| `infinite` | `DomeLight`, uniform or with an [environment map](#environment-maps) |
| `diffuse` | An emissive material on the shape ([area lights](#area-lights)) |

- `I`, `L`, `scale`, `power` and `illuminance` are honoured; `power` or
  `illuminance` of 0 or less is ignored, as in pbrt.
- Colours can be `rgb` (wide gamuts converted and clamped to Rec. 709),
  `blackbody`, named illuminants (`stdillum-*`, `illum-acesD60`) or spectra.
  Invalid colours become white.

### Environment maps

USD cannot read pbrt's equal-area maps, so the plugin converts the map to a
lat-long image in memory and the dome light names it inside the scene file:

<!-- snippet: text -->
```
asset inputs:texture:file = @/path/to/scene.pbrt[textures/sky.pfm.latlong.hdr]@
```

**The plugin must be loaded and the files must stay in place wherever the
stage opens**, also after `usdcat --flatten`. The texture must be read through
USD's asset resolver. For a stage without this dependency, use a uniform dome
of the mean radiance:

<!-- snippet: run -->
```
usdcat "scene.pbrt:SDF_FORMAT_ARGS:environmentMap=uniform"
```

- Square `.pfm` or `.exr` (not DWAA, DWAB or HTJ2K), up to 4096 x 2048
  output. A map that is not square or on another drive gives a uniform dome; a
  missing, unreadable or too large one (over 4096 pixels a side or 256 MB) a
  white dome. Both warn.
- Rotation is kept; scale and shear are dropped. Negative values become 0.
- `.exr` files with ACES2065-1, DCI-P3 or Rec. 2020 chromaticities are
  converted to Rec. 709.

### Area lights

A shape with an `AreaLightSource` gets an emissive copy of its material,
`<name>_Emissive` ([Emission](materials.md#emission)); there are no UsdLux area
lights.

- `twosided` emits from both sides. `power` applies per triangle with the mean
  area, as in pbrt.
- Images on area lights are dropped (radiance 1). Area lights on instanced and
  `interface` shapes are ignored.

## File format arguments

| Argument | Values | Meaning |
| --- | --- | --- |
| `convertCoordinates` | `1` (default), `0` | The [handedness](#handedness-instances-motion-includes) conversion |
| `environmentMap` | `image` (default), `uniform` | The [environment map](#environment-maps), or a uniform dome (listed in `dropped`) |
| `invalidValues` | `drop` (default), `refuse` | Drop what cannot be converted, or refuse the file |

Approximations and [render settings](limitations.md#render-settings) never
refuse a file. Unknown values of `environmentMap` or `invalidValues` are
errors; of `convertCoordinates` a warning.

<!-- snippet: run -->
```
usdcat "scene.pbrt:SDF_FORMAT_ARGS:convertCoordinates=0&environmentMap=uniform"
```

<!-- snippet: file examples/format_arguments.py -->
```python
# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""Opens a pbrt-v4 scene with file format arguments and references it.

Needs the plugin on PXR_PLUGINPATH_NAME. Run it in the folder of scene.pbrt.
"""

from pxr import Sdf, Usd

# Arguments in the asset path, after :SDF_FORMAT_ARGS:, separated by '&'.
stage = Usd.Stage.Open(
    "scene.pbrt:SDF_FORMAT_ARGS:convertCoordinates=0&environmentMap=uniform")
print(stage.GetDefaultPrim().GetPath())

# The same arguments as a dictionary. With invalidValues=refuse, a file with an
# element that cannot be converted does not open.
layer = Sdf.Layer.FindOrOpen("scene.pbrt", args={"invalidValues": "refuse"})
print(layer is not None)

# A .pbrt file is a layer like any other: reference it from a USD stage.
stage = Usd.Stage.CreateInMemory()
prim = stage.DefinePrim("/World/Imported")
prim.GetReferences().AddReference("scene.pbrt")
print(stage.GetPrimAtPath("/World/Imported/Lights"))
```

## File access

The plugin reads only the local regular files the scene names (includes,
meshes, spectra, images). A scene read from a string cannot read other files.
