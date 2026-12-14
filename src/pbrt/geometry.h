// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// pbrt shapes as meshes, spheres and curves, in the shape's own object space.
// pbrt's conventions (winding, normals, ReverseOrientation) are resolved here
// into what UsdGeom needs. No OpenUSD here.

#ifndef USD_PBRT_GEOMETRY_H
#define USD_PBRT_GEOMETRY_H

#include <array>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "pbrt/paths.h"
#include "pbrt/scene.h"
#include "usd_scene_import/io/mesh.h"
#include "usd_scene_import/io/problems.h"

namespace usd_pbrt {

// A polygon mesh as UsdGeomMesh stores it. Normals and uvs are per vertex
// unless the matching flag says per face corner.
struct MeshGeometry {
  std::vector<std::array<float, 3>> points;
  std::vector<int> counts;
  std::vector<int> indices;
  std::vector<std::array<float, 3>> normals;
  bool normals_per_corner = false;
  std::vector<std::array<float, 2>> uvs;
  bool uvs_per_corner = false;
  // UsdGeom orientation: leftHanded flips the front face of the winding.
  bool left_handed = false;
  // Authored with the Loop subdivision scheme.
  bool loop_subdivision = false;
};

// One cubic curve (a Bezier or B-spline control polygon).
struct CurvesGeometry {
  bool bspline = false;
  std::vector<std::array<float, 3>> points;
  // One width: constant. Otherwise one per segment end ("varying").
  std::vector<float> widths;
  std::vector<std::array<float, 3>> normals;  // per segment end, may be empty
};

struct ShapeGeometry {
  enum class Kind { kMesh, kSphere, kCurves };
  Kind kind = Kind::kMesh;
  MeshGeometry mesh;
  double sphere_radius = 1;  // kSphere: a full sphere centred at the origin
  CurvesGeometry curves;
  // A readable base for the prim name (the file name of a plymesh, else the
  // shape type); the author step makes it a unique valid name.
  std::string label;
  // True when the shape is authored as a mesh although UsdGeom has a gprim
  // for it, or as a mesh approximating a curved shape.
  bool tessellated = false;
  // pbrt's shape displacement (plymesh only): the float texture named by the
  // shape's `displacement` (empty: not displaced), the line of that parameter,
  // and `edgelength`, the longest edge pbrt leaves before displacing, in
  // world units (0: not usable).
  std::string displacement_texture;
  int displacement_line = 0;
  double edge_length = 0;
};

// Where the converter reports what it cannot carry over.
struct GeometryReport {
  usd_scene_import::Problems* problems = nullptr;
  std::vector<Dropped>* dropped = nullptr;
  // Approximations that were made (recorded in the layer note, a plain warning).
  std::vector<Dropped>* approximated = nullptr;
  void Drop(int line, const std::string& what);
  void Note(int line, const std::string& what);
};

struct GeometryOptions {
  FileReader reader;     // opens plymesh files; empty: plymesh shapes are dropped
  std::string root_dir;  // second place relative file names are looked for
};

class GeometryBuilder {
 public:
  explicit GeometryBuilder(GeometryOptions options) : options_(std::move(options)) {}

  // Converts a shape. Returns false when the shape is dropped (with a warning
  // in `report`). `shape.reverse_orientation` and the transform's handedness
  // are folded into orientation and normals (see the README for the rules).
  bool Build(const Shape& shape, GeometryReport* report, ShapeGeometry* out);

 private:
  GeometryOptions options_;
  std::map<std::string, usd_scene_import::MeshData> ply_cache_;
};

// Tessellations (exposed for tests). Angles in radians; the winding of every
// face is counterclockwise seen from the outside (the side pbrt calls the
// front before ReverseOrientation).
MeshGeometry TessellateSphere(double radius, double zmin, double zmax, double phimax);
MeshGeometry TessellateCylinder(double radius, double zmin, double zmax, double phimax);
MeshGeometry TessellateDisk(double height, double radius, double inner_radius, double phimax);

// Sets `mesh->left_handed` (and negates normals for `reverse`) as described
// in the README: with shading normals the winding is turned to face them,
// without them ReverseOrientation alone decides.
void ResolveOrientation(MeshGeometry* mesh, bool reverse);

}  // namespace usd_pbrt

#endif  // USD_PBRT_GEOMETRY_H
