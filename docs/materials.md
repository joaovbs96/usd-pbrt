# Materials

Each pbrt material becomes one MaterialX `open_pbr_surface` in
`/Scene/Materials`. The models differ and the stage holds RGB, not spectra, so
results are approximations. Equations and sources:
[material-formulas.md](material-formulas.md).

| pbrt | OpenPBR |
| --- | --- |
| `diffuse` | Diffuse base (`reflectance` is `base_color`), exact |
| `coateddiffuse` | Diffuse base under a coat |
| `dielectric`, `thindielectric` | Transmission (thin-walled for the second) |
| `conductor`, `coatedconductor` | Metal, coated for the second |
| `diffusetransmission` | Thin-walled subsurface |
| `subsurface` | Subsurface |
| `mix` | MaterialX `mix` of two surfaces |
| `interface` | Invisible, or a clear boundary around a medium |
| `measured` | One fitted lobe |
| `hair` | Neutral grey, with a warning |

Unnamed materials are `Inline_<type>`; shapes without one get `Default` (grey
0.5). Shapes that need them get variants: `<name>_Emissive`, `<name>_Cutout`
(alpha), `<name>_<medium>`, `<name>_Displaced_<texture>`. Unusable parameters
warn and take pbrt's default.

## Units and colour

- RGB values are written as they are, tagged with the file's colour space
  ([Colour](conversion.md#colour)). Wide colour spaces use OCIO names.
- Spectra become RGB (reflectances weighted by D65).
- Negative values become 0, reflectances are clamped to 1.
- Lengths (media depths) are in scene units, not the centimetres the OpenPBR
  specification assumes without unit metadata.

## Roughness

`remaproughness` true gives `specular_roughness = roughness^(1/4)`, false
`roughness^(1/2)`: exact, both use GGX. `uroughness`/`vroughness` also set
`specular_roughness_anisotropy` (the highlight axis is wrong when `v` is
larger). A texture on one axis is used for both; of two textures, the `u` one.
Rough metal and glass are brighter than in pbrt, which loses
multiple-scattered light.

## Coated diffuse

`eta` and `roughness` give `coat_ior` and `coat_roughness`; `base_color` is
solved so that the hemispherical reflectance matches pbrt (including
`thickness` and `maxdepth`). Head-on it is darker than pbrt, at grazing angles
brighter. `albedo` and `g` are dropped.

## Dielectric

`eta` (default 1.5; spectra at 589 nm) is `specular_ior`, `roughness` is
`specular_roughness`. No dispersion. Named glasses (`glass-BK7`, `glass-F5`,
...) have one index; unknown names use 1.5.

## Conductors

`base_color` is the head-on reflectance and `specular_color` sets the edge
(F82), from `reflectance` or from `eta` and `k` (spectra per wavelength, `rgb`
per channel, default copper). pbrt's named metals and many more are supported
(`metal-<name>-eta`, `metal-<name>-k`, case-sensitive); unknown names and
`eta`/`k` textures give copper. For `coatedconductor`, the metal is seen
through the coat, `specular_weight` holds the coat's absorption, and the
roughness is solved to keep pbrt's head-on highlight width.

## Diffuse transmission

`subsurface_color` is `reflectance + transmittance` (at most 1) and
`subsurface_scatter_anisotropy` their ratio. Both sides share the hue.

## mix

`amount` (default 0.5) is the weight of the second material. pbrt picks one
material at random per point: noise differs, the mean is the same.

## subsurface

`eta` and `roughness` give the specular layer. The colour and radius come from
`name` (pbrt's measured media), else `sigma_a` and `sigma_s` through pbrt's
diffusion table, else `reflectance` and `mfp`. `scale` multiplies the
coefficients; `g` is the anisotropy. Coefficients cannot be textures.

## measured

The RGL tabulated BSDF is reduced to one lobe: diffuse when the highlight is
wide, else dielectric or metal depending on how the albedo changes towards
grazing angles. The lobe keeps the head-on colour, brightness, highlight width
and metal or dielectric look, not angle-dependent colour or fine structure.
RGB-only, missing or unreadable tables give grey with a warning.

## Interface and interior media

`interface` gives `geometry_opacity` 0, or a clear boundary around a medium. A
`homogeneous` medium inside a `dielectric` or `interface` shape becomes the
OpenPBR transmission volume, with exact coefficients. A medium only outside a
`dielectric` tints its surface instead. Other exterior media, the camera
medium, emission and media in opaque shapes are dropped.

## Emission

Area lights set `emission_color` and `emission_luminance`; their product is
pbrt's radiance. Two-sided lights make the material thin-walled. A coat darkens
emission (pbrt does not).

## Opacity

A shape's `alpha` (value or texture) becomes `geometry_opacity`.

## Textures

- Supported: `imagemap`, `scale`, `mix`, `constant`, 2D `checkerboard`, with
  `uv`, `spherical`, `cylindrical` and `planar` mappings. Others warn and use
  the default value; a missing image drops the texture.
- `imagemap`: `wrap` (`repeat`, `clamp`, `black`), `filter` (`point`, else
  bilinear), `scale`, `invert`, and `encoding` for PNG (`sRGB`, `linear`,
  `gamma`). Other 8-bit files are sRGB; `.exr`, `.pfm`, `.hdr` are linear.
- Float textures read the alpha of an RGBA PNG (or an RGB or palette PNG with
  transparency) when some pixel is not opaque, else the mean of the colour
  channels; grey-and-alpha PNGs and PNGs over 4096 pixels a side or 256 MB give
  the mean.

## Normal and bump maps

- `normalmap`: linear data, +y up, full strength, mesh UVs.
- Material `displacement`: a MaterialX `bump` node, with the primvar
  `pbrtBumpScale` so the bumps have pbrt's mean steepness per face. With both,
  only the normal map is used. Both apply to coats; `mix` and `interface`
  ignore them.

## Shape displacement

A `plymesh` `displacement` becomes a MaterialX displacement in scene units
(other shapes ignore it, as in pbrt). The mesh needs UVs; `edgelength` is kept
as `pbrt:edgeLength`. Projected
textures are evaluated in world space, pbrt uses object space.

## Differences from pbrt-v4

Reported approximations are in the [layer metadata](conversion.md#layer-metadata).
Unreported: rough metal and glass, and emission under a coat.
