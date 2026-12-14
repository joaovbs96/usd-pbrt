// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// pbrt's animated transforms as the transform operations USD interpolates the
// same way. No OpenUSD here.
//
// pbrt-v4 (AnimatedTransform) splits each of the two matrices M into a
// translation T, a rotation R and a stretch S with M = T R S (the polar
// decomposition of the 3x3 part) and interpolates T and S linearly and R by
// spherical linear interpolation of quaternions on the shorter arc. USD
// interpolates a `translate` op and a `transform` op linearly per component
// and an `orient` op by slerp, so the op stack translate, orient, transform
// with time samples at the two times moves between them as pbrt does.

#ifndef USD_PBRT_MOTION_H
#define USD_PBRT_MOTION_H

#include "usd_scene_import/io/math.h"

namespace usd_pbrt {

struct MotionSample {
  usd_scene_import::Vec3 translate{};
  // Unit quaternion of the rotation: real part, then i, j, k.
  double rotation[4] = {1, 0, 0, 0};
  // The stretch (the 3x3 part; no translation).
  usd_scene_import::Mat4 stretch = usd_scene_import::Mat4Identity();
};

// M = T R S. A matrix that mirrors (negative determinant) keeps a proper
// rotation, and the mirror goes into the stretch. The last row of M is
// ignored, as pbrt does. False for a singular 3x3 part.
bool DecomposeTransform(const usd_scene_import::Mat4& m, MotionSample* out);

// Both ends of a motion, with the end rotation's sign chosen so the
// interpolation takes the shorter arc. False when either is singular.
bool DecomposeMotion(const usd_scene_import::Mat4& start, const usd_scene_import::Mat4& end,
                     MotionSample* start_sample, MotionSample* end_sample);

// T R S of a sample, as a matrix (for tests).
usd_scene_import::Mat4 ComposeTransform(const MotionSample& sample);

}  // namespace usd_pbrt

#endif  // USD_PBRT_MOTION_H
