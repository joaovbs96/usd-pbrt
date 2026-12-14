// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// Shapes as meshes, spheres and curves: parameters, winding, normals,
// ReverseOrientation, tessellation.

#include <cmath>
#include <string>
#include <vector>

#include "pbrt/geometry.h"
#include "pbrt/parser.h"
#include "test_support.h"
#include "test_util.h"

using namespace usd_pbrt;
using namespace test_util;

namespace {

struct Built {
  bool ok = false;
  ShapeGeometry geometry;
  Problems problems;
  std::vector<Dropped> dropped;
};

// Parses "WorldBegin <text>" (the first shape is converted).
Built Build(const std::string& text, GeometryOptions options = GeometryOptions()) {
  Built b;
  const SceneDescription scene = ParseOk("WorldBegin\n" + text);
  CHECK(!scene.shapes.empty());
  if (scene.shapes.empty()) return b;
  GeometryBuilder builder(std::move(options));
  GeometryReport report;
  report.problems = &b.problems;
  report.dropped = &b.dropped;
  b.ok = builder.Build(scene.shapes[0], &report, &b.geometry);
  return b;
}

// Newell normal of a face (UsdGeom's front for a right-handed mesh).
Vec3 FaceNormal(const MeshGeometry& m, size_t first_corner, int count) {
  Vec3 n{0, 0, 0};
  for (int k = 0; k < count; ++k) {
    const auto& a = m.points[static_cast<size_t>(m.indices[first_corner + static_cast<size_t>(k)])];
    const auto& b =
        m.points[static_cast<size_t>(m.indices[first_corner + static_cast<size_t>((k + 1) % count)])];
    n[0] += (static_cast<double>(a[1]) - b[1]) * (static_cast<double>(a[2]) + b[2]);
    n[1] += (static_cast<double>(a[2]) - b[2]) * (static_cast<double>(a[0]) + b[0]);
    n[2] += (static_cast<double>(a[0]) - b[0]) * (static_cast<double>(a[1]) + b[1]);
  }
  return n;
}

Vec3 Centroid(const MeshGeometry& m, size_t first_corner, int count) {
  Vec3 c{0, 0, 0};
  for (int k = 0; k < count; ++k) {
    const auto& p = m.points[static_cast<size_t>(m.indices[first_corner + static_cast<size_t>(k)])];
    for (size_t i = 0; i < 3; ++i) c[i] += p[i] / count;
  }
  return c;
}

// True when every face's winding normal has a positive dot product with
// `direction(centroid)`, taking `left_handed` into account (the effective
// front).
template <typename Direction>
bool AllFacesFace(const MeshGeometry& m, Direction direction) {
  size_t corner = 0;
  for (int count : m.counts) {
    const Vec3 n = FaceNormal(m, corner, count);
    const Vec3 d = direction(Centroid(m, corner, count));
    double dot = n[0] * d[0] + n[1] * d[1] + n[2] * d[2];
    if (m.left_handed) dot = -dot;
    if (!(dot > 0)) return false;
    corner += static_cast<size_t>(count);
  }
  return !m.counts.empty();
}

const char* kTriangle =
    "\"point3 P\" [ 0 0 0  1 0 0  0 1 0 ] \"integer indices\" [ 0 1 2 ]";  // winding normal +z

}  // namespace

// ---------------------------------------------------------------------------
// trianglemesh

TEST(TriangleMeshReadsPointsIndicesNormalsAndUvs) {
  const Built b = Build(
      "Shape \"trianglemesh\" \"point3 P\" [ 0 0 0 1 0 0 1 1 0 0 1 0 ]\n"
      "  \"integer indices\" [ 0 1 2 0 2 3 ] \"normal N\" [ 0 0 1 0 0 1 0 0 1 0 0 1 ]\n"
      "  \"point2 uv\" [ 0 0 1 0 1 1 0 1 ]");
  CHECK(b.ok);
  const MeshGeometry& m = b.geometry.mesh;
  CHECK_EQ(m.points.size(), size_t(4));
  CHECK_EQ(m.counts.size(), size_t(2));
  CHECK_EQ(m.indices.size(), size_t(6));
  CHECK_EQ(m.normals.size(), size_t(4));
  CHECK(!m.normals_per_corner);
  CHECK_EQ(m.uvs.size(), size_t(4));
  CHECK(!m.uvs_per_corner);
  CHECK(!m.left_handed);
  CHECK(b.problems.empty());
  CHECK_EQ(b.geometry.label, std::string("trianglemesh"));
}

TEST(ATriangleWithoutIndicesNeedsExactlyThreePoints) {
  CHECK(Build("Shape \"trianglemesh\" \"point3 P\" [ 0 0 0 1 0 0 0 1 0 ]").ok);
  const Built b = Build("Shape \"trianglemesh\" \"point3 P\" [ 0 0 0 1 0 0 0 1 0 1 1 0 ]");
  CHECK(!b.ok);
  CHECK_EQ(b.dropped.size(), size_t(1));
}

TEST(InvalidTriangleMeshesAreDropped) {
  for (const char* text : {"Shape \"trianglemesh\"",
                           "Shape \"trianglemesh\" \"point3 P\" [ 0 0 ]",
                           "Shape \"trianglemesh\" \"point3 P\" [ 0 0 0 1 0 0 0 1 0 ] "
                           "\"integer indices\" [ 0 1 3 ]",
                           "Shape \"trianglemesh\" \"point3 P\" [ 0 0 0 1 0 0 0 1 0 ] "
                           "\"integer indices\" [ 0 1 ]",
                           "Shape \"trianglemesh\" \"point3 P\" [ 0 0 0 1 0 0 0 1 0 ] "
                           "\"integer indices\" [ 0 1 -1 ]"}) {
    const Built b = Build(text);
    CHECK(!b.ok);
    CHECK(!b.dropped.empty());
  }
}

TEST(WrongSizedNormalsAndUvsAreDroppedNotTheShape) {
  const Built b = Build(std::string("Shape \"trianglemesh\" ") + kTriangle +
                        " \"normal N\" [ 0 0 1 ] \"point2 uv\" [ 0 0 ]");
  CHECK(b.ok);
  CHECK(b.geometry.mesh.normals.empty());
  CHECK(b.geometry.mesh.uvs.empty());
  CHECK_EQ(b.dropped.size(), size_t(2));
}

TEST(ParametersTheShapeDoesNotUseAreReported) {
  const Built b = Build(std::string("Shape \"trianglemesh\" ") + kTriangle +
                        " \"float alpha\" 0.5 \"float radius\" 2 \"float madeup\" 1");
  CHECK(b.ok);
  // radius by name; one for the unknown. alpha is read with the shape's material.
  CHECK_EQ(b.dropped.size(), size_t(2));
  CHECK(!MessageContains(b.problems, "alpha"));
  CHECK(MessageContains(b.problems, "radius"));
  CHECK(!MessageContains(b.problems, "madeup"));
}

// ---------------------------------------------------------------------------
// Winding, normals and ReverseOrientation

TEST(WindingFacesTheNormalsAndReverseOrientationFlipsBoth) {
  const std::string up = " \"normal N\" [ 0 0 1 0 0 1 0 0 1 ]";
  const std::string down = " \"normal N\" [ 0 0 -1 0 0 -1 0 0 -1 ]";
  const std::string tri = std::string("Shape \"trianglemesh\" ") + kTriangle;

  // No normals: the winding is the front; ReverseOrientation turns it round.
  CHECK(!Build(tri).geometry.mesh.left_handed);
  CHECK(Build("ReverseOrientation " + tri).geometry.mesh.left_handed);
  // Normals along the winding: right-handed. Against it: the winding is
  // turned to face them (pbrt flips the geometric normal towards the shading
  // normal).
  CHECK(!Build(tri + up).geometry.mesh.left_handed);
  CHECK(Build(tri + down).geometry.mesh.left_handed);
  // ReverseOrientation negates the normals first.
  {
    const Built b = Build("ReverseOrientation " + tri + up);
    CHECK(b.geometry.mesh.left_handed);
    CHECK_NEAR(b.geometry.mesh.normals[0][2], -1, 0);
  }
  {
    const Built b = Build("ReverseOrientation " + tri + down);
    CHECK(!b.geometry.mesh.left_handed);
    CHECK_NEAR(b.geometry.mesh.normals[0][2], 1, 0);
  }
}

TEST(AHandednessSwappingTransformDoesNotChangeTheFront) {
  // pbrt flips the normal for a transform that swaps handedness, but the
  // mirrored winding flips it back: the side that is the front does not change.
  const std::string tri = std::string("Shape \"trianglemesh\" ") + kTriangle;
  CHECK(!Build("Scale 1 1 -1 " + tri).geometry.mesh.left_handed);
  CHECK(Build("Scale 1 1 -1 ReverseOrientation " + tri).geometry.mesh.left_handed);
}

TEST(CornellFloorNormalsAgreeWithItsWinding) {
  // The first Cornell box mesh: winding normal +y, N = +y.
  const Built b = Build(
      "Shape \"trianglemesh\" \"point3 P\" [ -1 0 -1  -1 0 1  1 0 1  1 0 -1 ]\n"
      "  \"integer indices\" [ 0 1 2 0 2 3 ] \"normal N\" [ 0 1 0 0 1 0 0 1 0 0 1 0 ]");
  CHECK(b.ok);
  CHECK(!b.geometry.mesh.left_handed);
  CHECK(AllFacesFace(b.geometry.mesh, [](Vec3) { return Vec3{0, 1, 0}; }));
}

// ---------------------------------------------------------------------------
// bilinearmesh, loopsubdiv

TEST(BilinearPatchesBecomeQuadsInPerimeterOrder) {
  // A patch lists p00 p10 p01 p11.
  const Built b = Build(
      "Shape \"bilinearmesh\" \"point3 P\" [ 0 0 0  1 0 0  0 1 0  1 1 0 ] \"point2 uv\" "
      "[ 0 0 1 0 0 1 1 1 ]");
  CHECK(b.ok);
  const MeshGeometry& m = b.geometry.mesh;
  CHECK_EQ(m.counts.size(), size_t(1));
  CHECK_EQ(m.counts[0], 4);
  CHECK((m.indices == std::vector<int>{0, 1, 3, 2}));
  CHECK(AllFacesFace(m, [](Vec3) { return Vec3{0, 0, 1}; }));
  CHECK_EQ(m.uvs.size(), size_t(4));
}

TEST(BilinearMeshesNeedFourPointsPerPatch) {
  CHECK(!Build("Shape \"bilinearmesh\" \"point3 P\" [ 0 0 0 1 0 0 0 1 0 ]").ok);
  CHECK(!Build("Shape \"bilinearmesh\" \"point3 P\" [ 0 0 0 1 0 0 0 1 0 1 1 0 ] "
               "\"integer indices\" [ 0 1 2 ]").ok);
  const Built two = Build(
      "Shape \"bilinearmesh\" \"point3 P\" [ 0 0 0 1 0 0 0 1 0 1 1 0 2 0 0 2 1 0 ]\n"
      "  \"integer indices\" [ 0 1 2 3  1 4 3 5 ]");
  CHECK(two.ok);
  CHECK_EQ(two.geometry.mesh.counts.size(), size_t(2));
}

TEST(LoopSubdivisionIsAMeshWithTheLoopScheme) {
  const Built b = Build(std::string("Shape \"loopsubdiv\" \"integer levels\" 2 ") + kTriangle);
  CHECK(b.ok);
  CHECK(b.geometry.mesh.loop_subdivision);
  CHECK_EQ(b.geometry.mesh.counts.size(), size_t(1));
  CHECK(b.problems.empty());  // levels is read, not reported
  CHECK(!Build("Shape \"loopsubdiv\" \"point3 P\" [ 0 0 0 1 0 0 0 1 0 ]").ok);  // needs indices
}

TEST(LoopSubdivisionFacesAgainstItsWinding) {
  // pbrt's refined vertex normals point away from the winding normal, and the
  // triangles' geometric normals follow them; ReverseOrientation negates them.
  const Built b = Build(std::string("Shape \"loopsubdiv\" ") + kTriangle);
  CHECK(b.ok);
  CHECK(b.geometry.mesh.left_handed);
  CHECK(b.geometry.mesh.normals.empty());
  const Built reversed = Build(std::string("ReverseOrientation Shape \"loopsubdiv\" ") + kTriangle);
  CHECK(reversed.ok);
  CHECK(!reversed.geometry.mesh.left_handed);
}

// ---------------------------------------------------------------------------
// Quadrics

TEST(AFullSphereIsAGprim) {
  const Built b = Build("Scale 1 2 3 Shape \"sphere\" \"float radius\" 2");
  CHECK(b.ok);
  CHECK(b.geometry.kind == ShapeGeometry::Kind::kSphere);
  CHECK_NEAR(b.geometry.sphere_radius, 2, 0);
  CHECK(!b.geometry.tessellated);
  // The defaults are the unit sphere; a zmax at or beyond the radius is full.
  CHECK(Build("Shape \"sphere\" \"float zmax\" 5 \"float phimax\" 400").geometry.kind ==
        ShapeGeometry::Kind::kSphere);
}

TEST(APartialOrReversedSphereIsATessellatedMesh) {
  for (const char* text : {"Shape \"sphere\" \"float zmax\" 0.5", "Shape \"sphere\" \"float zmin\" -0.5",
                           "Shape \"sphere\" \"float phimax\" 270",
                           "ReverseOrientation Shape \"sphere\""}) {
    const Built b = Build(text);
    CHECK(b.ok);
    CHECK(b.geometry.kind == ShapeGeometry::Kind::kMesh);
    CHECK(b.geometry.tessellated);
    CHECK(!b.geometry.mesh.counts.empty());
  }
}

TEST(SphereTessellationIsOutwardOnTheSphereWithUnitNormals) {
  const Built b = Build("ReverseOrientation Shape \"sphere\" \"float radius\" 2");
  const MeshGeometry& m = b.geometry.mesh;
  CHECK(m.left_handed);  // reversed: normals point inward
  for (size_t i = 0; i < m.points.size(); ++i) {
    const auto& p = m.points[i];
    CHECK_NEAR(std::sqrt(static_cast<double>(p[0]) * p[0] + static_cast<double>(p[1]) * p[1] +
                         static_cast<double>(p[2]) * p[2]),
               2, 1e-5);
    const auto& n = m.normals[i];
    CHECK_NEAR(std::sqrt(static_cast<double>(n[0]) * n[0] + static_cast<double>(n[1]) * n[1] +
                         static_cast<double>(n[2]) * n[2]),
               1, 1e-5);
    // Reversed: the normal is the inward one.
    CHECK_NEAR(static_cast<double>(n[0]) * p[0] + static_cast<double>(n[1]) * p[1] +
                   static_cast<double>(n[2]) * p[2],
               -2, 1e-5);
  }
  // The winding is outward (the mesh is flagged left-handed to face inward).
  MeshGeometry outward = m;
  outward.left_handed = false;
  CHECK(AllFacesFace(outward, [](Vec3 c) { return c; }));
  // Poles are triangles, the rest quads.
  int triangles = 0, quads = 0;
  for (int c : m.counts) (c == 3 ? triangles : quads) += 1;
  CHECK_EQ(triangles, 2 * 64);
  CHECK_EQ(quads, 64 * 30);
}

TEST(AHemisphereStaysInItsZRangeWithUvs) {
  const Built b = Build("Shape \"sphere\" \"float zmax\" 0");
  const MeshGeometry& m = b.geometry.mesh;
  CHECK(!m.left_handed);
  CHECK(AllFacesFace(m, [](Vec3 c) { return c; }));
  float min_u = 1, max_u = 0, min_v = 1, max_v = 0;
  for (size_t i = 0; i < m.points.size(); ++i) {
    CHECK(m.points[i][2] <= 1e-6f);
    min_u = std::min(min_u, m.uvs[i][0]);
    max_u = std::max(max_u, m.uvs[i][0]);
    min_v = std::min(min_v, m.uvs[i][1]);
    max_v = std::max(max_v, m.uvs[i][1]);
  }
  CHECK_NEAR(min_u, 0, 1e-6);
  CHECK_NEAR(max_u, 1, 1e-6);
  CHECK_NEAR(min_v, 0, 1e-6);  // v runs from zmin to zmax
  CHECK_NEAR(max_v, 1, 1e-6);
}

TEST(APartialSphereCoversOnlyPhiMax) {
  const Built b = Build("Shape \"sphere\" \"float phimax\" 90");
  for (const auto& p : b.geometry.mesh.points) {
    CHECK(p[0] >= -1e-6f);
    CHECK(p[1] >= -1e-6f);
  }
}

TEST(InvalidQuadricsAreDropped) {
  CHECK(!Build("Shape \"sphere\" \"float radius\" -1").ok);
  CHECK(!Build("Shape \"sphere\" \"float phimax\" 0").ok);
  CHECK(!Build("Shape \"sphere\" \"float zmin\" 0.5 \"float zmax\" 0.5").ok);
  CHECK(!Build("Shape \"cylinder\" \"float zmin\" 1 \"float zmax\" 1").ok);
  CHECK(!Build("Shape \"disk\" \"float innerradius\" 2").ok);
}

TEST(ACylinderIsAnOpenTubeFacingOutward) {
  const Built b = Build("Shape \"cylinder\" \"float radius\" 0.5 \"float zmin\" -2 \"float zmax\" 3");
  CHECK(b.ok);
  CHECK(b.geometry.tessellated);
  const MeshGeometry& m = b.geometry.mesh;
  CHECK_EQ(m.counts.size(), size_t(64));  // one quad per segment, no caps
  for (const auto& p : m.points) {
    CHECK_NEAR(std::sqrt(static_cast<double>(p[0]) * p[0] + static_cast<double>(p[1]) * p[1]), 0.5,
               1e-6);
    CHECK(p[2] == -2.0f || p[2] == 3.0f);
  }
  CHECK(!m.left_handed);
  CHECK(AllFacesFace(m, [](Vec3 c) { return Vec3{c[0], c[1], 0}; }));
  CHECK_EQ(m.normals.size(), m.points.size());
  // zmin and zmax may come in either order.
  CHECK(Build("Shape \"cylinder\" \"float zmin\" 3 \"float zmax\" -2").ok);
}

TEST(APartialCylinderUsesFewerSegments) {
  const Built b = Build("Shape \"cylinder\" \"float phimax\" 180");
  CHECK_EQ(b.geometry.mesh.counts.size(), size_t(32));
}

TEST(ADiskFacesPlusZAtItsHeight) {
  const Built b = Build("Shape \"disk\" \"float height\" 2 \"float radius\" 3");
  CHECK(b.ok);
  const MeshGeometry& m = b.geometry.mesh;
  for (const auto& p : m.points) CHECK_NEAR(p[2], 2, 0);
  CHECK(AllFacesFace(m, [](Vec3) { return Vec3{0, 0, 1}; }));
  for (int c : m.counts) CHECK_EQ(c, 3);  // a fan around the centre
  CHECK_EQ(m.counts.size(), size_t(64));
  // Reversed: left-handed.
  CHECK(Build("ReverseOrientation Shape \"disk\"").geometry.mesh.left_handed);
}

TEST(ARingDiskHasQuads) {
  const Built b = Build("Shape \"disk\" \"float radius\" 3 \"float innerradius\" 1 \"float phimax\" 90");
  const MeshGeometry& m = b.geometry.mesh;
  CHECK_EQ(m.counts.size(), size_t(16));
  for (int c : m.counts) CHECK_EQ(c, 4);
  CHECK(AllFacesFace(m, [](Vec3) { return Vec3{0, 0, 1}; }));
  float rmin = 10, rmax = 0;
  for (const auto& p : m.points) {
    const float r = std::sqrt(p[0] * p[0] + p[1] * p[1]);
    rmin = std::min(rmin, r);
    rmax = std::max(rmax, r);
  }
  CHECK_NEAR(rmin, 1, 1e-5);
  CHECK_NEAR(rmax, 3, 1e-5);
}

// ---------------------------------------------------------------------------
// Curves

TEST(ABezierCurveBecomesCubicBasisCurves) {
  const Built b = Build(
      "Shape \"curve\" \"point3 P\" [ 0 0 0  1 0 0  2 1 0  3 1 0  4 1 0  5 0 0  6 0 0 ]\n"
      "  \"float width0\" 0.2 \"float width1\" 0.1 \"string type\" \"cylinder\"");
  CHECK(b.ok);
  CHECK(b.geometry.kind == ShapeGeometry::Kind::kCurves);
  const CurvesGeometry& c = b.geometry.curves;
  CHECK(!c.bspline);
  CHECK_EQ(c.points.size(), size_t(7));
  CHECK_EQ(c.widths.size(), size_t(3));  // one per segment end: two segments
  CHECK_NEAR(c.widths[0], 0.2, 1e-6);
  CHECK_NEAR(c.widths[1], 0.15, 1e-6);
  CHECK_NEAR(c.widths[2], 0.1, 1e-6);
  CHECK(b.problems.empty());
}

TEST(ACurveWithOneWidthHasConstantWidth) {
  const Built b = Build(
      "Shape \"curve\" \"point3 P\" [ 0 0 0 1 0 0 2 0 0 3 0 0 ] \"float width\" 0.3 "
      "\"string basis\" \"bspline\"");
  CHECK(b.ok);
  CHECK(b.geometry.curves.bspline);
  CHECK_EQ(b.geometry.curves.widths.size(), size_t(1));
  CHECK_NEAR(b.geometry.curves.widths[0], 0.3, 1e-6);
  // The default type (flat) has no UsdGeom equivalent and is recorded.
  CHECK_EQ(b.dropped.size(), size_t(1));
}

TEST(CurvesUsdGeomCannotRepresentAreDropped) {
  CHECK(!Build("Shape \"curve\" \"point3 P\" [ 0 0 0 1 0 0 2 0 0 3 0 0 ] \"integer degree\" 2").ok);
  CHECK(!Build("Shape \"curve\" \"point3 P\" [ 0 0 0 1 0 0 2 0 0 ]").ok);  // 3 points
  CHECK(!Build("Shape \"curve\" \"point3 P\" [ 0 0 0 1 0 0 2 0 0 3 0 0 4 0 0 ]").ok);  // bezier 5
  CHECK(!Build("Shape \"curve\" \"point3 P\" [ 0 0 0 1 0 0 2 0 0 3 0 0 ] \"string basis\" \"x\"").ok);
}

TEST(CurveNormalsNeedOnePerSegmentEnd) {
  const Built b = Build(
      "Shape \"curve\" \"point3 P\" [ 0 0 0 1 0 0 2 0 0 3 0 0 ] \"normal N\" [ 0 1 0 0 1 0 ] "
      "\"string type\" \"ribbon\"");
  CHECK(b.ok);
  CHECK_EQ(b.geometry.curves.normals.size(), size_t(2));
  const Built bad = Build(
      "Shape \"curve\" \"point3 P\" [ 0 0 0 1 0 0 2 0 0 3 0 0 ] \"normal N\" [ 0 1 0 ]");
  CHECK(bad.ok);
  CHECK(bad.geometry.curves.normals.empty());
}

// ---------------------------------------------------------------------------
// plymesh

namespace {

const char* kAsciiPly =
    "ply\nformat ascii 1.0\nelement vertex 4\n"
    "property float x\nproperty float y\nproperty float z\n"
    "property float nx\nproperty float ny\nproperty float nz\n"
    "property float u\nproperty float v\n"
    "element face 1\nproperty list uchar int vertex_indices\nend_header\n"
    "0 0 0 0 0 1 0 0\n1 0 0 0 0 1 1 0\n1 1 0 0 0 1 1 1\n0 1 0 0 0 1 0 1\n"
    "4 0 1 2 3\n";

GeometryOptions PlyOptions(int* reads = nullptr) {
  GeometryOptions options;
  options.root_dir = "root";
  FileReader inner = MemoryReader({{"models/quad.ply", kAsciiPly}, {"root/other.ply", kAsciiPly}});
  options.reader = [inner, reads](const std::string& path, std::string* bytes, std::string* error) {
    const bool ok = inner(path, bytes, error);
    if (ok && reads) ++*reads;
    return ok;
  };
  return options;
}

}  // namespace

TEST(APlyMeshKeepsQuadsNormalsAndUvsPerCorner) {
  const SceneDescription scene =
      ParseOk("WorldBegin\nShape \"plymesh\" \"string filename\" \"quad.ply\"\n");
  Shape shape = scene.shapes[0];
  shape.base_dir = "models";
  Problems problems;
  std::vector<Dropped> dropped;
  GeometryReport report{&problems, &dropped};
  GeometryBuilder builder(PlyOptions());
  ShapeGeometry g;
  CHECK(builder.Build(shape, &report, &g));
  const MeshGeometry& m = g.mesh;
  CHECK_EQ(g.label, std::string("quad"));
  CHECK_EQ(m.counts.size(), size_t(1));
  CHECK_EQ(m.counts[0], 4);
  CHECK_EQ(m.points.size(), size_t(4));
  CHECK_EQ(m.normals.size(), size_t(4));
  CHECK(m.normals_per_corner);
  CHECK_EQ(m.uvs.size(), size_t(4));
  CHECK(m.uvs_per_corner);
  CHECK(!m.left_handed);
  CHECK(problems.empty());
}

TEST(APlyFileIsReadOnceAndFoundNextToTheRootToo) {
  int reads = 0;
  GeometryBuilder builder(PlyOptions(&reads));
  Problems problems;
  std::vector<Dropped> dropped;
  GeometryReport report{&problems, &dropped};
  const SceneDescription scene = ParseOk(
      "WorldBegin\nShape \"plymesh\" \"string filename\" \"quad.ply\"\n"
      "Shape \"plymesh\" \"string filename\" \"quad.ply\"\n"
      "Shape \"plymesh\" \"string filename\" \"other.ply\"\n");
  std::vector<Shape> shapes = scene.shapes;
  for (Shape& s : shapes) s.base_dir = "models";
  ShapeGeometry g;
  CHECK(builder.Build(shapes[0], &report, &g));
  CHECK(builder.Build(shapes[1], &report, &g));
  CHECK_EQ(reads, 1);
  CHECK(builder.Build(shapes[2], &report, &g));  // models/other.ply is missing, root/other.ply is there
  CHECK_EQ(reads, 2);
}

TEST(APlyShapeThatCannotBeReadIsDropped) {
  Built none = Build("Shape \"plymesh\" \"string filename\" \"quad.ply\"");  // no reader
  CHECK(!none.ok);
  GeometryOptions options = PlyOptions();
  const Built missing = Build("Shape \"plymesh\" \"string filename\" \"gone.ply\"", options);
  CHECK(!missing.ok);
  CHECK(!MessageContains(missing.problems, "gone"));
  CHECK(!Build("Shape \"plymesh\"", options).ok);
  GeometryOptions bad;
  bad.reader = MemoryReader({{"junk.ply", "this is not a ply file"}});
  CHECK(!Build("Shape \"plymesh\" \"string filename\" \"junk.ply\"", bad).ok);
}

TEST(AReversedPlyMeshIsLeftHanded) {
  const SceneDescription scene = ParseOk(
      "WorldBegin\nReverseOrientation\nShape \"plymesh\" \"string filename\" \"quad.ply\"\n");
  Shape shape = scene.shapes[0];
  shape.base_dir = "models";
  Problems problems;
  GeometryReport report{&problems, nullptr};
  GeometryBuilder builder(PlyOptions());
  ShapeGeometry g;
  CHECK(builder.Build(shape, &report, &g));
  CHECK(g.mesh.left_handed);
  CHECK_NEAR(g.mesh.normals[0][2], -1, 0);
}

// ---------------------------------------------------------------------------
// Shape displacement (pbrt-v4 reads it on plymesh shapes only)

namespace {

const char* kPlyNoUv =
    "ply\nformat ascii 1.0\nelement vertex 3\n"
    "property float x\nproperty float y\nproperty float z\n"
    "element face 1\nproperty list uchar int vertex_indices\nend_header\n"
    "0 0 0\n1 0 0\n0 1 0\n3 0 1 2\n";

// Builds the first shape of "WorldBegin <text>" with quad.ply (uvs) and
// bare.ply (no uvs) readable.
Built BuildPly(const std::string& text) {
  GeometryOptions options;
  options.reader = MemoryReader({{"quad.ply", kAsciiPly}, {"bare.ply", kPlyNoUv}});
  return Build(text, options);
}

}  // namespace

TEST(APlyMeshDisplacementKeepsTheTextureNameAndEdgeLength) {
  const Built b = BuildPly(
      "Shape \"plymesh\" \"string filename\" \"quad.ply\" \"texture displacement\" \"bumps\" "
      "\"float edgelength\" 0.25");
  CHECK(b.ok);
  CHECK_EQ(b.geometry.displacement_texture, std::string("bumps"));
  CHECK_NEAR(b.geometry.edge_length, 0.25, 0);
  CHECK(b.geometry.displacement_line > 0);
  // Not refined or moved here: the mesh is the file's and stays a polygon mesh.
  CHECK_EQ(b.geometry.mesh.points.size(), size_t(4));
  CHECK(!b.geometry.mesh.loop_subdivision);
  CHECK(b.problems.empty());
}

TEST(AShapeDisplacementWithoutEdgeLengthUsesPbrtsDefaultOfOne) {
  const Built b = BuildPly(
      "Shape \"plymesh\" \"string filename\" \"quad.ply\" \"texture displacement\" \"bumps\"");
  CHECK(b.ok);
  CHECK_EQ(b.geometry.displacement_texture, std::string("bumps"));
  CHECK_NEAR(b.geometry.edge_length, 1, 0);
  CHECK(b.problems.empty());
  // edgelength alone is read (pbrt reads it whether or not it displaces).
  const Built plain =
      BuildPly("Shape \"plymesh\" \"string filename\" \"quad.ply\" \"float edgelength\" 0.5");
  CHECK(plain.ok);
  CHECK(plain.geometry.displacement_texture.empty());
  CHECK(plain.problems.empty());
}

TEST(AShapeDisplacementNeedsUvsAPositiveEdgeLengthAndATexture) {
  const Built bare = BuildPly(
      "Shape \"plymesh\" \"string filename\" \"bare.ply\" \"texture displacement\" \"bumps\"");
  CHECK(bare.ok);  // the mesh is kept, not displaced
  CHECK(bare.geometry.displacement_texture.empty());
  CHECK(MessageContains(bare.problems, "texture coordinates"));
  const Built zero = BuildPly(
      "Shape \"plymesh\" \"string filename\" \"quad.ply\" \"texture displacement\" \"bumps\" "
      "\"float edgelength\" 0");
  CHECK_EQ(zero.geometry.displacement_texture, std::string("bumps"));
  CHECK_NEAR(zero.geometry.edge_length, 0, 0);
  CHECK(MessageContains(zero.problems, "edgelength"));
  const Built constant = BuildPly(
      "Shape \"plymesh\" \"string filename\" \"quad.ply\" \"float displacement\" 0.1");
  CHECK(constant.ok);
  CHECK(constant.geometry.displacement_texture.empty());
  CHECK(MessageContains(constant.problems, "not a float texture"));
}

TEST(OtherShapesIgnoreADisplacementAsPbrtDoes) {
  const Built loop = Build(std::string("Shape \"loopsubdiv\" ") + kTriangle +
                           " \"texture displacement\" \"bumps\" \"float edgelength\" 0.1");
  CHECK(loop.ok);
  CHECK(loop.geometry.mesh.loop_subdivision);
  CHECK(loop.geometry.displacement_texture.empty());
  CHECK(MessageContains(loop.problems, "displaces only plymesh"));
  CHECK_EQ(loop.dropped.size(), size_t(2));  // displacement and edgelength
  const Built tri = Build(std::string("Shape \"trianglemesh\" ") + kTriangle +
                          " \"texture displacement\" \"bumps\"");
  CHECK(tri.ok);
  CHECK(tri.geometry.displacement_texture.empty());
  CHECK(MessageContains(tri.problems, "displaces only plymesh"));
}

// ---------------------------------------------------------------------------
// Everything else

TEST(UnknownAndUnsupportedShapesAreDropped) {
  const Built unknown = Build("Shape \"teapot\"");
  CHECK(!unknown.ok);
  CHECK(!MessageContains(unknown.problems, "teapot"));
  const Built cone = Build("Shape \"cone\"");
  CHECK(!cone.ok);
  CHECK(MessageContains(cone.problems, "cone"));
}

int main() { return RUN_ALL_TESTS(); }
