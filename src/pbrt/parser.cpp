// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0

#include "pbrt/parser.h"

#include <cctype>
#include <cmath>
#include <cstddef>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "pbrt/tokenizer.h"
#include "usd_scene_import/io/file_read.h"
#include "usd_scene_import/io/math.h"
#include "usd_scene_import/io/number.h"
#include "usd_scene_import/io/problems.h"

namespace usd_pbrt {

namespace {

using usd_scene_import::AddError;
using usd_scene_import::AddNote;
using usd_scene_import::AddWarning;
using usd_scene_import::AddDropped;
using usd_scene_import::Mat4;
using usd_scene_import::Mat4Identity;
using usd_scene_import::Mat4Multiply;
using usd_scene_import::Problems;

constexpr int kMaxIncludeDepth = 16;
constexpr int kMaxIncludeDirectives = 100000;

// Directive and shape names that may appear in a message: the ones pbrt-v4
// defines. Anything else is reported without its text.
bool IsKnownName(std::string_view name) {
  static const std::set<std::string_view> known = {
      "Accelerator", "ActiveTransform", "AreaLightSource", "Attribute", "AttributeBegin",
      "AttributeEnd", "Camera", "ColorSpace", "ConcatTransform", "CoordSysTransform",
      "CoordinateSystem", "Film", "Identity", "Import", "Include", "Integrator", "LightSource",
      "LookAt", "MakeNamedMaterial", "MakeNamedMedium", "Material", "MediumInterface",
      "NamedMaterial", "ObjectBegin", "ObjectEnd", "ObjectInstance", "Option", "PixelFilter",
      "ReverseOrientation", "Rotate", "Sampler", "Scale", "Shape", "Texture", "Transform",
      "TransformBegin", "TransformEnd", "TransformTimes", "Translate", "WorldBegin", "WorldEnd"};
  return known.count(name) > 0;
}

std::string Named(std::string_view name) {
  return IsKnownName(name) ? std::string(name) : std::string("unknown directive");
}

// The render settings pbrt-v4 defines, by directive: types and parameter
// names that may appear in a message (anything else is counted, not quoted).
struct RenderSettingNames {
  std::set<std::string_view> types;
  std::set<std::string_view> params;
};

const RenderSettingNames& IntegratorNames() {
  static const RenderSettingNames names = {
      {"ambientocclusion", "bdpt", "function", "lightpath", "mlt", "path", "randomwalk",
       "simplepath", "simplevolpath", "sppm", "volpath"},
      {"bootstrapsamples", "chains", "cossample", "largestepprobability", "lightsampler",
       "maxdepth", "maxdistance", "mutationsperpixel", "photonsperiteration", "radius",
       "regularize", "samplebsdf", "samplelights", "seed", "sigma", "visualizestrategies",
       "visualizeweights"}};
  return names;
}

const RenderSettingNames& SamplerNames() {
  static const RenderSettingNames names = {
      {"halton", "independent", "paddedsobol", "pmj02bn", "sobol", "stratified", "zsobol"},
      {"jitter", "pixelsamples", "randomization", "seed", "xsamples", "ysamples"}};
  return names;
}

const RenderSettingNames& PixelFilterNames() {
  static const RenderSettingNames names = {
      {"box", "gaussian", "mitchell", "sinc", "triangle"},
      {"B", "C", "radius", "sigma", "tau", "xradius", "yradius"}};
  return names;
}

const RenderSettingNames& OptionNames() {
  static const RenderSettingNames names = {
      {},
      {"disablepixeljitter", "disabletexturefiltering", "disablewavelengthjitter",
       "displacementedgescale", "forcediffuse", "msereferenceimage", "msereferenceout",
       "pixelstats", "rendercoordsys", "seed", "wavefront"}};
  return names;
}

// "<directive> is not converted: type "t"; settings "a", "b"; 1 unknown
// setting". `type` empty: no type is named; `skip` names the parameters left
// out. Only names pbrt-v4 defines are quoted.
std::string NotConverted(std::string_view directive, std::string_view type,
                         const RenderSettingNames& names, const ParamList& params,
                         std::initializer_list<std::string_view> skip) {
  std::vector<std::string> parts;
  if (!type.empty())
    parts.push_back(names.types.count(type) ? "type \"" + std::string(type) + "\""
                                            : std::string("an unknown type"));
  std::vector<std::string> settings;
  int unknown = 0;
  for (const Param& p : params.items()) {
    bool skipped = false;
    for (std::string_view s : skip) skipped = skipped || p.name == s;
    if (skipped) continue;
    if (!names.params.count(p.name)) {
      ++unknown;
      continue;
    }
    const std::string quoted = "\"" + p.name + "\"";
    bool seen = false;
    for (const std::string& s : settings) seen = seen || s == quoted;
    if (!seen) settings.push_back(quoted);
  }
  if (!settings.empty()) {
    std::string part = settings.size() == 1 ? "setting " : "settings ";
    for (size_t k = 0; k < settings.size(); ++k) part += (k > 0 ? ", " : "") + settings[k];
    parts.push_back(part);
  }
  if (unknown > 0)
    parts.push_back(std::to_string(unknown) + (unknown == 1 ? " unknown setting" : " unknown settings"));
  std::string message = std::string(directive) + " is not converted";
  for (size_t k = 0; k < parts.size(); ++k) message += (k > 0 ? "; " : ": ") + parts[k];
  return message;
}

bool IsNumericType(const std::string& t) {
  return t == "float" || t == "integer" || t == "point2" || t == "vector2" || t == "point3" ||
         t == "vector3" || t == "normal" || t == "rgb" || t == "blackbody";
}

std::string NormalizeType(const std::string& t) {
  if (t == "point") return "point3";
  if (t == "normal3") return "normal";
  if (t == "vector") return "vector3";
  if (t == "color") return "rgb";
  return t;
}

class Walker {
 public:
  Walker(const ParseOptions& options, SceneDescription* scene, Problems* problems)
      : options_(options), scene_(scene), problems_(problems) {
    named_coordinate_systems_["world"] = Ctm();
  }

  bool Run(std::string_view bytes, const std::string& dir, int depth);
  void Finish();
  bool world_begun() const { return world_begun_; }
  void MarkActive(const std::string& key) { include_stack_.push_back(key); }

 private:
  enum class Scope { kAttribute, kObject };

  // pbrt's transform set: the transforms at the start and at the end time.
  struct Ctm {
    Mat4 start = Mat4Identity();
    Mat4 end = Mat4Identity();
    bool animated() const { return start != end; }
  };

  struct State {
    Ctm ctm;
    bool active_start = true;
    bool active_end = true;
    bool reverse = false;
    MaterialRef material;
    int area_light = -1;
    std::string inside_medium, outside_medium;
    std::map<std::string, ParamList> attributes;
    std::string color_space = "srgb";
  };

  struct StackEntry {
    Scope scope;
    State state;
    int line;
  };

  void Error(int line, const std::string& message) {
    AddError(problems_, line, depth_ > 0 ? "in an included file: " + message : message);
  }
  void Warn(int line, const std::string& message) {
    AddDropped(problems_, line, depth_ > 0 ? "in an included file: " + message : message);
  }
  void Drop(int line, const std::string& what) {
    scene_->dropped.push_back({line, what});
    Warn(line, what);
  }
  // A render setting that is not converted: a plain warning (not refused
  // under invalidValues=refuse), as the scene itself is still complete.
  void WarnSetting(int line, const std::string& message) {
    AddWarning(problems_, line, depth_ > 0 ? "in an included file: " + message : message);
  }
  // A render setting that is not converted and changes only the noise or the
  // sharpness, not what the image shows: a note.
  void NoteSetting(int line, const std::string& message) {
    AddNote(problems_, line, depth_ > 0 ? "in an included file: " + message : message);
  }
  void Ignore(const std::string& what) {
    for (const std::string& s : scene_->ignored)
      if (s == what) return;
    scene_->ignored.push_back(what);
  }

  bool Directive(const std::vector<Token>& tokens, size_t* i);
  bool ReadStrings(const std::vector<Token>& tokens, size_t* i, int count, int line,
                   std::vector<std::string>* out);
  bool ReadNumbers(const std::vector<Token>& tokens, size_t* i, size_t count, int line,
                   std::vector<double>* out);
  bool ReadParams(const std::vector<Token>& tokens, size_t* i, ParamList* out);
  // Replaces the file name of a spectrum parameter by the file's samples, as
  // an inline spectrum. False (reported) when the file cannot be used.
  bool SpectrumFile(Param* p);
  void SkipArguments(const std::vector<Token>& tokens, size_t* i);

  void Transform(const Mat4& m, bool concat, int line);
  void NoteLightMotion(int line);
  bool Include(const std::string& file, bool is_import, int line);
  bool Pop(Scope scope, int line, const char* directive);
  void MergeAttributes(const char* target, ParamList* params) const;

  const ParseOptions& options_;
  SceneDescription* scene_;
  Problems* problems_;

  State state_;
  std::vector<StackEntry> stack_;
  std::map<std::string, Ctm> named_coordinate_systems_;
  ObjectDef* current_object_ = nullptr;
  ObjectDef scratch_object_;
  // ObjectBegin directives nested in the open object; their shapes join it.
  int nested_objects_ = 0;
  // An imported file cannot close the scopes of the file that imports it.
  size_t stack_floor_ = 0;
  std::set<std::string> object_names_;
  bool world_begun_ = false;
  bool light_motion_noted_ = false;

  int depth_ = 0;
  int include_count_ = 0;
  std::string dir_;
  std::vector<std::string> include_stack_;
  std::map<std::string, std::vector<double>> spectrum_files_;  // by path key
};

void Walker::NoteLightMotion(int line) {
  scene_->motion_dropped = true;
  if (light_motion_noted_) return;
  light_motion_noted_ = true;
  Drop(line, "a light with a different transform at the end time is not animated (pbrt does not "
             "animate lights); the start transform is used");
}

void Walker::Transform(const Mat4& m, bool concat, int /*line*/) {
  if (state_.active_start) state_.ctm.start = concat ? Mat4Multiply(state_.ctm.start, m) : m;
  if (state_.active_end) state_.ctm.end = concat ? Mat4Multiply(state_.ctm.end, m) : m;
}

bool Walker::ReadStrings(const std::vector<Token>& tokens, size_t* i, int count, int line,
                         std::vector<std::string>* out) {
  for (int k = 0; k < count; ++k) {
    if (*i >= tokens.size() || tokens[*i].kind != TokenKind::kString) {
      Error(line, "a directive is missing its quoted name or type");
      return false;
    }
    out->push_back(UnescapedString(tokens[*i]));
    ++*i;
  }
  return true;
}

bool Walker::ReadNumbers(const std::vector<Token>& tokens, size_t* i, size_t count, int line,
                         std::vector<double>* out) {
  bool bracket = false;
  if (*i < tokens.size() && tokens[*i].kind == TokenKind::kLBracket) {
    bracket = true;
    ++*i;
  }
  while (*i < tokens.size() && tokens[*i].kind == TokenKind::kNumber && out->size() < count) {
    out->push_back(tokens[*i].number);
    ++*i;
  }
  if (bracket) {
    if (*i >= tokens.size() || tokens[*i].kind != TokenKind::kRBracket) {
      Error(line, "a number list is not closed with ]");
      return false;
    }
    ++*i;
  }
  if (out->size() != count) {
    Error(line, "a directive has the wrong number of numbers");
    return false;
  }
  return true;
}

bool Walker::ReadParams(const std::vector<Token>& tokens, size_t* i, ParamList* out) {
  while (*i < tokens.size() && tokens[*i].kind == TokenKind::kString) {
    const Token& decl = tokens[*i];
    ++*i;
    // "type name": exactly two words.
    const std::string text = UnescapedString(decl);
    std::vector<std::string> words;
    {
      std::string w;
      for (char c : text) {
        if (c == ' ' || c == '\t') {
          if (!w.empty()) words.push_back(w);
          w.clear();
        } else {
          w += c;
        }
      }
      if (!w.empty()) words.push_back(w);
    }
    if (words.size() != 2) {
      Error(decl.line, "a parameter declaration must be \"type name\"");
      return false;
    }
    Param p;
    p.type = NormalizeType(words[0]);
    p.name = words[1];
    p.line = decl.line;

    std::vector<const Token*> values;
    if (*i < tokens.size() && tokens[*i].kind == TokenKind::kLBracket) {
      ++*i;
      while (*i < tokens.size() && tokens[*i].kind != TokenKind::kRBracket) {
        if (tokens[*i].kind == TokenKind::kLBracket) {
          Error(decl.line, "a parameter value list has a nested [");
          return false;
        }
        values.push_back(&tokens[*i]);
        ++*i;
      }
      if (*i >= tokens.size()) {
        Error(decl.line, "a parameter value list is not closed with ]");
        return false;
      }
      ++*i;
    } else if (*i < tokens.size() && (tokens[*i].kind == TokenKind::kNumber ||
                                      tokens[*i].kind == TokenKind::kString ||
                                      (tokens[*i].kind == TokenKind::kWord &&
                                       (tokens[*i].text == "true" || tokens[*i].text == "false")))) {
      values.push_back(&tokens[*i]);
      ++*i;
    } else {
      Error(decl.line, "a parameter has no value");
      return false;
    }

    bool ok = true;
    for (const Token* v : values) {
      if (p.type == "bool") {
        if (v->kind == TokenKind::kWord || v->kind == TokenKind::kString) {
          const std::string s = v->kind == TokenKind::kString ? UnescapedString(*v)
                                                              : std::string(v->text);
          if (s == "true") p.bools.push_back(true);
          else if (s == "false") p.bools.push_back(false);
          else ok = false;
        } else {
          ok = false;
        }
      } else if (IsNumericType(p.type)) {
        if (v->kind == TokenKind::kNumber) p.numbers.push_back(v->number);
        else ok = false;
      } else if (p.type == "spectrum") {
        if (v->kind == TokenKind::kNumber) p.numbers.push_back(v->number);
        else if (v->kind == TokenKind::kString) p.strings.push_back(UnescapedString(*v));
        else ok = false;
      } else {  // string, texture and types this reader does not know
        if (v->kind == TokenKind::kString) p.strings.push_back(UnescapedString(*v));
        else ok = false;
      }
    }
    if (!ok) {
      Warn(decl.line, "a parameter value does not fit its declared type; the parameter is ignored");
      scene_->dropped.push_back({decl.line, "a parameter with values of the wrong type"});
      continue;
    }
    if (p.type == "spectrum" && p.numbers.empty() && p.strings.size() == 1 &&
        !IsPbrtNamedSpectrum(p.strings[0]) && !SpectrumFile(&p))
      continue;
    out->Add(std::move(p));
  }
  return true;
}

bool Walker::SpectrumFile(Param* p) {
  const std::string file = p->strings[0];
  if (!options_.reader) {
    Drop(p->line, "the spectrum " + p->name + " names a file, which was not read (no file "
                  "access); the parameter is ignored");
    return false;
  }
  for (const std::string& candidate : CandidatePaths(dir_, options_.root_dir, file)) {
    if (!usd_scene_import::NetworkPathRefusal(candidate).empty()) continue;
    const std::string key = PathKey(candidate);
    auto cached = spectrum_files_.find(key);
    if (cached == spectrum_files_.end()) {
      std::string bytes, error;
      if (!options_.reader(candidate, &bytes, &error)) continue;
      std::vector<double> pairs;
      if (!ParseSpectrumFile(bytes, &pairs)) {
        Drop(p->line, "the file of spectrum " + p->name + " is not a list of increasing "
                      "wavelength and value pairs; the parameter is ignored");
        return false;
      }
      cached = spectrum_files_.emplace(key, std::move(pairs)).first;
    }
    p->numbers = cached->second;
    p->strings.clear();
    return true;
  }
  Drop(p->line, "the spectrum " + p->name + " is neither a pbrt named spectrum nor a file that "
                "can be read; the parameter is ignored");
  return false;
}

void Walker::SkipArguments(const std::vector<Token>& tokens, size_t* i) {
  while (*i < tokens.size()) {
    const Token& t = tokens[*i];
    if (t.kind == TokenKind::kWord && t.text != "true" && t.text != "false") break;
    ++*i;
  }
}

void Walker::MergeAttributes(const char* target, ParamList* params) const {
  auto it = state_.attributes.find(target);
  if (it != state_.attributes.end()) params->MergeDefaults(it->second);
}

bool Walker::Pop(Scope scope, int line, const char* directive) {
  if (stack_.size() <= stack_floor_) {
    Drop(line, std::string("unmatched ") + directive + " ignored");
    return false;
  }
  StackEntry top = std::move(stack_.back());
  stack_.pop_back();
  if (top.scope != scope)
    Warn(line, std::string(directive) + " does not match the Begin directive that is open");
  state_ = std::move(top.state);
  if (top.scope == Scope::kObject) {
    if (nested_objects_ > 0) --nested_objects_;
    else current_object_ = nullptr;
  }
  return true;
}

bool Walker::Include(const std::string& file, bool is_import, int line) {
  IncludeDirective record;
  record.is_import = is_import;
  record.file = file;
  record.line = line;
  scene_->includes.push_back(record);

  if (is_import && !world_begun_) {
    Drop(line, "Import before WorldBegin is not allowed in pbrt; the file is skipped");
    return true;
  }
  if (!options_.reader) {
    Drop(line, "an Include or Import file was not followed (no file access)");
    return true;
  }
  if (depth_ + 1 > kMaxIncludeDepth) {
    Drop(line, "Include nesting is too deep; the file is skipped");
    return true;
  }
  if (++include_count_ > kMaxIncludeDirectives) {
    Drop(line, "too many Include directives; the file is skipped");
    return true;
  }

  for (const std::string& candidate : CandidatePaths(dir_, options_.root_dir, file)) {
    if (!usd_scene_import::NetworkPathRefusal(candidate).empty()) continue;
    const std::string key = PathKey(candidate);
    bool cycle = false;
    for (const std::string& active : include_stack_) cycle = cycle || active == key;
    std::string bytes, error;
    if (!options_.reader(candidate, &bytes, &error)) continue;
    if (cycle) {
      Drop(line, "an Include cycle was cut; the file is skipped");
      return true;
    }
    include_stack_.push_back(key);
    const std::string saved_dir = dir_;
    // Include is text substitution: the state continues. Import parses in a
    // copy of the graphics state and of the coordinate systems that is thrown
    // away at the end of the file; shapes, lights and named things it defines
    // stay in the scene.
    State saved_state;
    std::map<std::string, Ctm> saved_systems;
    // While an object is open, the file cannot close it (stack_floor_) and its
    // ObjectBegin directives nest, so scene_->objects does not grow under the
    // pointer.
    ObjectDef* saved_object = current_object_;
    const int saved_nested = nested_objects_;
    const size_t saved_stack = stack_.size();
    const size_t saved_floor = stack_floor_;
    if (is_import) {
      saved_state = state_;
      saved_systems = named_coordinate_systems_;
      stack_floor_ = saved_stack;
    }
    ++depth_;
    const bool ok = Run(bytes, DirectoryOf(candidate), depth_);
    --depth_;
    if (is_import) {
      while (stack_.size() > saved_stack) {
        Warn(stack_.back().line, "AttributeBegin is never closed in an imported file");
        stack_.pop_back();
      }
      state_ = std::move(saved_state);
      named_coordinate_systems_ = std::move(saved_systems);
      current_object_ = saved_object;
      nested_objects_ = saved_nested;
      stack_floor_ = saved_floor;
    }
    dir_ = saved_dir;
    include_stack_.pop_back();
    return ok;
  }
  Drop(line, "an Include or Import file cannot be read (missing, not a regular file, refused "
             "path or too large); it is skipped");
  return true;
}

bool Walker::Run(std::string_view bytes, const std::string& dir, int /*depth*/) {
  std::vector<Token> tokens;
  if (!Tokenize(bytes, &tokens, problems_)) return false;
  dir_ = dir;
  size_t i = 0;
  while (i < tokens.size()) {
    if (tokens[i].kind != TokenKind::kWord) {
      Error(tokens[i].line, "a value appears where a directive name is expected");
      return false;
    }
    if (!Directive(tokens, &i)) return false;
  }
  return true;
}

bool Walker::Directive(const std::vector<Token>& tokens, size_t* ip) {
  size_t& i = *ip;
  const Token& head = tokens[i++];
  const std::string_view name = head.text;
  const int line = head.line;
  std::vector<std::string> args;
  std::vector<double> nums;
  ParamList params;

  // --- transforms ---
  if (name == "Identity") {
    Transform(Mat4Identity(), false, line);
    return true;
  }
  if (name == "Translate") {
    if (!ReadNumbers(tokens, &i, 3, line, &nums)) return false;
    Transform(usd_scene_import::TranslateMatrix(nums[0], nums[1], nums[2]), true, line);
    return true;
  }
  if (name == "Scale") {
    if (!ReadNumbers(tokens, &i, 3, line, &nums)) return false;
    Transform(usd_scene_import::ScaleMatrix(nums[0], nums[1], nums[2]), true, line);
    return true;
  }
  if (name == "Rotate") {
    if (!ReadNumbers(tokens, &i, 4, line, &nums)) return false;
    Transform(usd_scene_import::RotateMatrix(nums[0], nums[1], nums[2], nums[3]), true, line);
    return true;
  }
  if (name == "LookAt") {
    if (!ReadNumbers(tokens, &i, 9, line, &nums)) return false;
    Mat4 m;
    if (!usd_scene_import::PbrtLookAt({nums[0], nums[1], nums[2]}, {nums[3], nums[4], nums[5]},
                                      {nums[6], nums[7], nums[8]}, &m)) {
      Drop(line, "LookAt with a degenerate eye, target or up vector is ignored");
      return true;
    }
    Transform(m, true, line);
    return true;
  }
  if (name == "Transform" || name == "ConcatTransform") {
    // The 16 numbers are the matrix column by column, the layout of a Mat4.
    if (!ReadNumbers(tokens, &i, 16, line, &nums)) return false;
    Mat4 m;
    for (int k = 0; k < 16; ++k) m[k] = nums[k];
    Transform(m, name == "ConcatTransform", line);
    return true;
  }
  if (name == "CoordinateSystem") {
    if (!ReadStrings(tokens, &i, 1, line, &args)) return false;
    named_coordinate_systems_[args[0]] = state_.ctm;
    return true;
  }
  if (name == "CoordSysTransform") {
    if (!ReadStrings(tokens, &i, 1, line, &args)) return false;
    auto it = named_coordinate_systems_.find(args[0]);
    if (it == named_coordinate_systems_.end()) {
      Drop(line, "CoordSysTransform names a coordinate system that is not defined; ignored");
    } else {
      // pbrt replaces the whole transform set, whatever ActiveTransform says.
      state_.ctm = it->second;
    }
    return true;
  }
  if (name == "ActiveTransform") {
    if (i >= tokens.size() || tokens[i].kind != TokenKind::kWord ||
        (tokens[i].text != "StartTime" && tokens[i].text != "EndTime" &&
         tokens[i].text != "All")) {
      Error(line, "ActiveTransform needs StartTime, EndTime or All");
      return false;
    }
    const std::string_view which = tokens[i++].text;
    state_.active_start = which != "EndTime";
    state_.active_end = which != "StartTime";
    return true;
  }
  if (name == "TransformTimes") {
    if (!ReadNumbers(tokens, &i, 2, line, &nums)) return false;
    if (world_begun_) {
      Drop(line, "TransformTimes after WorldBegin is ignored");
      return true;
    }
    if (!std::isfinite(nums[0]) || !std::isfinite(nums[1]) || nums[1] < nums[0]) {
      Drop(line, "TransformTimes with an end before the start is ignored");
      return true;
    }
    scene_->transform_start_time = nums[0];
    scene_->transform_end_time = nums[1];
    return true;
  }
  if (name == "ReverseOrientation") {
    state_.reverse = !state_.reverse;
    return true;
  }

  // --- scopes ---
  if (name == "AttributeBegin") {
    stack_.push_back({Scope::kAttribute, state_, line});
    return true;
  }
  if (name == "TransformBegin") {
    // pbrt-v4 reads TransformBegin as AttributeBegin: the whole graphics state
    // is saved, not only the transform.
    stack_.push_back({Scope::kAttribute, state_, line});
    return true;
  }
  if (name == "AttributeEnd") {
    Pop(Scope::kAttribute, line, "AttributeEnd");
    return true;
  }
  if (name == "TransformEnd") {
    Pop(Scope::kAttribute, line, "TransformEnd");
    return true;
  }
  if (name == "ObjectBegin") {
    if (!ReadStrings(tokens, &i, 1, line, &args)) return false;
    stack_.push_back({Scope::kObject, state_, line});
    if (current_object_) {
      Drop(line, "a nested ObjectBegin is not supported; its shapes join the outer object");
      ++nested_objects_;
      return true;
    }
    if (!object_names_.insert(args[0]).second) {
      Drop(line, "an object name is defined twice; the second definition is ignored");
      // Shapes of the second definition go to a scratch object.
      scratch_object_ = ObjectDef();
      current_object_ = &scratch_object_;
      return true;
    }
    ObjectDef object;
    object.name = args[0];
    object.line = line;
    scene_->objects.push_back(std::move(object));
    current_object_ = &scene_->objects.back();
    return true;
  }
  if (name == "ObjectEnd") {
    bool open = false;
    for (size_t k = stack_floor_; k < stack_.size(); ++k)
      if (stack_[k].scope == Scope::kObject) open = true;
    if (!current_object_ || !open) {
      Drop(line, "ObjectEnd without ObjectBegin ignored");
      return true;
    }
    // Pop the entries up to and including the object scope.
    while (!stack_.empty() && stack_.back().scope != Scope::kObject) stack_.pop_back();
    Pop(Scope::kObject, line, "ObjectEnd");
    return true;
  }
  if (name == "ObjectInstance") {
    if (!ReadStrings(tokens, &i, 1, line, &args)) return false;
    if (current_object_) {
      Drop(line, "ObjectInstance inside an object is not supported; ignored");
      return true;
    }
    InstanceDef instance;
    instance.name = args[0];
    instance.transform = state_.ctm.start;
    instance.transform_end = state_.ctm.end;
    instance.animated = state_.ctm.animated();
    instance.line = line;
    scene_->instances.push_back(std::move(instance));
    return true;
  }
  if (name == "WorldBegin") {
    world_begun_ = true;
    state_.ctm = Ctm();
    state_.active_start = state_.active_end = true;
    named_coordinate_systems_["world"] = Ctm();
    return true;
  }
  if (name == "WorldEnd") return true;

  // --- includes ---
  if (name == "Include" || name == "Import") {
    if (i >= tokens.size() || tokens[i].kind != TokenKind::kString) {
      Error(line, "Include or Import has no file name (a quoted string)");
      return false;
    }
    const std::string file = UnescapedString(tokens[i++]);
    return Include(file, name == "Import", line);
  }

  // --- scene-wide options ---
  if (name == "Camera") {
    if (!ReadStrings(tokens, &i, 1, line, &args) || !ReadParams(tokens, &i, &params)) return false;
    if (world_begun_) {
      Drop(line, "Camera after WorldBegin is ignored");
      return true;
    }
    scene_->camera.type = args[0];
    scene_->camera.params = std::move(params);
    scene_->camera.camera_from_world = state_.ctm.start;
    scene_->camera.camera_from_world_end = state_.ctm.end;
    scene_->camera.animated = state_.ctm.animated();
    scene_->camera.medium = state_.outside_medium;
    scene_->camera.line = line;
    scene_->camera.declared = true;
    scene_->camera.base_dir = dir_.empty() ? options_.base_dir : dir_;
    Ctm inverse;
    if (usd_scene_import::Mat4Invert(state_.ctm.start, &inverse.start) &&
        usd_scene_import::Mat4Invert(state_.ctm.end, &inverse.end))
      named_coordinate_systems_["camera"] = inverse;
    return true;
  }
  if (name == "Film") {
    if (!ReadStrings(tokens, &i, 1, line, &args) || !ReadParams(tokens, &i, &params)) return false;
    if (world_begun_) {
      Drop(line, "Film after WorldBegin is ignored");
      return true;
    }
    // pbrt clamps each sample's RGB components to maxcomponentvalue (default:
    // no clamp), which changes the converged image.
    if (const std::vector<double>* clamp = params.Numbers("maxcomponentvalue", {"float"});
        clamp && !clamp->empty() && std::isfinite((*clamp)[0]))
      WarnSetting(line, "the Film setting \"maxcomponentvalue\" is not converted: pbrt clamps "
                        "each sample's RGB components to it, the renderer does not");
    scene_->film.type = args[0];
    scene_->film.params = std::move(params);
    scene_->film.line = line;
    return true;
  }
  if (name == "Integrator") {
    if (!ReadStrings(tokens, &i, 1, line, &args) || !ReadParams(tokens, &i, &params)) return false;
    bool carried = false;
    if (!world_begun_) {
      // The integrators that bound the path length by "maxdepth" (default 5);
      // the others (ambientocclusion, function) have no depth.
      static const char* const kDepthIntegrators[] = {
          "path",   "volpath", "simplepath", "simplevolpath", "bdpt",
          "mlt",    "sppm",    "lightpath",  "randomwalk"};
      scene_->max_depth = 0;
      for (const char* t : kDepthIntegrators) {
        if (args[0] != t) continue;
        const int depth = params.Int("maxdepth", 5);
        if (depth >= 0) scene_->max_depth = depth + 1;
      }
      carried = scene_->max_depth > 0;
    }
    // Only the path depth is carried over; the type and the other settings
    // are not. The path tracers converge to the same image as the renderer:
    // their other settings change only the noise and are noted. Other types
    // change the converged image or the kind of noise and are warned about.
    // "regularize" changes the image (pbrt roughens near-specular BSDFs after
    // the first non-specular bounce, which removes caustic fireflies), so it
    // has a warning of its own.
    const bool regularize = params.Bool("regularize", false);
    if (regularize)
      WarnSetting(line, "the Integrator setting \"regularize\" is not converted: pbrt roughens "
                        "near-specular surfaces after the first non-specular bounce, the "
                        "renderer does not, so caustics and their fireflies remain");
    const std::string& type = args[0];
    const bool path_tracer =
        type == "path" || type == "volpath" || type == "simplepath" || type == "simplevolpath";
    const std::string message =
        NotConverted("Integrator", path_tracer ? "" : type, IntegratorNames(), params,
                     {"maxdepth", "regularize"});
    if (message != "Integrator is not converted") {
      if (path_tracer) NoteSetting(line, message);
      else WarnSetting(line, message);
    }
    Ignore(carried ? "Integrator (only maxdepth is carried over, as a renderer hint)"
                   : "Integrator");
    return true;
  }
  if (name == "Sampler" || name == "PixelFilter") {
    if (!ReadStrings(tokens, &i, 1, line, &args) || !ReadParams(tokens, &i, &params)) return false;
    // The renderer chooses its own sampling and pixel filter; they change the
    // noise pattern and the sharpness, not what the image shows.
    NoteSetting(line, NotConverted(name, args[0],
                                   name == "Sampler" ? SamplerNames() : PixelFilterNames(),
                                   params, {}));
    Ignore(std::string(name));
    return true;
  }
  if (name == "Accelerator") {
    // The acceleration structure does not change the image.
    if (!ReadStrings(tokens, &i, 1, line, &args) || !ReadParams(tokens, &i, &params)) return false;
    Ignore(std::string(name));
    return true;
  }
  if (name == "Option") {
    if (!ReadParams(tokens, &i, &params)) return false;
    NoteSetting(line, NotConverted("Option", "", OptionNames(), params, {}));
    Ignore("Option");
    return true;
  }
  if (name == "ColorSpace") {
    if (!ReadStrings(tokens, &i, 1, line, &args)) return false;
    std::string lower = args[0];
    for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (lower != "srgb" && lower != "rec2020" && lower != "dci-p3" && lower != "aces2065-1") {
      Drop(line, "an unknown colour space is ignored");
      return true;
    }
    state_.color_space = lower;
    scene_->color_space = lower;
    return true;
  }
  if (name == "Attribute") {
    if (!ReadStrings(tokens, &i, 1, line, &args) || !ReadParams(tokens, &i, &params)) return false;
    const std::string& target = args[0];
    if (target != "shape" && target != "light" && target != "material" && target != "medium" &&
        target != "texture") {
      Drop(line, "Attribute with an unknown target is ignored");
      return true;
    }
    for (Param p : params.items()) {
      p.color_space = state_.color_space;
      state_.attributes[target].Add(std::move(p));
    }
    return true;
  }

  // --- world content ---
  if (name == "Shape") {
    if (!ReadStrings(tokens, &i, 1, line, &args) || !ReadParams(tokens, &i, &params)) return false;
    Shape shape;
    shape.type = args[0];
    MergeAttributes("shape", &params);
    shape.params = std::move(params);
    shape.object_to_world = state_.ctm.start;
    shape.object_to_world_end = state_.ctm.end;
    shape.animated = state_.ctm.animated();
    if (shape.animated && state_.area_light >= 0 && !current_object_) {
      // pbrt stops with an error for an animated area light.
      Drop(line, "an area light shape with a different transform at the end time is not "
                 "animated; the start transform is used");
      shape.animated = false;
    }
    shape.reverse_orientation = state_.reverse;
    shape.material = state_.material;
    shape.area_light = current_object_ ? -1 : state_.area_light;
    if (current_object_ && state_.area_light >= 0)
      Drop(line, "an area light on a shape inside an object is ignored, as in pbrt");
    shape.inside_medium = state_.inside_medium;
    shape.outside_medium = state_.outside_medium;
    shape.base_dir = dir_.empty() ? options_.base_dir : dir_;
    shape.line = line;
    if (current_object_) current_object_->shapes.push_back(std::move(shape));
    else scene_->shapes.push_back(std::move(shape));
    return true;
  }
  if (name == "LightSource" || name == "AreaLightSource") {
    if (!ReadStrings(tokens, &i, 1, line, &args) || !ReadParams(tokens, &i, &params)) return false;
    LightDef light;
    light.type = args[0];
    MergeAttributes("light", &params);
    light.params = std::move(params);
    light.color_space = state_.color_space;
    light.object_to_world = state_.ctm.start;
    if (state_.ctm.animated()) NoteLightMotion(line);
    light.area = name == "AreaLightSource";
    light.line = line;
    scene_->lights.push_back(std::move(light));
    if (name == "AreaLightSource") state_.area_light = static_cast<int>(scene_->lights.size()) - 1;
    return true;
  }
  if (name == "Material") {
    if (!ReadStrings(tokens, &i, 1, line, &args) || !ReadParams(tokens, &i, &params)) return false;
    MaterialDef material;
    material.type = args[0];
    MergeAttributes("material", &params);
    material.params = std::move(params);
    material.color_space = state_.color_space;
    material.base_dir = dir_.empty() ? options_.base_dir : dir_;
    material.line = line;
    scene_->inline_materials.push_back(std::move(material));
    state_.material = {MaterialRef::Kind::kInline, "",
                       static_cast<int>(scene_->inline_materials.size()) - 1};
    return true;
  }
  if (name == "MakeNamedMaterial") {
    if (!ReadStrings(tokens, &i, 1, line, &args) || !ReadParams(tokens, &i, &params)) return false;
    MaterialDef material;
    material.name = args[0];
    material.type = params.String("type", "");
    MergeAttributes("material", &params);
    material.params = std::move(params);
    material.color_space = state_.color_space;
    material.base_dir = dir_.empty() ? options_.base_dir : dir_;
    material.line = line;
    scene_->named_materials[args[0]] = std::move(material);
    return true;
  }
  if (name == "NamedMaterial") {
    if (!ReadStrings(tokens, &i, 1, line, &args)) return false;
    state_.material = {MaterialRef::Kind::kNamed, args[0], -1};
    return true;
  }
  if (name == "Texture") {
    if (!ReadStrings(tokens, &i, 3, line, &args) || !ReadParams(tokens, &i, &params)) return false;
    TextureDef texture;
    texture.name = args[0];
    texture.value_type = args[1];
    texture.tex_class = args[2];
    MergeAttributes("texture", &params);
    texture.params = std::move(params);
    texture.color_space = state_.color_space;
    texture.object_to_world = state_.ctm.start;
    texture.base_dir = dir_.empty() ? options_.base_dir : dir_;
    texture.line = line;
    scene_->textures[{args[1], args[0]}] = std::move(texture);
    return true;
  }
  if (name == "MakeNamedMedium") {
    if (!ReadStrings(tokens, &i, 1, line, &args) || !ReadParams(tokens, &i, &params)) return false;
    MediumDef medium;
    medium.name = args[0];
    MergeAttributes("medium", &params);
    medium.params = std::move(params);
    medium.color_space = state_.color_space;
    medium.line = line;
    scene_->media[args[0]] = std::move(medium);
    return true;
  }
  if (name == "MediumInterface") {
    if (!ReadStrings(tokens, &i, 1, line, &args)) return false;
    std::string outside = args[0];
    if (i < tokens.size() && tokens[i].kind == TokenKind::kString) outside = UnescapedString(tokens[i++]);
    state_.inside_medium = args[0];
    state_.outside_medium = outside;
    return true;
  }

  // --- anything else ---
  Drop(line, IsKnownName(name) ? "directive " + Named(name) + " is not supported; ignored"
                               : "an unknown directive is ignored");
  SkipArguments(tokens, &i);
  return true;
}

void Walker::Finish() {
  for (const StackEntry& entry : stack_) {
    Warn(entry.line, entry.scope == Scope::kObject ? "ObjectBegin is never closed"
                                                        : "AttributeBegin is never closed");
  }
}

}  // namespace

bool ParseSpectrumFile(std::string_view bytes, std::vector<double>* pairs) {
  pairs->clear();
  auto starts_number = [](char c) {
    return std::isdigit(static_cast<unsigned char>(c)) || c == '.' || c == '-' || c == '+';
  };
  auto in_number = [](char c) {
    return std::isdigit(static_cast<unsigned char>(c)) || c == '.' || c == 'e' || c == 'E' ||
           c == '-' || c == '+';
  };
  size_t i = 0;
  while (i < bytes.size()) {
    const char c = bytes[i];
    if (c == '#') {
      while (i < bytes.size() && bytes[i] != '\n') ++i;
      continue;
    }
    if (std::isspace(static_cast<unsigned char>(c))) {
      ++i;
      continue;
    }
    if (!starts_number(c)) {
      pairs->clear();
      return false;
    }
    size_t end = i;
    while (end < bytes.size() && in_number(bytes[end])) ++end;
    if (end - i > 64) {
      pairs->clear();
      return false;
    }
    const std::string text(bytes.substr(i, end - i));
    double v = 0;
    size_t used = 0;
    if (!usd_scene_import::ParseCNumber(text, &v, &used) || used != text.size() ||
        !std::isfinite(v)) {
      pairs->clear();
      return false;
    }
    pairs->push_back(v);
    i = end;
  }
  bool ok = !pairs->empty() && pairs->size() % 2 == 0;
  for (size_t k = 2; ok && k < pairs->size(); k += 2) ok = (*pairs)[k] > (*pairs)[k - 2];
  if (!ok) pairs->clear();
  return ok;
}

bool IsPbrtNamedSpectrum(const std::string& name) {
  static const std::set<std::string> fixed = {
      "glass-BK7", "glass-BAF10", "glass-FK51A", "glass-LASF9", "glass-F5", "glass-F10",
      "glass-F11", "stdillum-A", "stdillum-D50", "stdillum-D65", "stdillum-F1", "stdillum-F2",
      "stdillum-F3", "stdillum-F4", "stdillum-F5", "stdillum-F6", "stdillum-F7", "stdillum-F8",
      "stdillum-F9", "stdillum-F10", "stdillum-F11", "stdillum-F12", "illum-acesD60"};
  if (fixed.count(name)) return true;
  static const std::set<std::string> metals = {"Ag", "Al", "Au", "Cu", "CuZn", "MgO", "TiO2"};
  for (const char* suffix : {"-eta", "-k"}) {
    const std::string s(suffix);
    if (name.rfind("metal-", 0) == 0 && name.size() > 6 + s.size() &&
        name.compare(name.size() - s.size(), s.size(), s) == 0 &&
        metals.count(name.substr(6, name.size() - 6 - s.size())))
      return true;
  }
  static const std::set<std::string> cameras = {
      "canon_eos_100d", "canon_eos_1dx_mkii", "canon_eos_200d", "canon_eos_200d_mkii",
      "canon_eos_5d", "canon_eos_5d_mkii", "canon_eos_5d_mkiii", "canon_eos_5d_mkiv",
      "canon_eos_5ds", "canon_eos_m", "hasselblad_l1d_20c", "nikon_d810", "nikon_d850",
      "sony_ilce_6400", "sony_ilce_7m3", "sony_ilce_7rm3", "sony_ilce_9"};
  if (name.size() > 2 && name[name.size() - 2] == '_') {
    const char channel = name.back();
    if ((channel == 'r' || channel == 'g' || channel == 'b') &&
        cameras.count(name.substr(0, name.size() - 2)))
      return true;
  }
  return false;
}

bool ParsePbrtScene(std::string_view bytes, const ParseOptions& options, SceneDescription* scene,
                    Problems* problems) {
  SceneDescription result;
  Walker walker(options, &result, problems);
  if (!options.root_file.empty()) walker.MarkActive(PathKey(options.root_file));
  if (!walker.Run(bytes, options.base_dir, 0)) return false;
  walker.Finish();
  if (!walker.world_begun()) {
    AddError(problems, 0, "not a pbrt-v4 scene: no WorldBegin directive found");
    return false;
  }
  *scene = std::move(result);
  return true;
}

bool ParsePbrtScene(std::string_view bytes, SceneDescription* scene, Problems* problems) {
  return ParsePbrtScene(bytes, ParseOptions(), scene, problems);
}

}  // namespace usd_pbrt
