// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// pbrt-v4's named metal spectra (metal-Ag, Al, Au, Cu, CuZn, MgO and TiO2,
// each -eta and -k), as measured complex indices of refraction.

#ifndef USD_PBRT_METAL_SPECTRA_H
#define USD_PBRT_METAL_SPECTRA_H

#include <string_view>
#include <vector>

namespace usd_pbrt {

// The interleaved (wavelength in nm, value) pairs of the pbrt-v4 spectrum
// `name` ("metal-Au-eta", "metal-Au-k", ...). False for any other name.
bool PbrtMetalSpectrum(std::string_view name, std::vector<double>* pairs);

}  // namespace usd_pbrt

#endif  // USD_PBRT_METAL_SPECTRA_H
