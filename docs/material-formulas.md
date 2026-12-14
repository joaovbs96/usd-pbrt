# Material formulas

For contributors: the equations behind [materials.md](materials.md). Code:
`src/pbrt/materials.cpp`, `src/pbrt/coated_diffuse.cpp`, and in `external/core`
`src/io/microfacet.cpp`, `conductor.cpp`, `medium.cpp`, `radiometry.cpp`,
`spectrum_uplift.cpp`.

Sources: [pbrt-v4 at 20e41fd](https://github.com/mmp/pbrt-v4/tree/20e41fd83789f12550e2c31b2047898c9e20e46c),
[Physically Based Rendering, 4th edition](https://pbr-book.org/4ed/) (14.3,
9.6, 9.3), [OpenPBR Surface 1.1.2](https://academysoftwarefoundation.github.io/OpenPBR/),
[MaterialX 1.39.5's OpenPBR](https://github.com/AcademySoftwareFoundation/MaterialX/blob/v1.39.5/libraries/bxdf/open_pbr_surface.mtlx).

## Roughness

pbrt's `alpha` is `sqrt(roughness)` (or `roughness` without remapping);
OpenPBR's is `r^2`. For alphas `hi` and `lo`, the exact inverse of OpenPBR's
mapping:

<!-- snippet: text -->
```
specular_roughness            = ((hi^2 + lo^2) / 2)^(1/4)
specular_roughness_anisotropy = 1 - lo / hi
```

## Conductors

<!-- snippet: text -->
```
base_color     = F0 = ((n - 1)^2 + k^2) / ((n + 1)^2 + k^2)
specular_color = F_exact(1/7; n, k) / (F0 + (1 - F0) (1 - 1/7)^5)
```

F82 is then exact at normal incidence and at cosine 1/7. A `reflectance` r
gives `n = 1`, `k = 2 sqrt(r) / sqrt(1 - r)`. If `specular_color` exceeds 1,
it is 1 and F0 keeps the hemispherical albedo `F0 + (1 - F0) / 21`. Spectral
`eta` and `k` are evaluated per wavelength, then reduced to RGB.

Under a coat, `n` and `k` are divided by `interface.eta` and the edge is taken
at the refracted cosine. `coat_darkening` is 0; `specular_weight` holds the
losses of pbrt's random walk (interface, `exp(-thickness / mu)`, bounce limit),
solved for the same albedo luminance. pbrt's highlight width is close to

<!-- snippet: text -->
```
alpha = ((eta a_conductor)^1.5 + (0.88 (eta - 1) a_coat)^1.5)^(1/1.5)
```

and OpenPBR gives `alpha^2 = a_spec^2 + 2 a_coat^2`; the plugin solves for
`specular_roughness` (clamped at 0, then lowering `coat_roughness`).

## Coated diffuse

`base_color` is solved for the same cosine-weighted hemispherical albedo, with
R the reflectance and N = `ceil(maxdepth / 2)`:

<!-- snippet: text -->
```
pbrt:     d = t0 e R sum_{i < N} (R k)^i
OpenPBR:  c b / (1 - K b)      with c = (1 - E)(1 - K), K = 1 - (1 - F0) / eta^2
solution: b = d' / (c + K d')  with d' = max(d + R_coat - E, 0)
```

`t0`, `e`, `k`: the chances to enter the coat, leave it and return to the base;
`R_coat`, `E`: the coat albedo in pbrt and OpenPBR. Constants are evaluated per
wavelength, textures per channel as MaterialX nodes; a textured coat roughness
is matched at alpha 0.1.

## Diffuse transmission

Thin-walled subsurface reflects `S (1 - g) / 2` and transmits `S (1 + g) / 2`,
so `S = R + T`, `g = (T - R) / (T + R)` on the mean values.

## Subsurface

`1 / (sigma_a + sigma_s)` is the mean free path; the colour is pbrt's effective
albedo from photon beam diffusion (`SubsurfaceEffectiveAlbedo`).

## Interior media

<!-- snippet: text -->
```
transmission_depth   = 1 / max(sigma_t)
transmission_color   = exp(-sigma_t transmission_depth)
transmission_scatter = sigma_s transmission_depth
```

For a medium only outside, with `d` the mean distance to the lights:

<!-- snippet: text -->
```
specular_color     = exp(-sigma_t d)
transmission_color = exp(-sigma_t d / 2)
```

## measured

The distribution is normalised so that the integral of `D cos(theta)` is 1;
`D(0) = 1 / (pi alpha^2)` fixes the GGX alpha and `specular_roughness` is
`sqrt(alpha)`. The albedo per elevation is the mean of the `spectra` grid; at
normal incidence it is weighted by D65 to linear Rec. 709. Dielectric lobes use
`base_color = (albedo - 0.04) / 0.96`.

## Bump maps

MaterialX's `bump` uses the slope per UV unit divided by 16; pbrt divides by
|dp/du|. `pbrtBumpScale` is `16 / |dp/du|` with authored normals,
`16 / sqrt(|dp/du| |dp/dv|)` without (curves: 1).

## Shape displacement

pbrt displaces before `ReverseOrientation` flips the normal, so
`<name>_Displaced_<texture>_Reversed` has `scale` -1.
