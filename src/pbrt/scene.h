// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// The scene description a pbrt file is read into: plain data with no OpenUSD
// types. The parser fills it, the geometry step turns shapes into meshes, the
// authoring step turns it into USD.

#ifndef USD_PBRT_SCENE_H
#define USD_PBRT_SCENE_H

#include <initializer_list>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "usd_scene_import/io/math.h"

namespace usd_pbrt {

using usd_scene_import::Mat4;

// One entry of a parameter list: `"float fov" [ 45 ]`. The type is normalised
// (point -> point3, normal3 -> normal, vector -> vector3, color -> rgb). Only
// the value list that fits the type is filled: `numbers` for float, integer,
// point2/3, vector2/3, normal, rgb, blackbody and numeric spectra; `strings`
// for string, texture and named spectra; `bools` for bool.
struct Param {
  std::string type;
  std::string name;
  std::vector<double> numbers;
  std::vector<std::string> strings;
  std::vector<bool> bools;
  int line = 0;
  // The colour space of an `Attribute` default (pbrt keeps the one in effect
  // at the Attribute directive); empty: that of the directive using it.
  std::string color_space;
};

class ParamList {
 public:
  void Add(Param param);
  const std::vector<Param>& items() const { return items_; }
  bool empty() const { return items_.empty(); }

  // The parameter called `name` whose type is one of `types`; null if none.
  const Param* Find(std::string_view name, std::initializer_list<std::string_view> types) const;
  const Param* FindAny(std::string_view name) const;

  // Typed lookups with a default. A parameter of another type counts as absent.
  double Float(std::string_view name, double fallback) const;
  int Int(std::string_view name, int fallback) const;
  bool Bool(std::string_view name, bool fallback) const;
  std::string String(std::string_view name, const std::string& fallback) const;
  // The numbers of a parameter of one of `types`, or null.
  const std::vector<double>* Numbers(std::string_view name,
                                     std::initializer_list<std::string_view> types) const;

  // Adds the parameters of `defaults` that this list does not have yet
  // (the `Attribute` directive).
  void MergeDefaults(const ParamList& defaults);

 private:
  std::vector<Param> items_;
};

// `v` with up to 9 significant digits ("%.9g") and a '.' decimal point
// whatever the process locale is.
std::string FormatNumber(double v);

// A thing the reader did not carry over, for the layer note and the log.
struct Dropped {
  int line = 0;
  std::string what;  // names a construct, never file content
};

// A material reference of a shape: none, a name (NamedMaterial) or an inline
// Material (index into SceneDescription::inline_materials).
struct MaterialRef {
  enum class Kind { kNone, kNamed, kInline };
  Kind kind = Kind::kNone;
  std::string name;
  int index = -1;
};

// pbrt's RGB colour spaces, by the names of the ColorSpace directive in lower
// case: "srgb" (the default), "rec2020", "dci-p3" (P3 primaries with the D65
// white) and "aces2065-1". RGB values of a directive are in the colour space
// in effect there (part of the graphics state).

struct MaterialDef {
  std::string name;  // empty for inline materials
  std::string type;
  ParamList params;
  std::string color_space = "srgb";
  std::string base_dir;  // directory of the file the directive is in
  int line = 0;
};

struct TextureDef {
  std::string name;
  // The transform at the directive (start time): pbrt's texture space for the
  // planar, spherical and cylindrical mappings.
  Mat4 object_to_world = usd_scene_import::Mat4Identity();
  std::string value_type;  // "spectrum" or "float"
  std::string tex_class;   // "imagemap", "checkerboard", ...
  ParamList params;
  std::string color_space = "srgb";
  std::string base_dir;  // directory of the file the directive is in
  int line = 0;
};

struct MediumDef {
  std::string name;
  ParamList params;
  std::string color_space = "srgb";
  int line = 0;
};

struct LightDef {
  std::string type;
  ParamList params;
  std::string color_space = "srgb";
  Mat4 object_to_world = usd_scene_import::Mat4Identity();
  bool area = false;  // from AreaLightSource
  int line = 0;
};

struct Shape {
  std::string type;
  ParamList params;
  Mat4 object_to_world = usd_scene_import::Mat4Identity();
  // The transform at the end time; meaningful when `animated` (the two
  // transforms differ, pbrt's animated shape).
  Mat4 object_to_world_end = usd_scene_import::Mat4Identity();
  bool animated = false;
  bool reverse_orientation = false;
  MaterialRef material;
  int area_light = -1;  // index into SceneDescription::lights, or -1
  std::string inside_medium, outside_medium;
  std::string base_dir;  // directory of the file the directive is in
  int line = 0;
};

// ObjectBegin ... ObjectEnd. Shape transforms are the full transforms at the
// shape, as pbrt uses them; an instance multiplies its own on the left.
struct ObjectDef {
  std::string name;
  std::vector<Shape> shapes;
  int line = 0;
};

struct InstanceDef {
  std::string name;
  Mat4 transform = usd_scene_import::Mat4Identity();
  Mat4 transform_end = usd_scene_import::Mat4Identity();  // when `animated`
  bool animated = false;
  int line = 0;
};

// An Include or Import directive, with the file name as written.
struct IncludeDirective {
  bool is_import = false;
  std::string file;
  int line = 0;
};

struct CameraDef {
  std::string type = "perspective";
  ParamList params;
  Mat4 camera_from_world = usd_scene_import::Mat4Identity();
  Mat4 camera_from_world_end = usd_scene_import::Mat4Identity();  // when `animated`
  bool animated = false;
  std::string medium;  // the outside medium in effect at the Camera directive
  int line = 0;
  bool declared = false;  // false: pbrt's default camera (perspective, identity)
  std::string base_dir;   // directory of the file the directive is in (lensfile)
};

struct FilmDef {
  std::string type = "rgb";
  ParamList params;
  int line = 0;
};

struct SceneDescription {
  // pbrt scene files carry no version; this reader targets pbrt-v4.
  std::string version = "v4";
  std::vector<IncludeDirective> includes;

  CameraDef camera;
  FilmDef film;
  std::string color_space;  // last valid ColorSpace directive, "" when none

  std::vector<Shape> shapes;
  std::vector<ObjectDef> objects;
  std::vector<InstanceDef> instances;
  std::vector<LightDef> lights;  // LightSource and AreaLightSource directives

  // Kept as data for the materials step.
  std::map<std::string, MaterialDef> named_materials;
  std::vector<MaterialDef> inline_materials;
  // Keyed by value type ("float" or "spectrum") and name: pbrt keeps the two
  // kinds of textures apart, so a float and a spectrum texture may share a name.
  std::map<std::pair<std::string, std::string>, TextureDef> textures;
  std::map<std::string, MediumDef> media;

  // The times of the start and end transforms (TransformTimes; pbrt's
  // defaults).
  double transform_start_time = 0;
  double transform_end_time = 1;
  // True when a light was given a different transform for the end time: pbrt
  // uses the start transform, and so does this reader.
  bool motion_dropped = false;

  std::vector<Dropped> dropped;
  // The integrator's maximum path depth for the renderer, counted as path
  // vertices after the camera ray (pbrt's maxdepth + 1: maxdepth 0 shows
  // emission only). The default is that of pbrt's default integrator,
  // volpath at maxdepth 5. 0: the integrator has no depth, nothing is authored.
  int max_depth = 6;
  // Directives that were read and deliberately not used (render settings).
  std::vector<std::string> ignored;
};

}  // namespace usd_pbrt

#endif  // USD_PBRT_SCENE_H
