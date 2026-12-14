// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0

#include "pbrt/geometry.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <set>
#include <string_view>
#include <utility>

#include "usd_scene_import/io/file_read.h"
#include "usd_scene_import/io/math.h"
#include "usd_scene_import/io/mesh_file.h"

namespace usd_pbrt {

namespace {

using usd_scene_import::kPi;
using Vec3f = std::array<float, 3>;

double Clamp(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }

bool Finite(double v) { return std::isfinite(v); }

// Newell's normal of a polygon (counterclockwise winding gives the normal
// UsdGeom calls the front for a right-handed mesh).
std::array<double, 3> NewellNormal(const std::vector<Vec3f>& points, const int* corners,
                                   int count) {
  std::array<double, 3> n{0, 0, 0};
  for (int k = 0; k < count; ++k) {
    const Vec3f& a = points[static_cast<size_t>(corners[k])];
    const Vec3f& b = points[static_cast<size_t>(corners[(k + 1) % count])];
    n[0] += (static_cast<double>(a[1]) - b[1]) * (static_cast<double>(a[2]) + b[2]);
    n[1] += (static_cast<double>(a[2]) - b[2]) * (static_cast<double>(a[0]) + b[0]);
    n[2] += (static_cast<double>(a[0]) - b[0]) * (static_cast<double>(a[1]) + b[1]);
  }
  return n;
}

// One vertex of a parametric grid.
struct GridVertex {
  Vec3f position;
  Vec3f normal;
  std::array<float, 2> uv;
};

// A (nu + 1) x (nv + 1) grid of vertices, one quad per cell, wound
// (i, j), (i + 1, j), (i + 1, j + 1), (i, j + 1). A quad with coincident
// neighbours (a pole, a disk centre) loses the repeated vertex and becomes a
// triangle. Seam vertices are duplicated so uvs stay continuous.
template <typename VertexFn>
MeshGeometry BuildGrid(int nu, int nv, bool with_normals, VertexFn vertex) {
  MeshGeometry mesh;
  mesh.points.reserve(static_cast<size_t>((nu + 1) * (nv + 1)));
  mesh.uvs.reserve(mesh.points.capacity());
  for (int j = 0; j <= nv; ++j) {
    for (int i = 0; i <= nu; ++i) {
      const GridVertex v = vertex(i, j);
      mesh.points.push_back(v.position);
      mesh.uvs.push_back(v.uv);
      if (with_normals) mesh.normals.push_back(v.normal);
    }
  }
  auto index = [&](int i, int j) { return j * (nu + 1) + i; };
  for (int j = 0; j < nv; ++j) {
    for (int i = 0; i < nu; ++i) {
      const int quad[4] = {index(i, j), index(i + 1, j), index(i + 1, j + 1), index(i, j + 1)};
      int kept[4];
      int n = 0;
      for (int k = 0; k < 4; ++k) {
        if (n > 0 && mesh.points[static_cast<size_t>(kept[n - 1])] ==
                         mesh.points[static_cast<size_t>(quad[k])])
          continue;
        kept[n++] = quad[k];
      }
      if (n > 1 && mesh.points[static_cast<size_t>(kept[n - 1])] ==
                       mesh.points[static_cast<size_t>(kept[0])])
        --n;
      if (n < 3) continue;
      mesh.counts.push_back(n);
      for (int k = 0; k < n; ++k) mesh.indices.push_back(kept[k]);
    }
  }
  return mesh;
}

int SegmentCount(double fraction_of_turn, int per_turn) {
  return std::max(3, static_cast<int>(std::ceil(per_turn * fraction_of_turn - 1e-9)));
}

// Parameter lookups that remember which names were read.
class Params {
 public:
  explicit Params(const ParamList& list) : list_(list) {}

  const std::vector<double>* Numbers(const char* name,
                                     std::initializer_list<std::string_view> types) {
    used_.insert(name);
    return list_.Numbers(name, types);
  }
  double Float(const char* name, double fallback) {
    used_.insert(name);
    return list_.Float(name, fallback);
  }
  int Int(const char* name, int fallback) {
    used_.insert(name);
    return list_.Int(name, fallback);
  }
  std::string String(const char* name, const std::string& fallback) {
    used_.insert(name);
    return list_.String(name, fallback);
  }
  bool Has(const char* name) {
    used_.insert(name);
    return list_.FindAny(name) != nullptr;
  }
  const Param* Find(const char* name, std::initializer_list<std::string_view> types) {
    used_.insert(name);
    return list_.Find(name, types);
  }
  // Parameter names pbrt-v4 defines for shapes: reported by name when unused.
  void ReportUnused(int line, GeometryReport* report) const {
    static const std::set<std::string> known = {
        "P", "N", "S", "uv", "indices", "faceIndices", "alpha", "emission", "radius", "zmin",
        "zmax", "phimax", "height", "innerradius", "filename", "displacement", "edgelength",
        "levels", "type", "basis", "degree", "width", "width0", "width1", "splitdepth"};
    bool unknown = false;
    for (const Param& p : list_.items()) {
      if (used_.count(p.name)) continue;
      // `alpha` belongs to the shape's material (the author step reads it).
      if (p.name == "alpha") continue;
      if (p.name == "displacement" || p.name == "edgelength")
        report->Drop(line, "shape parameter " + p.name + " is not used: pbrt displaces only "
                           "plymesh shapes, by a float texture; ignored, as in pbrt");
      else if (known.count(p.name))
        report->Drop(line, "shape parameter " + p.name + " is not supported; ignored");
      else
        unknown = true;
    }
    if (unknown) report->Drop(line, "a shape parameter this reader does not know is ignored");
  }

 private:
  const ParamList& list_;
  std::set<std::string> used_;
};

bool ToPoints(const std::vector<double>& v, std::vector<Vec3f>* out) {
  if (v.empty() || v.size() % 3 != 0) return false;
  out->reserve(v.size() / 3);
  for (size_t i = 0; i < v.size(); i += 3) {
    if (!Finite(v[i]) || !Finite(v[i + 1]) || !Finite(v[i + 2])) return false;
    out->push_back({static_cast<float>(v[i]), static_cast<float>(v[i + 1]),
                    static_cast<float>(v[i + 2])});
  }
  return true;
}

bool ToIndices(const std::vector<double>& v, size_t vertex_count, std::vector<int>* out) {
  out->reserve(v.size());
  for (double d : v) {
    if (!(d >= 0) || d >= static_cast<double>(vertex_count) || d != std::floor(d)) return false;
    out->push_back(static_cast<int>(d));
  }
  return true;
}

// Optional per-vertex normals and uvs of a mesh shape; a wrong count drops the
// attribute with a warning.
void ReadVertexAttributes(Params* params, int line, GeometryReport* report, MeshGeometry* mesh) {
  const size_t n = mesh->points.size();
  if (const std::vector<double>* v = params->Numbers("N", {"normal"})) {
    if (v->size() == n * 3) {
      for (size_t i = 0; i < n; ++i)
        mesh->normals.push_back({static_cast<float>((*v)[3 * i]),
                                 static_cast<float>((*v)[3 * i + 1]),
                                 static_cast<float>((*v)[3 * i + 2])});
    } else {
      report->Drop(line, "shape normals N do not match the number of points; ignored");
    }
  }
  if (const std::vector<double>* v = params->Numbers("uv", {"point2", "float"})) {
    if (v->size() == n * 2) {
      for (size_t i = 0; i < n; ++i)
        mesh->uvs.push_back({static_cast<float>((*v)[2 * i]), static_cast<float>((*v)[2 * i + 1])});
    } else {
      report->Drop(line, "shape uv does not match the number of points; ignored");
    }
  }
}

}  // namespace

void GeometryReport::Drop(int line, const std::string& what) {
  if (dropped) dropped->push_back({line, what});
  usd_scene_import::AddDropped(problems, line, what);
}

void GeometryReport::Note(int line, const std::string& what) {
  if (approximated) approximated->push_back({line, what});
  usd_scene_import::AddWarning(problems, line, what);
}

void ResolveOrientation(MeshGeometry* mesh, bool reverse) {
  if (reverse)
    for (auto& n : mesh->normals) n = {-n[0], -n[1], -n[2]};
  if (mesh->normals.empty()) {
    mesh->left_handed = reverse;
    return;
  }
  // pbrt turns the geometric normal of a triangle towards its shading normals
  // (which ReverseOrientation has negated). Match that per mesh: the winding
  // faces the shading normals on balance.
  double agree = 0;
  size_t corner = 0;
  for (size_t f = 0; f < mesh->counts.size(); ++f) {
    const int count = mesh->counts[f];
    const std::array<double, 3> w = NewellNormal(mesh->points, &mesh->indices[corner], count);
    std::array<double, 3> s{0, 0, 0};
    for (int k = 0; k < count; ++k) {
      const size_t idx = mesh->normals_per_corner
                             ? corner + static_cast<size_t>(k)
                             : static_cast<size_t>(mesh->indices[corner + static_cast<size_t>(k)]);
      for (int c = 0; c < 3; ++c) s[static_cast<size_t>(c)] += mesh->normals[idx][static_cast<size_t>(c)];
    }
    agree += w[0] * s[0] + w[1] * s[1] + w[2] * s[2];
    corner += static_cast<size_t>(count);
  }
  mesh->left_handed = agree == 0 ? reverse : agree < 0;
}

MeshGeometry TessellateSphere(double radius, double zmin, double zmax, double phimax) {
  const double lo = Clamp(std::min(zmin, zmax), -radius, radius);
  const double hi = Clamp(std::max(zmin, zmax), -radius, radius);
  const double theta_lo = std::acos(Clamp(lo / radius, -1, 1));  // theta at zmin
  const double theta_hi = std::acos(Clamp(hi / radius, -1, 1));  // theta at zmax
  const int nu = SegmentCount(phimax / (2 * kPi), 64);
  const int nv = std::max(2, static_cast<int>(std::ceil(32 * (theta_lo - theta_hi) / kPi - 1e-9)));
  return BuildGrid(nu, nv, true, [&](int i, int j) {
    const double u = static_cast<double>(i) / nu;
    const double v = static_cast<double>(j) / nv;
    const double theta = theta_lo + v * (theta_hi - theta_lo);
    const double phi = u * phimax;
    const double s = std::sin(theta);
    const bool pole = std::fabs(s) < 1e-12;
    const double rho = pole ? 0.0 : radius * s;
    const double z = pole ? (std::cos(theta) > 0 ? radius : -radius) : radius * std::cos(theta);
    GridVertex g;
    g.position = {static_cast<float>(rho * std::cos(phi)), static_cast<float>(rho * std::sin(phi)),
                  static_cast<float>(z)};
    g.normal = {static_cast<float>(g.position[0] / radius), static_cast<float>(g.position[1] / radius),
                static_cast<float>(g.position[2] / radius)};
    g.uv = {static_cast<float>(u), static_cast<float>(v)};
    return g;
  });
}

MeshGeometry TessellateCylinder(double radius, double zmin, double zmax, double phimax) {
  const double lo = std::min(zmin, zmax), hi = std::max(zmin, zmax);
  const int nu = SegmentCount(phimax / (2 * kPi), 64);
  return BuildGrid(nu, 1, true, [&](int i, int j) {
    const double u = static_cast<double>(i) / nu;
    const double phi = u * phimax;
    const double c = std::cos(phi), s = std::sin(phi);
    GridVertex g;
    g.position = {static_cast<float>(radius * c), static_cast<float>(radius * s),
                  static_cast<float>(j == 0 ? lo : hi)};
    g.normal = {static_cast<float>(c), static_cast<float>(s), 0.0f};
    g.uv = {static_cast<float>(u), static_cast<float>(j)};
    return g;
  });
}

MeshGeometry TessellateDisk(double height, double radius, double inner_radius, double phimax) {
  const int nu = SegmentCount(phimax / (2 * kPi), 64);
  return BuildGrid(nu, 1, false, [&](int i, int j) {
    const double u = static_cast<double>(i) / nu;
    const double phi = u * phimax;
    const double rho = j == 0 ? radius : inner_radius;
    GridVertex g;
    g.position = {static_cast<float>(rho * std::cos(phi)), static_cast<float>(rho * std::sin(phi)),
                  static_cast<float>(height)};
    g.normal = {0, 0, 1};
    g.uv = {static_cast<float>(u), static_cast<float>(j)};
    return g;
  });
}

namespace {

bool BuildTriangleMesh(const Shape& shape, GeometryReport* report, ShapeGeometry* out) {
  Params params(shape.params);
  const std::vector<double>* p = params.Numbers("P", {"point3"});
  MeshGeometry mesh;
  if (!p || !ToPoints(*p, &mesh.points)) {
    report->Drop(shape.line, "a trianglemesh without valid point3 P is dropped");
    return false;
  }
  const std::vector<double>* idx = params.Numbers("indices", {"integer"});
  if (idx) {
    if (idx->size() % 3 != 0 || idx->empty() || !ToIndices(*idx, mesh.points.size(), &mesh.indices)) {
      report->Drop(shape.line, "a trianglemesh with invalid indices is dropped");
      return false;
    }
  } else if (mesh.points.size() == 3) {
    mesh.indices = {0, 1, 2};
  } else {
    report->Drop(shape.line, "a trianglemesh without indices and not exactly three points is dropped");
    return false;
  }
  mesh.counts.assign(mesh.indices.size() / 3, 3);
  ReadVertexAttributes(&params, shape.line, report, &mesh);
  params.ReportUnused(shape.line, report);
  ResolveOrientation(&mesh, shape.reverse_orientation);
  out->kind = ShapeGeometry::Kind::kMesh;
  out->mesh = std::move(mesh);
  out->label = "trianglemesh";
  return true;
}

bool BuildBilinearMesh(const Shape& shape, GeometryReport* report, ShapeGeometry* out) {
  Params params(shape.params);
  const std::vector<double>* p = params.Numbers("P", {"point3"});
  MeshGeometry mesh;
  if (!p || !ToPoints(*p, &mesh.points)) {
    report->Drop(shape.line, "a bilinearmesh without valid point3 P is dropped");
    return false;
  }
  std::vector<int> patches;
  const std::vector<double>* idx = params.Numbers("indices", {"integer"});
  if (idx) {
    if (idx->size() % 4 != 0 || idx->empty() || !ToIndices(*idx, mesh.points.size(), &patches)) {
      report->Drop(shape.line, "a bilinearmesh with invalid indices is dropped");
      return false;
    }
  } else if (mesh.points.size() == 4) {
    patches = {0, 1, 2, 3};
  } else {
    report->Drop(shape.line, "a bilinearmesh without indices and not exactly four points is dropped");
    return false;
  }
  // A patch lists p00, p10, p01, p11: the quad runs p00, p10, p11, p01.
  for (size_t i = 0; i < patches.size(); i += 4) {
    mesh.counts.push_back(4);
    mesh.indices.insert(mesh.indices.end(),
                        {patches[i], patches[i + 1], patches[i + 3], patches[i + 2]});
  }
  ReadVertexAttributes(&params, shape.line, report, &mesh);
  params.ReportUnused(shape.line, report);
  ResolveOrientation(&mesh, shape.reverse_orientation);
  out->kind = ShapeGeometry::Kind::kMesh;
  out->mesh = std::move(mesh);
  out->label = "bilinearmesh";
  return true;
}

bool BuildLoopSubdiv(const Shape& shape, GeometryReport* report, ShapeGeometry* out) {
  Params params(shape.params);
  const std::vector<double>* p = params.Numbers("P", {"point3"});
  MeshGeometry mesh;
  if (!p || !ToPoints(*p, &mesh.points)) {
    report->Drop(shape.line, "a loopsubdiv without valid point3 P is dropped");
    return false;
  }
  const std::vector<double>* idx = params.Numbers("indices", {"integer"});
  if (!idx || idx->empty() || idx->size() % 3 != 0 ||
      !ToIndices(*idx, mesh.points.size(), &mesh.indices)) {
    report->Drop(shape.line, "a loopsubdiv without valid indices is dropped");
    return false;
  }
  mesh.counts.assign(mesh.indices.size() / 3, 3);
  mesh.loop_subdivision = true;
  // The refinement level is the viewer's choice in USD.
  params.Int("levels", 3);
  params.ReportUnused(shape.line, report);
  // pbrt gives the refined mesh vertex normals (the cross product of the limit
  // tangents over each vertex's one-ring, which it walks clockwise around the
  // winding normal), and a triangle's geometric normal turns towards them: the
  // front of a loopsubdiv is the side opposite its winding, the winding side
  // once ReverseOrientation negates those normals.
  mesh.left_handed = !shape.reverse_orientation;
  out->kind = ShapeGeometry::Kind::kMesh;
  out->mesh = std::move(mesh);
  out->label = "loopsubdiv";
  return true;
}

bool BuildQuadric(const Shape& shape, GeometryReport* report, ShapeGeometry* out) {
  Params params(shape.params);
  const double radius = params.Float("radius", 1);
  if (!(radius > 0) || !Finite(radius)) {
    report->Drop(shape.line, "a shape with a radius that is not positive is dropped");
    return false;
  }
  const double phimax_deg = Clamp(params.Float("phimax", 360), 0, 360);
  const double phimax = phimax_deg * kPi / 180;
  if (!(phimax > 0)) {
    report->Drop(shape.line, "a shape with phimax of 0 is dropped");
    return false;
  }
  out->kind = ShapeGeometry::Kind::kMesh;
  out->tessellated = true;
  if (shape.type == "sphere") {
    const double zmin = params.Float("zmin", -radius), zmax = params.Float("zmax", radius);
    const double lo = Clamp(std::min(zmin, zmax), -radius, radius);
    const double hi = Clamp(std::max(zmin, zmax), -radius, radius);
    if (!(hi > lo)) {
      report->Drop(shape.line, "a sphere with an empty zmin to zmax range is dropped");
      return false;
    }
    out->label = "sphere";
    const bool full = lo <= -radius && hi >= radius && phimax_deg >= 360;
    // A full, not reversed sphere is a UsdGeomSphere: under any transform it is
    // the same ellipsoid pbrt intersects. A reversed one (normals inward) and
    // a partial one are meshes.
    if (full && !shape.reverse_orientation) {
      out->kind = ShapeGeometry::Kind::kSphere;
      out->sphere_radius = radius;
      out->tessellated = false;
    } else {
      out->mesh = TessellateSphere(radius, zmin, zmax, phimax);
      ResolveOrientation(&out->mesh, shape.reverse_orientation);
    }
  } else if (shape.type == "cylinder") {
    const double zmin = params.Float("zmin", -1), zmax = params.Float("zmax", 1);
    if (!(zmax != zmin) || !Finite(zmin) || !Finite(zmax)) {
      report->Drop(shape.line, "a cylinder with an empty zmin to zmax range is dropped");
      return false;
    }
    // UsdGeomCylinder has end caps and pbrt's cylinder is an open tube.
    out->label = "cylinder";
    out->mesh = TessellateCylinder(radius, zmin, zmax, phimax);
    ResolveOrientation(&out->mesh, shape.reverse_orientation);
  } else {  // disk
    const double inner = params.Float("innerradius", 0);
    const double height = params.Float("height", 0);
    if (!(inner >= 0) || !(inner < radius) || !Finite(height)) {
      report->Drop(shape.line, "a disk with an invalid inner radius or height is dropped");
      return false;
    }
    out->label = "disk";
    out->mesh = TessellateDisk(height, radius, inner, phimax);
    ResolveOrientation(&out->mesh, shape.reverse_orientation);
  }
  params.ReportUnused(shape.line, report);
  return true;
}

bool BuildCurve(const Shape& shape, GeometryReport* report, ShapeGeometry* out) {
  Params params(shape.params);
  const std::vector<double>* p = params.Numbers("P", {"point3"});
  CurvesGeometry curves;
  if (!p || !ToPoints(*p, &curves.points)) {
    report->Drop(shape.line, "a curve without valid point3 P is dropped");
    return false;
  }
  const int degree = params.Int("degree", 3);
  if (degree != 3) {
    report->Drop(shape.line, "a curve of degree 2 is dropped (UsdGeom has cubic curves only)");
    return false;
  }
  const std::string basis = params.String("basis", "bezier");
  size_t segments = 0;
  const size_t n = curves.points.size();
  if (basis == "bezier") {
    if (n < 4 || (n - 1) % 3 != 0) {
      report->Drop(shape.line, "a bezier curve needs 3n+1 points; dropped");
      return false;
    }
    segments = (n - 1) / 3;
  } else if (basis == "bspline") {
    if (n < 4) {
      report->Drop(shape.line, "a bspline curve needs at least 4 points; dropped");
      return false;
    }
    curves.bspline = true;
    segments = n - 3;
  } else {
    report->Drop(shape.line, "a curve with an unknown basis is dropped");
    return false;
  }
  const double width = params.Float("width", 1);
  const double w0 = params.Has("width0") ? params.Float("width0", width) : width;
  const double w1 = params.Has("width1") ? params.Float("width1", width) : width;
  if (!(w0 >= 0) || !(w1 >= 0) || !Finite(w0) || !Finite(w1)) {
    report->Drop(shape.line, "a curve with a negative width is dropped");
    return false;
  }
  if (w0 == w1) {
    curves.widths = {static_cast<float>(w0)};
  } else {
    for (size_t k = 0; k <= segments; ++k)
      curves.widths.push_back(static_cast<float>(w0 + (w1 - w0) * static_cast<double>(k) /
                                                         static_cast<double>(segments)));
  }
  if (const std::vector<double>* nv = params.Numbers("N", {"normal"})) {
    if (nv->size() == (segments + 1) * 3) {
      for (size_t k = 0; k <= segments; ++k)
        curves.normals.push_back({static_cast<float>((*nv)[3 * k]),
                                  static_cast<float>((*nv)[3 * k + 1]),
                                  static_cast<float>((*nv)[3 * k + 2])});
    } else {
      report->Drop(shape.line, "curve normals N do not match the number of segments; ignored");
    }
  }
  const std::string type = params.String("type", "flat");
  if (type != "cylinder")
    report->Drop(shape.line, "curve type flat or ribbon has no UsdGeom equivalent; the viewer "
                             "draws the curve as it draws any BasisCurves");
  params.Has("splitdepth");
  out->kind = ShapeGeometry::Kind::kCurves;
  out->curves = std::move(curves);
  out->label = "curve";
  params.ReportUnused(shape.line, report);
  return true;
}

}  // namespace

bool GeometryBuilder::Build(const Shape& shape, GeometryReport* report, ShapeGeometry* out) {
  *out = ShapeGeometry();
  const std::string& type = shape.type;
  if (type == "trianglemesh") return BuildTriangleMesh(shape, report, out);
  if (type == "bilinearmesh") return BuildBilinearMesh(shape, report, out);
  if (type == "loopsubdiv") return BuildLoopSubdiv(shape, report, out);
  if (type == "sphere" || type == "cylinder" || type == "disk")
    return BuildQuadric(shape, report, out);
  if (type == "curve") return BuildCurve(shape, report, out);

  if (type == "plymesh") {
    Params params(shape.params);
    const std::string file = params.String("filename", "");
    if (file.empty()) {
      report->Drop(shape.line, "a plymesh without string filename is dropped");
      return false;
    }
    if (!options_.reader) {
      report->Drop(shape.line, "a plymesh is dropped (no file access)");
      return false;
    }
    usd_scene_import::MeshData data;
    bool loaded = false;
    std::string last_problem = "the file cannot be read";
    for (const std::string& candidate : CandidatePaths(shape.base_dir, options_.root_dir, file)) {
      if (!usd_scene_import::NetworkPathRefusal(candidate).empty()) continue;
      const std::string key = PathKey(candidate);
      auto cached = ply_cache_.find(key);
      if (cached != ply_cache_.end()) {
        data = cached->second;
        loaded = true;
        break;
      }
      std::string bytes, error;
      if (!options_.reader(candidate, &bytes, &error)) continue;
      usd_scene_import::Problems problems;
      usd_scene_import::MeshData mesh_data;
      if (!usd_scene_import::ReadMeshBytes(bytes, candidate, &mesh_data, &problems)) {
        for (const auto& problem : problems)
          if (problem.severity == usd_scene_import::Severity::kError) last_problem = problem.message;
        break;
      }
      ply_cache_[key] = mesh_data;
      data = std::move(mesh_data);
      loaded = true;
      break;
    }
    if (!loaded) {
      report->Drop(shape.line, "a plymesh is dropped: " + last_problem);
      return false;
    }
    MeshGeometry mesh;
    mesh.points = data.points;
    mesh.counts = data.face_vertex_counts;
    mesh.indices = data.face_vertex_indices;
    mesh.normals = data.normals;
    mesh.normals_per_corner = data.normals_per_corner;
    mesh.uvs = data.uvs;
    mesh.uvs_per_corner = true;
    if (mesh.counts.empty() || mesh.points.empty()) {
      report->Drop(shape.line, "a plymesh without faces is dropped");
      return false;
    }
    // pbrt's shape displacement: the mesh is split until every edge is shorter
    // than `edgelength` (world units) and its vertices move along the normal
    // by the texture. pbrt reads `edgelength` whether or not it displaces.
    const double edge_length = params.Float("edgelength", 1);
    if (const Param* d = params.Find("displacement", {"texture"}); d && !d->strings.empty()) {
      if (mesh.uvs.empty()) {
        report->Drop(d->line, "a shape displacement needs texture coordinates (pbrt stops "
                              "without them); the mesh is not displaced");
      } else {
        out->displacement_texture = d->strings[0];
        out->displacement_line = d->line;
        if (edge_length > 0 && Finite(edge_length))
          out->edge_length = edge_length;
        else
          report->Drop(d->line, "an edgelength that is not positive is not authored");
      }
    } else if (params.Has("displacement")) {
      report->Drop(shape.line, "a shape displacement that is not a float texture is not used; "
                               "ignored, as in pbrt");
    }
    params.ReportUnused(shape.line, report);
    ResolveOrientation(&mesh, shape.reverse_orientation);
    out->kind = ShapeGeometry::Kind::kMesh;
    out->mesh = std::move(mesh);
    out->label = FileStem(file);
    return true;
  }

  const bool known = type == "cone" || type == "paraboloid" || type == "hyperboloid" ||
                     type == "heightfield" || type == "nurbs" || type == "curves";
  report->Drop(shape.line, known ? "shape type " + type + " is not supported; dropped"
                                 : "a shape of an unknown type is dropped");
  return false;
}

}  // namespace usd_pbrt
