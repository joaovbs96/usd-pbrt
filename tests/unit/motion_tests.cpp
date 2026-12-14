// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// pbrt's animated transforms as translate, orient and stretch samples.

#include <cmath>

#include "pbrt/motion.h"
#include "test_support.h"
#include "usd_scene_import/io/math.h"

using namespace usd_pbrt;
using usd_scene_import::Mat4;

namespace {

void CheckMatrix(const Mat4& a, const Mat4& b, double eps = 1e-12) {
  for (size_t i = 0; i < 16; ++i) CHECK_NEAR(a[i], b[i], eps);
}

Mat4 Mul(const Mat4& a, const Mat4& b) { return usd_scene_import::Mat4Multiply(a, b); }

}  // namespace

TEST(ATransformIsTranslationRotationAndStretch) {
  const Mat4 m = Mul(Mul(usd_scene_import::TranslateMatrix(1, -2, 3),
                         usd_scene_import::RotateMatrix(30, 1, 2, 3)),
                     usd_scene_import::ScaleMatrix(2, 0.5, 3));
  MotionSample s;
  CHECK(DecomposeTransform(m, &s));
  CHECK_NEAR(s.translate[0], 1, 1e-15);
  CHECK_NEAR(s.translate[2], 3, 1e-15);
  // The stretch of a rotation times a scale is the scale.
  CHECK_NEAR(s.stretch[0], 2, 1e-12);
  CHECK_NEAR(s.stretch[5], 0.5, 1e-12);
  CHECK_NEAR(s.stretch[10], 3, 1e-12);
  CHECK_NEAR(s.stretch[1], 0, 1e-12);
  const double angle = 2 * std::acos(std::fabs(s.rotation[0])) * 180 / usd_scene_import::kPi;
  CHECK_NEAR(angle, 30, 1e-9);
  CheckMatrix(ComposeTransform(s), m);
}

TEST(AMirrorGoesIntoTheStretch) {
  const Mat4 m = Mul(usd_scene_import::RotateMatrix(45, 0, 0, 1),
                     usd_scene_import::ScaleMatrix(1, 1, -1));
  MotionSample s;
  CHECK(DecomposeTransform(m, &s));
  CHECK(usd_scene_import::Mat3Determinant(s.stretch) < 0);
  CheckMatrix(ComposeTransform(s), m);
}

TEST(TheEndRotationTakesTheShorterArc) {
  MotionSample a, b;
  CHECK(DecomposeMotion(usd_scene_import::RotateMatrix(170, 0, 1, 0),
                        usd_scene_import::RotateMatrix(-170, 0, 1, 0), &a, &b));
  double dot = 0;
  for (int i = 0; i < 4; ++i) dot += a.rotation[i] * b.rotation[i];
  CHECK(dot >= 0);
  CHECK(!DecomposeTransform(usd_scene_import::ScaleMatrix(1, 0, 1), &a));
}

int main() { return RUN_ALL_TESTS(); }
