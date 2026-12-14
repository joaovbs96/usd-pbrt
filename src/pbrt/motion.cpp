// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0

#include "pbrt/motion.h"

#include <cmath>

namespace usd_pbrt {

using usd_scene_import::Mat4;
using usd_scene_import::Mat4Multiply;

namespace {

// Mat4 is column major: element (row r, column c) is m[c * 4 + r].
double& At(Mat4& m, int r, int c) { return m[static_cast<size_t>(c * 4 + r)]; }
double At(const Mat4& m, int r, int c) { return m[static_cast<size_t>(c * 4 + r)]; }

Mat4 Linear(const Mat4& m) {
  Mat4 out = usd_scene_import::Mat4Identity();
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 3; ++c) At(out, r, c) = At(m, r, c);
  return out;
}

Mat4 Transpose3(const Mat4& m) {
  Mat4 out = usd_scene_import::Mat4Identity();
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 3; ++c) At(out, r, c) = At(m, c, r);
  return out;
}

void Quaternion(const Mat4& r, double q[4]) {
  const double trace = At(r, 0, 0) + At(r, 1, 1) + At(r, 2, 2);
  if (trace > 0) {
    const double s = std::sqrt(trace + 1) * 2;
    q[0] = s / 4;
    q[1] = (At(r, 2, 1) - At(r, 1, 2)) / s;
    q[2] = (At(r, 0, 2) - At(r, 2, 0)) / s;
    q[3] = (At(r, 1, 0) - At(r, 0, 1)) / s;
  } else if (At(r, 0, 0) > At(r, 1, 1) && At(r, 0, 0) > At(r, 2, 2)) {
    const double s = std::sqrt(1 + At(r, 0, 0) - At(r, 1, 1) - At(r, 2, 2)) * 2;
    q[0] = (At(r, 2, 1) - At(r, 1, 2)) / s;
    q[1] = s / 4;
    q[2] = (At(r, 0, 1) + At(r, 1, 0)) / s;
    q[3] = (At(r, 0, 2) + At(r, 2, 0)) / s;
  } else if (At(r, 1, 1) > At(r, 2, 2)) {
    const double s = std::sqrt(1 + At(r, 1, 1) - At(r, 0, 0) - At(r, 2, 2)) * 2;
    q[0] = (At(r, 0, 2) - At(r, 2, 0)) / s;
    q[1] = (At(r, 0, 1) + At(r, 1, 0)) / s;
    q[2] = s / 4;
    q[3] = (At(r, 1, 2) + At(r, 2, 1)) / s;
  } else {
    const double s = std::sqrt(1 + At(r, 2, 2) - At(r, 0, 0) - At(r, 1, 1)) * 2;
    q[0] = (At(r, 1, 0) - At(r, 0, 1)) / s;
    q[1] = (At(r, 0, 2) + At(r, 2, 0)) / s;
    q[2] = (At(r, 1, 2) + At(r, 2, 1)) / s;
    q[3] = s / 4;
  }
  const double n = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
  for (int i = 0; i < 4; ++i) q[i] /= n;
}

Mat4 RotationOf(const double q[4]) {
  const double w = q[0], x = q[1], y = q[2], z = q[3];
  Mat4 r = usd_scene_import::Mat4Identity();
  At(r, 0, 0) = 1 - 2 * (y * y + z * z);
  At(r, 0, 1) = 2 * (x * y - z * w);
  At(r, 0, 2) = 2 * (x * z + y * w);
  At(r, 1, 0) = 2 * (x * y + z * w);
  At(r, 1, 1) = 1 - 2 * (x * x + z * z);
  At(r, 1, 2) = 2 * (y * z - x * w);
  At(r, 2, 0) = 2 * (x * z - y * w);
  At(r, 2, 1) = 2 * (y * z + x * w);
  At(r, 2, 2) = 1 - 2 * (x * x + y * y);
  return r;
}

}  // namespace

bool DecomposeTransform(const Mat4& m, MotionSample* out) {
  out->translate = {At(m, 0, 3), At(m, 1, 3), At(m, 2, 3)};
  const Mat4 linear = Linear(m);
  if (!(std::fabs(usd_scene_import::Mat3Determinant(linear)) > 0)) return false;
  // Polar decomposition: R <- (R + R^-T) / 2 converges to the orthogonal
  // factor of M.
  Mat4 r = linear;
  for (int iteration = 0; iteration < 100; ++iteration) {
    Mat4 inverse;
    if (!usd_scene_import::Mat4Invert(Transpose3(r), &inverse)) return false;
    double change = 0;
    Mat4 next = r;
    for (int i = 0; i < 3; ++i) {
      for (int j = 0; j < 3; ++j) {
        At(next, i, j) = 0.5 * (At(r, i, j) + At(inverse, i, j));
        change = std::fmax(change, std::fabs(At(next, i, j) - At(r, i, j)));
      }
    }
    r = next;
    if (change < 1e-14) break;
  }
  // A mirror: keep the rotation proper and put the sign in the stretch.
  if (usd_scene_import::Mat3Determinant(r) < 0)
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 3; ++j) At(r, i, j) = -At(r, i, j);
  Quaternion(r, out->rotation);
  // S = R^-1 M with R rebuilt from the unit quaternion, so T R S is M.
  out->stretch = Linear(Mat4Multiply(Transpose3(RotationOf(out->rotation)), linear));
  return true;
}

bool DecomposeMotion(const Mat4& start, const Mat4& end, MotionSample* start_sample,
                     MotionSample* end_sample) {
  if (!DecomposeTransform(start, start_sample) || !DecomposeTransform(end, end_sample))
    return false;
  double dot = 0;
  for (int i = 0; i < 4; ++i) dot += start_sample->rotation[i] * end_sample->rotation[i];
  if (dot < 0)
    for (double& c : end_sample->rotation) c = -c;
  return true;
}

Mat4 ComposeTransform(const MotionSample& sample) {
  Mat4 m = Mat4Multiply(RotationOf(sample.rotation), sample.stretch);
  At(m, 0, 3) = sample.translate[0];
  At(m, 1, 3) = sample.translate[1];
  At(m, 2, 3) = sample.translate[2];
  return m;
}

}  // namespace usd_pbrt
