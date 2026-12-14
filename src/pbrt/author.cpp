// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0

#include "pbrt/author.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <set>
#include <sstream>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <pxr/base/gf/quatd.h>
#include <pxr/base/gf/range3f.h>
#include <pxr/base/gf/vec2f.h>
#include <pxr/base/gf/vec2i.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/base/vt/array.h>
#include <pxr/base/vt/dictionary.h>
#include <pxr/usd/ar/packageUtils.h>
#include <pxr/usd/sdf/changeBlock.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/sdf/reference.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usdGeom/basisCurves.h>
#include <pxr/usd/usdGeom/primvarsAPI.h>
#include <pxr/usd/usdGeom/scope.h>
#include <pxr/usd/usdGeom/sphere.h>
#include <pxr/usd/usdGeom/tokens.h>
#include <pxr/usd/usdGeom/xformable.h>
#include <pxr/usd/usdRender/product.h>
#include <pxr/base/gf/vec4f.h>
#include <pxr/usd/usdRender/settings.h>
#include <pxr/usd/usdRender/tokens.h>

#include "pbrt/camera.h"
#include "pbrt/lights.h"
#include "pbrt/materials.h"
#include "pbrt/motion.h"
#include "pbrt/paths.h"
#include "usd_scene_import/io/file_read.h"
#include "usd_scene_import/usd/author.h"
#include "usd_scene_import/usd/convert.h"
#include "usd_scene_import/usd/format_support.h"
#include "usd_scene_import/io/radiometry.h"
#include "usd_scene_import/usd/emission.h"
#include "usd_scene_import/usd/lights.h"
#include "usd_scene_import/usd/mtlx.h"
#include "usd_scene_import/usd/render_settings.h"
#include "usd_scene_import/usd/surface_material.h"

PXR_NAMESPACE_USING_DIRECTIVE

namespace usd_pbrt {

namespace {

using usd_scene_import::NamePool;

// Radius of the sphere light that stands for a point or spot light.
constexpr double kPointLightRadius = 1e-3;

// Full opening angle in degrees of a distant light: pbrt's is a delta
// direction.
constexpr double kDistantLightAngle = 0;

const SdfPath kScene("/Scene");
const SdfPath kShapes("/Scene/Shapes");
const SdfPath kPrototypes("/Scene/Prototypes");
const SdfPath kCameras("/Scene/Cameras");
const SdfPath kMaterials("/Scene/Materials");
const SdfPath kLights("/Scene/Lights");
const SdfPath kRender("/Scene/Render");

// pbrt's `edgelength` of a displaced shape (a custom attribute of the mesh).
const TfToken kEdgeLength("pbrt:edgeLength");

// The bump scale of each face of a mesh (kBumpScalePrimvar): 16 / |dp/du|,
// with dp/du in world units, as pbrt's triangles compute it from the corner
// positions and (u, v): orthogonal to the normal when the mesh has shading
// normals (pbrt then uses dp/du and n x dp/du, both of that length, as the
// tangent frame of its bump); without them, pbrt's frame is dp/du and dp/dv
// and the scale is 16 / sqrt(|dp/du| |dp/dv|). A triangle with degenerate
// (u, v) gets pbrt's unit tangents (16); a polygon averages its fan's
// triangles. A mesh without (u, v) has pbrt's per-triangle (0,0) (1,0) (1,1).
VtFloatArray BumpScales(const MeshGeometry& m, const usd_scene_import::Mat4& object_to_world) {
  using V = std::array<double, 3>;
  auto sub = [](const V& a, const V& b) { return V{a[0] - b[0], a[1] - b[1], a[2] - b[2]}; };
  auto dot = [](const V& a, const V& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
  auto cross = [](const V& a, const V& b) {
    return V{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
  };
  auto length = [&](const V& a) { return std::sqrt(dot(a, a)); };
  auto world = [&](int index) {
    const auto& p = m.points[static_cast<size_t>(index)];
    const usd_scene_import::Vec3 w =
        usd_scene_import::TransformPoint(object_to_world, {p[0], p[1], p[2]});
    return V{w[0], w[1], w[2]};
  };
  const bool shading_normals = !m.normals.empty();
  VtFloatArray scales;
  scales.reserve(m.counts.size());
  size_t corner = 0;
  for (int count : m.counts) {
    double sum = 0;
    int triangles = 0;
    for (int k = 1; k + 1 < count; ++k) {
      const size_t c[3] = {corner, corner + static_cast<size_t>(k),
                           corner + static_cast<size_t>(k) + 1};
      V p[3];
      std::array<double, 2> uv[3];
      static const std::array<double, 2> kDefaultUv[3] = {{0, 0}, {1, 0}, {1, 1}};
      for (int i = 0; i < 3; ++i) {
        const int vertex = m.indices[c[i]];
        p[i] = world(vertex);
        const size_t uv_index = m.uvs_per_corner ? c[i] : static_cast<size_t>(vertex);
        if (uv_index < m.uvs.size())
          uv[i] = {m.uvs[uv_index][0], m.uvs[uv_index][1]};
        else
          uv[i] = kDefaultUv[i];
      }
      const V dp02 = sub(p[0], p[2]), dp12 = sub(p[1], p[2]);
      const double du02 = uv[0][0] - uv[2][0], dv02 = uv[0][1] - uv[2][1];
      const double du12 = uv[1][0] - uv[2][0], dv12 = uv[1][1] - uv[2][1];
      const double det = du02 * dv12 - dv02 * du12;
      V n = cross(dp02, dp12);
      const double n_length = length(n);
      double scale = 16;
      if (std::abs(det) >= 1e-9 && n_length > 0) {
        for (double& x : n) x /= n_length;
        V dpdu, dpdv;
        for (int i = 0; i < 3; ++i) {
          dpdu[i] = (dv12 * dp02[i] - dv02 * dp12[i]) / det;
          dpdv[i] = (du02 * dp12[i] - du12 * dp02[i]) / det;
        }
        auto tangent = [&](const V& d) {
          const double along = dot(d, n);
          return length(V{d[0] - along * n[0], d[1] - along * n[1], d[2] - along * n[2]});
        };
        const double lu = tangent(dpdu);
        const double l = shading_normals ? lu : std::sqrt(lu * tangent(dpdv));
        if (l > 0 && std::isfinite(l)) scale = 16 / l;
      }
      sum += scale;
      ++triangles;
    }
    scales.push_back(static_cast<float>(triangles ? sum / triangles : 16.0));
    corner += static_cast<size_t>(count);
  }
  return scales;
}

void SetTransform(const UsdGeomXformable& xformable, const usd_scene_import::Mat4& m) {
  const GfMatrix4d gf = usd_scene_import::ToGf(m);
  if (gf != GfMatrix4d(1.0)) xformable.AddTransformOp().Set(gf);
}

// pbrt's animated transform: translate, orient and stretch ops with samples at
// the start and end times (see motion.h). False, with nothing authored, when
// either matrix is singular.
bool SetAnimatedTransform(const UsdGeomXformable& xformable, const usd_scene_import::Mat4& start,
                          const usd_scene_import::Mat4& end, double start_time,
                          double end_time) {
  MotionSample a, b;
  if (!DecomposeMotion(start, end, &a, &b)) return false;
  UsdGeomXformOp translate = xformable.AddTranslateOp(UsdGeomXformOp::PrecisionDouble);
  UsdGeomXformOp orient = xformable.AddOrientOp(UsdGeomXformOp::PrecisionDouble);
  UsdGeomXformOp stretch = xformable.AddTransformOp(UsdGeomXformOp::PrecisionDouble,
                                                    TfToken("stretch"));
  // The start transform is also the default value, for readers that do not
  // ask for a time.
  translate.Set(usd_scene_import::ToGf(a.translate));
  orient.Set(GfQuatd(a.rotation[0], GfVec3d(a.rotation[1], a.rotation[2], a.rotation[3])));
  stretch.Set(usd_scene_import::ToGf(a.stretch));
  const std::pair<double, const MotionSample*> samples[2] = {{start_time, &a}, {end_time, &b}};
  for (const auto& [time, sample] : samples) {
    translate.Set(usd_scene_import::ToGf(sample->translate), UsdTimeCode(time));
    orient.Set(GfQuatd(sample->rotation[0],
                       GfVec3d(sample->rotation[1], sample->rotation[2], sample->rotation[3])),
               UsdTimeCode(time));
    stretch.Set(usd_scene_import::ToGf(sample->stretch), UsdTimeCode(time));
  }
  return true;
}

class Author {
 public:
  Author(const SceneDescription& scene, const AuthorOptions& options, const UsdStageRefPtr& stage,
         usd_scene_import::Problems* problems)
      : scene_(scene), options_(options), stage_(stage), builder_(options.geometry) {
    report_.problems = problems;
    report_.dropped = &dropped_;
    report_.approximated = &approximated_;
    MaterialOptions material_options;
    material_options.root_dir = options.geometry.root_dir;
    material_options.file_exists = options.texture_exists;
    material_options.image_has_alpha = options.image_has_alpha;
    material_options.image_exr_space = options.image_exr_space;
    material_options.world_mirrored = options.convert_coordinates && SceneNeedsMirror(scene);
    material_options.reader = options.geometry.reader;
    materials_ = std::make_unique<MaterialConverter>(scene, material_options, &report_);
    LightOptions light_options;
    light_options.reader = options.geometry.reader;
    light_options.root_dir = options.geometry.root_dir;
    light_options.image_reader = options.image_reader;
    light_options.image_environment =
        options.image_environment && !options.scene_file.empty();
    lights_converter_ = std::make_unique<LightConverter>(light_options, &report_);
  }

  void Run();

 private:
  void AuthorRootAndScopes();
  // Authors one shape under the parent `parent()` returns (called only when
  // the shape is usable, so a parent is never created for nothing). Returns
  // false when the shape was dropped.
  bool AuthorShape(const Shape& shape, const std::function<SdfPath()>& parent, NamePool* names);
  void AuthorObjectsAndInstances();
  void AuthorCamera();
  void AuthorLights();
  // The material of a shape: its pbrt material with the emission of its area
  // light and its alpha folded in. One USD material per distinct combination.
  // `displacement` is the shape's displacement texture (null: none).
  UsdShadeMaterial MaterialFor(const Shape& shape, const ShapeGeometry& geometry,
                               const usd_scene_import::TexturePtr& displacement);
  // The converted pbrt material of a shape (converted once per definition),
  // with the key and the base name of its USD material.
  const ConvertedMaterial& BaseMaterial(const Shape& shape, std::string* key, std::string* name);
  // True when the shape's surface reads its (u, v) parametrisation or tangent
  // frame: its material (see NeedsSurfaceParametrisation) or a textured alpha.
  bool ShapeNeedsParametrisation(const Shape& shape);
  // True when the shape's material scales a bump by kBumpScalePrimvar.
  bool ShapeUsesBumpScale(const Shape& shape);
  void AuthorNote();

  const SceneDescription& scene_;
  const AuthorOptions& options_;
  UsdStageRefPtr stage_;
  GeometryBuilder builder_;
  GeometryReport report_;
  std::vector<Dropped> dropped_;
  std::vector<Dropped> approximated_;
  NamePool names_;
  NamePool material_names_;
  NamePool light_names_;
  std::unique_ptr<MaterialConverter> materials_;
  std::map<std::string, ConvertedMaterial> converted_;  // by definition key
  std::map<std::string, UsdShadeMaterial> authored_;    // by definition and variant key
  int emission_materials_ = 0;
  int lights_ = 0;
  std::unique_ptr<LightConverter> lights_converter_;

  bool world_mirrored_ = false;
  int area_light_shapes_ = 0;
  int animated_prims_ = 0;
  bool exterior_medium_noted_ = false;
  bool exterior_as_interior_noted_ = false;

  // Where the scene's lights are (world space): the positions of point, spot,
  // goniometric and projection lights and the centres of area lights' shapes,
  // and whether an infinite or distant light lights it. Collected on first use.
  void CollectLightPositions();
  bool light_positions_collected_ = false;
  std::vector<usd_scene_import::Vec3> light_positions_;
  bool infinite_light_ = false;

  // The transform of a shape, an instance or the camera: animated when pbrt
  // animates it, else static.
  void Place(const UsdGeomXformable& xformable, const usd_scene_import::Mat4& start,
             const usd_scene_import::Mat4& end, bool animated, int line);
};

void Author::AuthorRootAndScopes() {
  usd_scene_import::AuthorSceneRoot(stage_, "pbrt", scene_.version);
  world_mirrored_ = options_.convert_coordinates && SceneNeedsMirror(scene_);
  if (world_mirrored_) {
    // pbrt is left-handed and USD right-handed. One mirror of Z on the root
    // keeps every local transform as written; Hydra flips the winding of
    // geometry under a handedness-swapping transform.
    UsdGeomXformable(stage_->GetPrimAtPath(kScene)).AddScaleOp().Set(GfVec3f(1, 1, -1));
  }
  UsdGeomScope::Define(stage_, kShapes);
  UsdGeomScope::Define(stage_, kCameras);
  UsdGeomScope::Define(stage_, kMaterials);
  if (!scene_.objects.empty()) {
    // The prototypes are only instance sources; they are not drawn where they
    // are defined.
    UsdGeomScope protos = UsdGeomScope::Define(stage_, kPrototypes);
    protos.CreateVisibilityAttr().Set(UsdGeomTokens->invisible);
  }
}

bool Author::AuthorShape(const Shape& shape, const std::function<SdfPath()>& parent_fn,
                         NamePool* names) {
  ShapeGeometry geometry;
  if (!builder_.Build(shape, &report_, &geometry)) return false;
  if (geometry.kind == ShapeGeometry::Kind::kSphere && ShapeNeedsParametrisation(shape)) {
    // UsdGeomSphere has no texture coordinates or tangents, and a renderer's
    // own sphere parametrisation is not pbrt's. Such a sphere is a mesh with
    // pbrt's (u, v) = (phi / 2 pi, theta from the -z pole) and its normals,
    // the same tessellation as a partial sphere.
    const double r = geometry.sphere_radius;
    geometry.kind = ShapeGeometry::Kind::kMesh;
    geometry.mesh = TessellateSphere(r, -r, r, 2 * usd_scene_import::kPi);
    ResolveOrientation(&geometry.mesh, false);
    geometry.tessellated = true;
  }

  std::string raw = geometry.label;
  if (shape.type != "plymesh" && shape.material.kind == MaterialRef::Kind::kNamed &&
      !shape.material.name.empty())
    raw = shape.material.name;
  const SdfPath parent = parent_fn();
  const SdfPath path = names->ChildPath(parent, raw);

  // pbrt's shape displacement: a MaterialX displacement on the shape's
  // material, which the renderer applies to the mesh it tessellates.
  usd_scene_import::TexturePtr displacement;
  if (!geometry.displacement_texture.empty()) {
    displacement =
        materials_->DisplacementTexture(geometry.displacement_texture, geometry.displacement_line);
    if (displacement) {
      report_.Note(geometry.displacement_line,
                   "the shape displacement is a MaterialX displacement: the renderer chooses "
                   "the tessellation (pbrt splits edges to edgelength, kept as pbrt:edgeLength)");
      if (UsesPositionProjection(displacement))
        report_.Note(geometry.displacement_line,
                     "the displacement texture is mapped from the position: pbrt evaluates it at "
                     "object-space points, the renderer at world-space ones");
    }
  }

  UsdPrim prim;
  switch (geometry.kind) {
    case ShapeGeometry::Kind::kMesh: {
      const MeshGeometry& m = geometry.mesh;
      usd_scene_import::MeshInput in;
      in.points.reserve(m.points.size());
      for (const auto& p : m.points) in.points.push_back(GfVec3f(p[0], p[1], p[2]));
      in.face_vertex_counts.assign(m.counts.begin(), m.counts.end());
      in.face_vertex_indices.assign(m.indices.begin(), m.indices.end());
      for (const auto& n : m.normals) in.normals.push_back(GfVec3f(n[0], n[1], n[2]));
      in.normals_interpolation =
          m.normals_per_corner ? UsdGeomTokens->faceVarying : UsdGeomTokens->vertex;
      for (const auto& t : m.uvs) in.st.push_back(GfVec2f(t[0], t[1]));
      in.st_interpolation = m.uvs_per_corner ? UsdGeomTokens->faceVarying : UsdGeomTokens->vertex;
      in.double_sided = true;  // pbrt surfaces are visible from both sides
      in.left_handed = m.left_handed;
      UsdGeomMesh mesh = usd_scene_import::DefineMesh(stage_, path, in);
      if (m.loop_subdivision) {
        mesh.GetSubdivisionSchemeAttr().Set(UsdGeomTokens->loop);
        mesh.CreateInterpolateBoundaryAttr().Set(UsdGeomTokens->edgeOnly);
      }
      if (displacement && geometry.edge_length > 0) {
        // pbrt's `edgelength`: no UsdGeom attribute says how finely to dice, so
        // the value is kept, in world units, for tools that want it.
        mesh.GetPrim()
            .CreateAttribute(kEdgeLength, SdfValueTypeNames->Float, /*custom=*/true,
                             SdfVariabilityUniform)
            .Set(static_cast<float>(geometry.edge_length));
      }
      if (ShapeUsesBumpScale(shape)) {
        // The scale of pbrt's bump slope on each face (materials.h). A
        // prototype's shapes are measured in the prototype's space; an
        // instance's own scaling is not included.
        UsdGeomPrimvar primvar = UsdGeomPrimvarsAPI(mesh).CreatePrimvar(
            TfToken(kBumpScalePrimvar), SdfValueTypeNames->FloatArray, UsdGeomTokens->uniform);
        primvar.Set(BumpScales(m, shape.object_to_world));
      }
      prim = mesh.GetPrim();
      Place(mesh, shape.object_to_world, shape.object_to_world_end, shape.animated, shape.line);
      break;
    }
    case ShapeGeometry::Kind::kSphere: {
      UsdGeomSphere sphere = UsdGeomSphere::Define(stage_, path);
      sphere.CreateRadiusAttr().Set(geometry.sphere_radius);
      const float r = static_cast<float>(geometry.sphere_radius);
      sphere.CreateExtentAttr().Set(VtVec3fArray{GfVec3f(-r), GfVec3f(r)});
      sphere.CreateDoubleSidedAttr().Set(true);
      prim = sphere.GetPrim();
      Place(sphere, shape.object_to_world, shape.object_to_world_end, shape.animated,
            shape.line);
      break;
    }
    case ShapeGeometry::Kind::kCurves: {
      const CurvesGeometry& c = geometry.curves;
      UsdGeomBasisCurves curves = UsdGeomBasisCurves::Define(stage_, path);
      curves.CreateTypeAttr().Set(UsdGeomTokens->cubic);
      curves.CreateBasisAttr().Set(c.bspline ? UsdGeomTokens->bspline : UsdGeomTokens->bezier);
      curves.CreateWrapAttr().Set(UsdGeomTokens->nonperiodic);
      VtVec3fArray points;
      GfRange3f range;
      for (const auto& p : c.points) {
        points.push_back(GfVec3f(p[0], p[1], p[2]));
        range.UnionWith(points.back());
      }
      curves.CreatePointsAttr().Set(points);
      curves.CreateCurveVertexCountsAttr().Set(VtIntArray{static_cast<int>(c.points.size())});
      VtFloatArray widths(c.widths.begin(), c.widths.end());
      curves.CreateWidthsAttr().Set(widths);
      curves.SetWidthsInterpolation(c.widths.size() == 1 ? UsdGeomTokens->constant
                                                         : UsdGeomTokens->varying);
      float pad = 0;
      for (float w : c.widths) pad = std::max(pad, w / 2);
      const GfVec3f lo = range.GetMin() - GfVec3f(pad), hi = range.GetMax() + GfVec3f(pad);
      curves.CreateExtentAttr().Set(VtVec3fArray{lo, hi});
      if (!c.normals.empty()) {
        VtVec3fArray normals;
        for (const auto& n : c.normals) normals.push_back(GfVec3f(n[0], n[1], n[2]));
        curves.CreateNormalsAttr().Set(normals);
        curves.SetNormalsInterpolation(UsdGeomTokens->varying);
      }
      if (ShapeUsesBumpScale(shape)) {
        // No per-face measure on a curve: its bump keeps the height as it is.
        UsdGeomPrimvarsAPI(curves)
            .CreatePrimvar(TfToken(kBumpScalePrimvar), SdfValueTypeNames->Float,
                           UsdGeomTokens->constant)
            .Set(1.0f);
      }
      prim = curves.GetPrim();
      Place(curves, shape.object_to_world, shape.object_to_world_end, shape.animated,
            shape.line);
      break;
    }
  }
  usd_scene_import::BindMaterial(prim, MaterialFor(shape, geometry, displacement));
  return true;
}

void Author::Place(const UsdGeomXformable& xformable, const usd_scene_import::Mat4& start,
                   const usd_scene_import::Mat4& end, bool animated, int line) {
  if (animated) {
    if (SetAnimatedTransform(xformable, start, end, scene_.transform_start_time,
                             scene_.transform_end_time)) {
      ++animated_prims_;
      return;
    }
    report_.Drop(line, "a motion with a singular transform is not authored; the start transform "
                       "is used");
  }
  SetTransform(xformable, start);
}

void Author::AuthorObjectsAndInstances() {
  std::map<std::string, SdfPath> prototype_paths;
  NamePool proto_names;
  for (const ObjectDef& object : scene_.objects) {
    SdfPath proto_path;
    NamePool shape_names;
    auto parent = [&]() {
      // Defined with the first usable shape: an object with none gets no prototype.
      if (proto_path.IsEmpty()) {
        proto_path = proto_names.ChildPath(kPrototypes, object.name);
        usd_scene_import::DefineXform(stage_, proto_path);
      }
      return proto_path;
    };
    for (const Shape& shape : object.shapes) AuthorShape(shape, parent, &shape_names);
    if (!proto_path.IsEmpty()) prototype_paths[object.name] = proto_path;
  }

  // The instance prims are created together, in one change block on the layer: a prim defined through
  // the stage recomposes its siblings' list, which is quadratic in the instances.
  std::vector<std::pair<const InstanceDef*, SdfPath>> placed;
  {
    const SdfLayerHandle layer = stage_->GetEditTarget().GetLayer();
    const SdfPrimSpecHandle parent = layer->GetPrimAtPath(kShapes);
    SdfChangeBlock block;
    for (const InstanceDef& instance : scene_.instances) {
      auto it = prototype_paths.find(instance.name);
      if (it == prototype_paths.end()) {
        report_.Drop(instance.line, "an ObjectInstance of an object that is not defined or has no "
                                    "usable shape is dropped");
        continue;
      }
      const SdfPath path = names_.ChildPath(kShapes, instance.name);
      const SdfPrimSpecHandle spec =
          SdfPrimSpec::New(parent, path.GetName(), SdfSpecifierDef, "Xform");
      if (!spec) continue;
      spec->GetReferenceList().GetPrependedItems().push_back(SdfReference(std::string(), it->second));
      spec->SetInstanceable(true);
      placed.emplace_back(&instance, path);
    }
  }
  for (const auto& [instance, path] : placed)
    Place(UsdGeomXformable(stage_->GetPrimAtPath(path)), instance->transform, instance->transform_end,
          instance->animated, instance->line);
}

void Author::AuthorCamera() {
  UsdCameraValues values;
  const FilmValues film = ConvertFilm(scene_, &report_);
  // A realistic camera's lens system, read from its lensfile (relative to the
  // scene file, then to the file with the Camera directive).
  std::string lens_text;
  bool have_lens_text = false;
  const std::string lens_file =
      scene_.camera.type == "realistic" ? scene_.camera.params.String("lensfile", "") : std::string();
  if (!lens_file.empty() && options_.geometry.reader) {
    for (const std::string& candidate :
         CandidatePaths(scene_.camera.base_dir, options_.geometry.root_dir, lens_file)) {
      if (!usd_scene_import::NetworkPathRefusal(candidate).empty()) continue;
      std::string error;
      if (options_.geometry.reader(candidate, &lens_text, &error)) {
        have_lens_text = true;
        break;
      }
    }
  }
  const bool have_camera =
      ConvertCamera(scene_, film, &report_, &values, have_lens_text ? &lens_text : nullptr);

  SdfPath camera_path;
  if (have_camera) {
    usd_scene_import::CameraDesc desc;
    desc.orthographic = values.orthographic;
    desc.focal_length = values.focal_length;
    desc.horizontal_aperture = values.horizontal_aperture;
    desc.vertical_aperture = values.vertical_aperture;
    desc.focus_distance = values.focus_distance;
    desc.f_stop = values.f_stop;
    desc.near_clip = values.near_clip;
    desc.far_clip = values.far_clip;
    const usd_scene_import::Mat4 start =
        CameraLocalTransform(scene_.camera.camera_from_world, world_mirrored_);
    camera_path = kCameras.AppendChild(TfToken("Camera"));
    UsdGeomCamera camera = usd_scene_import::DefineCamera(stage_, camera_path, desc);
    Place(camera, start,
          scene_.camera.animated
              ? CameraLocalTransform(scene_.camera.camera_from_world_end, world_mirrored_)
              : start,
          scene_.camera.animated, scene_.camera.line);
    if (animated_prims_ > 0) {
      // The shutter, relative to frame 0, where the samples are.
      camera.CreateShutterOpenAttr().Set(values.shutter_open);
      camera.CreateShutterCloseAttr().Set(values.shutter_close);
    }
    if (values.exposure_stops != 0)
      camera.CreateExposureAttr().Set(static_cast<float>(values.exposure_stops));
    if (values.horizontal_offset != 0)
      camera.CreateHorizontalApertureOffsetAttr().Set(static_cast<float>(values.horizontal_offset));
    if (values.vertical_offset != 0)
      camera.CreateVerticalApertureOffsetAttr().Set(static_cast<float>(values.vertical_offset));
  }

  // The film resolution, the standard USD way, with one product and a colour
  // render var so a renderer that writes the stage's products has an image.
  usd_scene_import::RenderSettingsDesc render;
  render.width = film.xres;
  render.height = film.yres;
  if (have_camera) {
    const double image_aspect = static_cast<double>(film.xres) / film.yres;
    render.pixel_aspect = values.window_aspect / image_aspect;
    if (std::fabs(render.pixel_aspect - 1) <= 1e-6) render.pixel_aspect = 1;
    render.camera = camera_path;
  }
  render.max_depth = scene_.max_depth;
  // A product names its camera; with no camera there is no product.
  if (have_camera) render.products.push_back({"Main", "Main.exr", film.xres, film.yres, render.camera});
  UsdRenderSettings settings = usd_scene_import::DefineRenderSettings(stage_, kRender, render);
  // The film's cropwindow or pixelbounds; the product inherits it.
  if (film.has_data_window && settings)
    settings.CreateDataWindowNDCAttr().Set(GfVec4f(
        static_cast<float>(film.data_window[0]), static_cast<float>(film.data_window[1]),
        static_cast<float>(film.data_window[2]), static_cast<float>(film.data_window[3])));
}

namespace {

const MaterialDef* FindMaterial(const SceneDescription& scene, const MaterialRef& ref) {
  if (ref.kind == MaterialRef::Kind::kNamed) {
    const auto it = scene.named_materials.find(ref.name);
    return it == scene.named_materials.end() ? nullptr : &it->second;
  }
  if (ref.kind == MaterialRef::Kind::kInline && ref.index >= 0 &&
      static_cast<size_t>(ref.index) < scene.inline_materials.size())
    return &scene.inline_materials[static_cast<size_t>(ref.index)];
  return nullptr;
}

}  // namespace

const ConvertedMaterial& Author::BaseMaterial(const Shape& shape, std::string* key,
                                              std::string* name) {
  const MaterialDef* def = FindMaterial(scene_, shape.material);
  // The material definition: named ones by name, inline ones by content.
  *key = "default";
  *name = "Default";
  if (def && shape.material.kind == MaterialRef::Kind::kNamed) {
    *key = "n:" + shape.material.name;
    *name = shape.material.name;
  } else if (def) {
    *key = "i:" + MaterialConverter::Key(*def);
    *name = "Inline_" + (def->type.empty() ? std::string("material") : def->type);
  }
  auto converted_it = converted_.find(*key);
  if (converted_it == converted_.end()) {
    ConvertedMaterial c;
    if (def) c = materials_->Convert(*def);
    else c.spec = MaterialConverter::DefaultSpec();
    converted_it = converted_.emplace(*key, std::move(c)).first;
  }
  return converted_it->second;
}

bool Author::ShapeUsesBumpScale(const Shape& shape) {
  std::string key, name;
  return UsesBumpScale(BaseMaterial(shape, &key, &name).spec);
}

bool Author::ShapeNeedsParametrisation(const Shape& shape) {
  std::string key, name;
  const ConvertedMaterial& base = BaseMaterial(shape, &key, &name);
  if (NeedsSurfaceParametrisation(base.spec)) return true;
  const Param* alpha = shape.params.FindAny("alpha");
  return alpha && alpha->type == "texture";
}

// The centre of a shape's bounds in world space.
usd_scene_import::Vec3 ShapeCentre(const Shape& shape, const ShapeGeometry& geometry) {
  usd_scene_import::Vec3 lo{0, 0, 0}, hi{0, 0, 0};
  const std::vector<std::array<float, 3>>* points = nullptr;
  if (geometry.kind == ShapeGeometry::Kind::kMesh) points = &geometry.mesh.points;
  if (geometry.kind == ShapeGeometry::Kind::kCurves) points = &geometry.curves.points;
  if (points && !points->empty()) {
    lo = hi = {(*points)[0][0], (*points)[0][1], (*points)[0][2]};
    for (const auto& p : *points)
      for (int i = 0; i < 3; ++i) {
        lo[i] = std::min(lo[i], double(p[i]));
        hi[i] = std::max(hi[i], double(p[i]));
      }
  }
  const usd_scene_import::Vec3 centre{0.5 * (lo[0] + hi[0]), 0.5 * (lo[1] + hi[1]),
                                      0.5 * (lo[2] + hi[2])};
  return usd_scene_import::TransformPoint(shape.object_to_world, centre);
}

void Author::CollectLightPositions() {
  if (light_positions_collected_) return;
  light_positions_collected_ = true;
  for (const LightDef& light : scene_.lights) {
    if (light.area) continue;
    if (light.type == "infinite" || light.type == "distant") {
      infinite_light_ = true;
    } else if (light.type == "point" || light.type == "spot" || light.type == "goniometric" ||
               light.type == "projection") {
      usd_scene_import::Vec3 from{0, 0, 0};
      if (const std::vector<double>* v = light.params.Numbers("from", {"point3"}))
        if (v->size() == 3) from = {(*v)[0], (*v)[1], (*v)[2]};
      light_positions_.push_back(usd_scene_import::TransformPoint(light.object_to_world, from));
    }
  }
  GeometryReport quiet;  // the shapes report their problems when they are authored
  for (const Shape& shape : scene_.shapes) {
    if (shape.area_light < 0) continue;
    ShapeGeometry geometry;
    if (builder_.Build(shape, &quiet, &geometry))
      light_positions_.push_back(ShapeCentre(shape, geometry));
  }
}

UsdShadeMaterial Author::MaterialFor(const Shape& shape, const ShapeGeometry& geometry,
                                     const usd_scene_import::TexturePtr& displacement) {
  if (shape.material.kind == MaterialRef::Kind::kNamed && !FindMaterial(scene_, shape.material))
    report_.Drop(shape.line, "NamedMaterial names a material that is not defined; the default "
                             "grey material is used");
  std::string key, name;
  const ConvertedMaterial& base = BaseMaterial(shape, &key, &name);
  usd_scene_import::SurfaceSpec spec = base.spec;

  // An area light: pbrt gives no light to a shape whose material is an interface.
  if (shape.area_light >= 0) {
    const LightDef& light = scene_.lights[static_cast<size_t>(shape.area_light)];
    if (base.is_interface) {
      report_.Drop(shape.line, "an area light on a shape with an interface material is "
                               "ignored, as in pbrt");
    } else {
      bool uneven = false;
      const double area = PrimitiveArea(shape, geometry, &uneven);
      if (uneven && light.params.Float("power", -1) > 0)
        report_.Drop(shape.line, "an area light power on a mesh whose faces differ in area is "
                                 "converted with their mean area");
      AreaEmission emission;
      if (lights_converter_->ConvertArea(light, area, &emission)) {
        ++area_light_shapes_;
        key += "|E:" + FormatNumber(emission.color[0]) + "," + FormatNumber(emission.color[1]) +
               "," + FormatNumber(emission.color[2]) + "," + FormatNumber(emission.luminance) +
               (emission.two_sided ? ",1" : ",0");
        name += "_Emissive";
        spec.SetColor("emission_color", {emission.color[0], emission.color[1], emission.color[2]});
        spec.SetFloat("emission_luminance", emission.luminance);
        if (emission.two_sided) {
          if (spec.Find("transmission_weight") || spec.Find("geometry_thin_walled") || spec.mix)
            report_.Note(shape.line, "a two-sided area light on a transmissive or mixed "
                                     "material emits from the front side only");
          else
            spec.SetBool("geometry_thin_walled", true);
        }
      }
    }
  }

  // A homogeneous medium inside the shape: OpenPBR's transmission volume of a
  // transmissive surface. An interface material (pbrt's invisible boundary)
  // becomes an index-matched transmissive surface around the medium.
  const bool transmissive = !spec.mix && spec.Find("transmission_weight") &&
                            !spec.Find("geometry_thin_walled");
  std::string inside_medium = shape.inside_medium;
  if (inside_medium.empty() && !shape.outside_medium.empty() && transmissive &&
      !base.is_interface) {
    // A dielectric with only an exterior medium (MediumInterface "" "m"), as
    // scenes colour gems: pbrt absorbs along the paths that leave the shape,
    // which carry the medium on to the lights, tens of times farther than
    // the paths inside the shape. USD has no exterior medium. The surface
    // takes the medium's transmittance over the mean distance d from the
    // shape to the scene's lights instead: its reflection (specular_color)
    // by exp(-sigma_t d), its transmission (transmission_color, with no
    // interior medium) by exp(-sigma_t d / 2) at each crossing, so a path
    // in and out loses what pbrt's leaving path does.
    usd_scene_import::OpenPbrInteriorMedium medium;
    if (materials_->InteriorMedium(shape.outside_medium, shape.line, &medium) && medium.present) {
      CollectLightPositions();
      const usd_scene_import::Vec3 centre = ShapeCentre(shape, geometry);
      double distance = 0;
      for (const usd_scene_import::Vec3& p : light_positions_)
        distance += std::sqrt((p[0] - centre[0]) * (p[0] - centre[0]) +
                              (p[1] - centre[1]) * (p[1] - centre[1]) +
                              (p[2] - centre[2]) * (p[2] - centre[2]));
      // Only lights at infinity: their light crosses an unbounded medium.
      distance = light_positions_.empty() ? std::numeric_limits<double>::infinity()
                                          : distance / double(light_positions_.size());
      usd_scene_import::Vec3 reflected{1, 1, 1}, crossing{1, 1, 1};
      for (int i = 0; i < 3; ++i) {
        const double c = medium.transmission_color[i];
        const double sigma_t = c > 0 ? -std::log(c) / medium.transmission_depth
                                     : std::numeric_limits<double>::infinity();
        reflected[i] = sigma_t > 0 ? std::exp(-sigma_t * distance) : 1.0;
        crossing[i] = sigma_t > 0 ? std::exp(-0.5 * sigma_t * distance) : 1.0;
      }
      const usd_scene_import::SurfaceInput* tint = spec.Find("specular_color");
      if (tint && !tint->value.texture)
        for (int i = 0; i < 3; ++i) reflected[i] *= tint->value.constant[i];
      if (tint && tint->value.texture)
        report_.Drop(shape.line, "the exterior medium does not tint a textured specular_color");
      else
        spec.SetColor("specular_color", reflected);
      spec.SetColor("transmission_color", crossing);
      key += "|X:" + shape.outside_medium + "," + FormatNumber(distance);
      name += "_" + shape.outside_medium;
      if (!exterior_as_interior_noted_) {
        exterior_as_interior_noted_ = true;
        report_.Note(shape.line, "the exterior medium of a dielectric without an interior medium "
                                 "tints its surface: reflection and transmission lose the "
                                 "medium's transmittance over the mean distance from the shape "
                                 "to the lights, where pbrt absorbs along the paths that leave "
                                 "the shape (scattering counts as absorption)");
      }
    }
  } else if (!shape.outside_medium.empty() && !exterior_medium_noted_) {
    exterior_medium_noted_ = true;
    report_.Drop(shape.line, "an exterior medium (the outside of a MediumInterface) is not "
                             "supported; it is dropped");
  }
  if (!inside_medium.empty()) {
    usd_scene_import::OpenPbrInteriorMedium medium;
    if (!transmissive && !base.is_interface) {
      report_.Drop(shape.line, "a medium inside a shape whose material does not transmit light "
                               "(a dielectric or an interface) is not used");
    } else if (materials_->InteriorMedium(inside_medium, shape.line, &medium) &&
               medium.present) {
      if (base.is_interface) {
        spec = usd_scene_import::SurfaceSpec();
        spec.SetFloat("specular_weight", 0);
        spec.SetFloat("transmission_weight", 1);
        spec.SetFloat("specular_ior", 1);
      }
      usd_scene_import::ApplyInteriorMedium(medium, &spec);
      key += "|M:" + inside_medium;
      name += "_" + inside_medium;
    }
  }

  // Alpha cutout.
  usd_scene_import::SurfaceValue alpha;
  bool hidden = false;
  if (!base.is_interface && materials_->ConvertAlpha(shape, &alpha, &hidden)) {
    const Param* p = shape.params.FindAny("alpha");
    key += "|A:" + p->type;
    for (double n : p->numbers) key += "," + FormatNumber(n);
    for (const std::string& s : p->strings) key += ",'" + s + "'";
    name += "_Cutout";
    if (alpha.texture)
      spec.SetTexture("geometry_opacity", usd_scene_import::SurfaceInput::Type::kFloat,
                      alpha.texture);
    else
      spec.SetFloat("geometry_opacity", alpha.constant[0]);
  }

  // Shape displacement: a variant of the material per displacement texture
  // (and direction). pbrt moves the vertices along the normal before
  // ReverseOrientation flips it; the authored normal is the flipped one, so a
  // reversed shape displaces by the negated height.
  if (displacement && !base.is_interface) {
    const double scale = shape.reverse_orientation ? -1 : 1;
    key += "|D:" + geometry.displacement_texture + (scale < 0 ? ",-1" : "");
    name += "_Displaced_" + geometry.displacement_texture + (scale < 0 ? "_Reversed" : "");
    spec.displacement = displacement;
    spec.displacement_scale = scale;
  }

  if (auto it = authored_.find(key); it != authored_.end()) return it->second;
  const SdfPath path = material_names_.ChildPath(kMaterials, name);
  UsdShadeMaterial material = usd_scene_import::DefineSurfaceMaterial(stage_, path, spec);
  if (key.find("|E:") != std::string::npos) ++emission_materials_;
  authored_.emplace(key, material);
  return material;
}

// A transform that places a light at `position` with its local -Z along
// `direction` (a unit vector; an arbitrary but fixed roll about it).
usd_scene_import::Mat4 LightFrame(const Rgb& position, const Rgb* direction) {
  using usd_scene_import::Mat4;
  Mat4 m = usd_scene_import::Mat4Identity();
  if (direction) {
    const double z[3] = {-(*direction)[0], -(*direction)[1], -(*direction)[2]};
    const bool near_up = std::fabs(z[1]) > 0.99;
    const double a[3] = {near_up ? 1.0 : 0.0, near_up ? 0.0 : 1.0, 0.0};
    double x[3] = {a[1] * z[2] - a[2] * z[1], a[2] * z[0] - a[0] * z[2], a[0] * z[1] - a[1] * z[0]};
    const double len = std::sqrt(x[0] * x[0] + x[1] * x[1] + x[2] * x[2]);
    for (double& c : x) c /= len;
    const double y[3] = {z[1] * x[2] - z[2] * x[1], z[2] * x[0] - z[0] * x[2],
                         z[0] * x[1] - z[1] * x[0]};
    for (int r = 0; r < 3; ++r) {
      m[static_cast<size_t>(r)] = x[r];
      m[static_cast<size_t>(4 + r)] = y[r];
      m[static_cast<size_t>(8 + r)] = z[r];
    }
  }
  m[12] = position[0];
  m[13] = position[1];
  m[14] = position[2];
  return m;
}

// The light without its portal, as a text: equal for lights that differ only by it.
std::string KeyWithoutPortal(const LightDef& def) {
  std::ostringstream key;
  key.precision(17);
  key << def.type << '|' << def.color_space;
  for (double v : def.object_to_world) key << ',' << v;
  for (const Param& p : def.params.items()) {
    if (p.name == "portal") continue;
    key << '|' << p.type << ' ' << p.name << ' ' << p.color_space << ':';
    for (double n : p.numbers) key << n << ',';
    for (const std::string& s : p.strings) key << '\'' << s << "',";
    for (bool b : p.bools) key << (b ? 'T' : 'F');
  }
  return key.str();
}

void Author::AuthorLights() {
  std::set<std::string> portal_lights;
  for (const LightDef& def : scene_.lights) {
    if (def.area) continue;
    // One sky seen through several windows: an infinite light per portal. Without portals each would
    // light the whole scene, so the same light is authored once.
    if (def.type == "infinite" && def.params.FindAny("portal") &&
        !portal_lights.insert(KeyWithoutPortal(def)).second) {
      report_.Note(def.line, "an infinite light that differs from an earlier one only by its portal is "
                             "authored once");
      continue;
    }
    LightValues v;
    if (!lights_converter_->Convert(def, &v)) continue;
    if (lights_ == 0) UsdGeomScope::Define(stage_, kLights);
    ++lights_;
    usd_scene_import::LightInputs inputs;
    inputs.color = GfVec3f(static_cast<float>(v.color[0]), static_cast<float>(v.color[1]),
                           static_cast<float>(v.color[2]));
    switch (v.kind) {
      case LightValues::Kind::kPoint:
      case LightValues::Kind::kSpot: {
        // A point light is a small sphere light of the same radiant intensity.
        inputs.intensity = static_cast<float>(
            usd_scene_import::SphereRadianceForIntensity(v.intensity, kPointLightRadius));
        usd_scene_import::ConeShaping cone;
        const bool spot = v.kind == LightValues::Kind::kSpot;
        if (spot) {
          cone.angle = v.cone_angle;
          cone.softness = v.cone_softness;
        }
        const GfMatrix4d local =
            usd_scene_import::ToGf(LightFrame(v.position, spot ? &v.direction : nullptr));
        usd_scene_import::DefineSphereLight(
            stage_, light_names_.ChildPath(kLights, spot ? "Spot" : "Point"), inputs,
            kPointLightRadius, true, cone, &local);
        break;
      }
      case LightValues::Kind::kDistant: {
        // The intensity is the irradiance on a surface facing the light, and the
        // light is perfectly collimated, as in pbrt.
        inputs.intensity = static_cast<float>(v.intensity);
        inputs.normalize = true;
        const GfMatrix4d local = usd_scene_import::ToGf(LightFrame({0, 0, 0}, &v.direction));
        usd_scene_import::DefineDistantLight(
            stage_, light_names_.ChildPath(kLights, "Distant"), inputs, kDistantLightAngle, &local);
        break;
      }
      case LightValues::Kind::kDome: {
        usd_scene_import::DomeLightDesc dome;
        dome.inputs = inputs;
        dome.inputs.intensity = static_cast<float>(v.intensity);
        GfMatrix4d local(1.0);
        if (!v.environment_source.empty()) {
          // The image is the map in the light's own frame; the rotation of the
          // light is on the dome (see ComputeDomeFrame).
          const DomeFrame frame = ComputeDomeFrame(v.light_to_world, world_mirrored_);
          if (frame.approximated)
            report_.Note(v.line, "an infinite light transform with scale or shear is applied to "
                                 "its image as the rotation of its axes");
          EnvironmentRequest request;
          request.source = v.environment_source;
          request.flip_z = frame.flip_z;
          dome.texture = ArJoinPackageRelativePath(options_.scene_file,
                                                   EnvironmentPackagedPath(request));
          local = usd_scene_import::ToGf(frame.local);
        }
        usd_scene_import::DefineDomeLight(stage_, light_names_.ChildPath(kLights, "Dome"), dome,
                                          &local);
        break;
      }
    }
  }
}

void Author::AuthorNote() {
  VtDictionary custom = stage_->GetRootLayer()->GetCustomLayerData();
  VtDictionary note;
  if (const VtValue* existing = custom.GetValueAtPath("pbrt");
      existing && existing->IsHolding<VtDictionary>())
    note = existing->UncheckedGet<VtDictionary>();

  if (!scene_.includes.empty()) {
    VtStringArray includes;
    for (const IncludeDirective& include : scene_.includes) includes.push_back(include.file);
    note["includes"] = VtValue(includes);
  }
  VtStringArray dropped;
  auto add = [&](const Dropped& d) {
    dropped.push_back(d.line > 0 ? "line " + std::to_string(d.line) + ": " + d.what : d.what);
  };
  for (const Dropped& d : scene_.dropped) add(d);
  for (const Dropped& d : dropped_) add(d);
  if (!dropped.empty()) note["dropped"] = VtValue(dropped);
  VtStringArray approximated;
  for (const Dropped& d : approximated_) {
    // A material mixed into another is converted again: keep each note once.
    const std::string text =
        d.line > 0 ? "line " + std::to_string(d.line) + ": " + d.what : d.what;
    if (std::find(approximated.begin(), approximated.end(), text) == approximated.end())
      approximated.push_back(text);
  }
  if (!approximated.empty()) note["approximated"] = VtValue(approximated);
  if (!authored_.empty()) note["materials"] = VtValue(static_cast<int>(authored_.size()));
  if (!scene_.ignored.empty()) {
    VtStringArray ignored(scene_.ignored.begin(), scene_.ignored.end());
    note["ignored"] = VtValue(ignored);
  }
  if (scene_.max_depth > 0) note["maxDepth"] = VtValue(scene_.max_depth);
  if (scene_.motion_dropped) note["motionDropped"] = VtValue(true);
  if (animated_prims_ > 0) note["animatedPrims"] = VtValue(animated_prims_);
  if (area_light_shapes_ > 0) {
    note["areaLightShapes"] = VtValue(area_light_shapes_);
    note["areaLightMaterials"] = VtValue(emission_materials_);
  }
  if (lights_ > 0) note["lights"] = VtValue(lights_);
  custom["pbrt"] = VtValue(note);
  stage_->GetRootLayer()->SetCustomLayerData(custom);
}

void Author::Run() {
  AuthorRootAndScopes();
  auto shapes_parent = []() { return kShapes; };
  for (const Shape& shape : scene_.shapes) AuthorShape(shape, shapes_parent, &names_);
  AuthorObjectsAndInstances();
  AuthorCamera();
  AuthorLights();
  if (animated_prims_ > 0) {
    // One frame at time 0: the samples sit at pbrt's transform times and the
    // camera shutter is given relative to it, as pbrt's times are absolute.
    stage_->SetStartTimeCode(0);
    stage_->SetEndTimeCode(0);
  }
  AuthorNote();
}

}  // namespace

void AuthorScene(const SceneDescription& scene, const AuthorOptions& options,
                 const UsdStageRefPtr& stage, usd_scene_import::Problems* problems) {
  Author author(scene, options, stage, problems);
  author.Run();
}

}  // namespace usd_pbrt
