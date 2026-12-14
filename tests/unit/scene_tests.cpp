// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// Parameter lists, the graphics state walk, objects and Include.

#include <string>
#include <vector>

#include "pbrt/parser.h"
#include "test_support.h"
#include "test_util.h"

using namespace usd_pbrt;
using namespace test_util;
using usd_scene_import::HasError;

// ---------------------------------------------------------------------------
// Parameter lists

TEST(ParameterListsKeepTypesAndValues) {
  const SceneDescription scene = ParseOk(
      "WorldBegin\n"
      "Shape \"trianglemesh\"\n"
      "  \"point P\" [ 0 0 0 1 0 0 0 1 0 ] \"integer indices\" [0 1 2]\n"
      "  \"normal3 N\" [ 0 0 1 0 0 1 0 0 1 ] \"vector V\" [1 2 3]\n"
      "  \"color Kd\" [ 0.1 0.2 0.3 ] \"float scale\" 2.5 \"integer n\" [ 7 ]\n"
      "  \"bool a\" true \"bool b\" [ false ] \"bool c\" \"true\" \"string s\" \"a # b\"\n"
      "  \"texture t\" \"checks\" \"spectrum sp\" \"metal-Cu-eta\" \"blackbody bb\" [ 5500 ]\n");
  CHECK_EQ(scene.shapes.size(), size_t(1));
  const ParamList& p = scene.shapes[0].params;
  CHECK(p.Find("P", {"point3"}) != nullptr);  // "point" is read as point3
  CHECK_EQ(p.Find("P", {"point3"})->numbers.size(), size_t(9));
  CHECK(p.Find("N", {"normal"}) != nullptr);  // "normal3" is read as normal
  CHECK(p.Find("V", {"vector3"}) != nullptr);
  CHECK(p.Find("Kd", {"rgb"}) != nullptr);  // "color" is read as rgb
  CHECK_NEAR(p.Float("scale", 0), 2.5, 0);
  CHECK_EQ(p.Int("n", 0), 7);
  CHECK(p.Bool("a", false));
  CHECK(!p.Bool("b", true));
  CHECK(p.Bool("c", false));
  CHECK_EQ(p.String("s", ""), std::string("a # b"));
  CHECK_EQ(p.Find("t", {"texture"})->strings[0], std::string("checks"));
  CHECK_EQ(p.Find("sp", {"spectrum"})->strings[0], std::string("metal-Cu-eta"));
  CHECK_NEAR(p.Find("bb", {"blackbody"})->numbers[0], 5500, 0);
  // A lookup with the wrong type finds nothing.
  CHECK(p.Find("scale", {"integer"}) == nullptr);
}

TEST(MalformedParameterListsAreErrors) {
  SceneDescription scene;
  for (const char* text : {"WorldBegin Shape \"s\" \"float\" [1]",
                           "WorldBegin Shape \"s\" \"float a b\" [1]",
                           "WorldBegin Shape \"s\" \"float a\" [1",
                           "WorldBegin Shape \"s\" \"float a\" [[1]]",
                           "WorldBegin Shape \"s\" \"float a\" Shape",
                           "WorldBegin Shape"}) {
    Problems problems;
    CHECK(!ParsePbrtScene(text, &scene, &problems));
    CHECK(HasError(problems));
  }
}

TEST(AValueOfTheWrongTypeDropsOnlyThatParameter) {
  Problems problems;
  const SceneDescription scene = ParseOk(
      "WorldBegin Shape \"sphere\" \"float radius\" \"two\" \"float zmax\" 1\n", &problems);
  const ParamList& p = scene.shapes[0].params;
  CHECK(p.FindAny("radius") == nullptr);
  CHECK(p.FindAny("zmax") != nullptr);
  CHECK_EQ(scene.dropped.size(), size_t(1));
  CHECK(!MessageContains(problems, "two"));
}

TEST(UnknownDirectivesAreRecordedWithoutQuotingThem) {
  Problems problems;
  const SceneDescription scene = ParseOk(
      "WorldBegin\nSecretDirective \"x y\" [ 1 2 ] \"bool z\" true\nShape \"sphere\"\n"
      "Accelerator \"bvh\"\nWorldEnd\n",
      &problems);
  CHECK_EQ(scene.shapes.size(), size_t(1));  // the arguments were skipped
  CHECK_EQ(scene.dropped.size(), size_t(1));
  CHECK_EQ(scene.dropped[0].line, 2);
  CHECK(!MessageContains(problems, "SecretDirective"));
  CHECK(!problems.empty());
  CHECK_EQ(scene.ignored.size(), size_t(1));  // Accelerator
}

// ---------------------------------------------------------------------------
// Render settings that are not converted

namespace {

// The problems of `severity` (not refused ones) whose message holds `text`.
int SettingProblems(const Problems& problems, usd_scene_import::Severity severity,
                    const std::string& text) {
  int count = 0;
  for (const auto& p : problems)
    if (p.severity == severity && !p.dropped && p.message.find(text) != std::string::npos) ++count;
  return count;
}
int SettingWarnings(const Problems& problems, const std::string& text) {
  return SettingProblems(problems, usd_scene_import::Severity::kWarning, text);
}
int SettingNotes(const Problems& problems, const std::string& text) {
  return SettingProblems(problems, usd_scene_import::Severity::kNote, text);
}

}  // namespace

TEST(IntegratorRegularizeIsReportedNotConverted) {
  Problems problems;
  const SceneDescription scene = ParseOk(
      "Integrator \"volpath\" \"integer maxdepth\" 3\n  \"bool regularize\" true\nWorldBegin\n",
      &problems);
  CHECK_EQ(scene.max_depth, 4);  // maxdepth is still carried over
  CHECK_EQ(SettingWarnings(problems, "\"regularize\" is not converted"), 1);
  CHECK_EQ(problems.size(), size_t(1));
  CHECK_EQ(problems[0].line, 1);
  CHECK(scene.dropped.empty());
  CHECK(!HasError(problems));

  // pbrt's default (false) changes nothing and is not reported.
  Problems off;
  ParseOk("Integrator \"path\" \"bool regularize\" false\nWorldBegin\n", &off);
  CHECK(off.empty());
  // A plain path tracer with only maxdepth: nothing to report.
  Problems plain;
  ParseOk("Integrator \"volpath\" \"integer maxdepth\" 7\nWorldBegin\n", &plain);
  CHECK(plain.empty());
}

TEST(OtherIntegratorSettingsAndTypesAreReported) {
  Problems problems;
  ParseOk("Integrator \"volpath\" \"string lightsampler\" \"power\" \"bool regularize\" true\n"
          "WorldBegin\n",
          &problems);
  CHECK_EQ(problems.size(), size_t(2));
  // A path tracer's other settings change only the noise: a note.
  CHECK_EQ(SettingNotes(problems, "Integrator is not converted: setting \"lightsampler\""), 1);
  CHECK_EQ(SettingWarnings(problems, "\"regularize\""), 1);  // only its own warning names it

  Problems ao;
  ParseOk("Integrator \"ambientocclusion\" \"float maxdistance\" 2\nWorldBegin\n", &ao);
  CHECK_EQ(SettingWarnings(ao, "Integrator is not converted: type \"ambientocclusion\"; setting "
                               "\"maxdistance\""),
           1);
  Problems bdpt;
  ParseOk("Integrator \"bdpt\"\nWorldBegin\n", &bdpt);
  CHECK_EQ(SettingWarnings(bdpt, "Integrator is not converted: type \"bdpt\""), 1);

  // Names pbrt-v4 does not define are counted, never quoted.
  Problems unknown;
  ParseOk("Integrator \"secretintegrator\" \"float secretknob\" 1 \"float other\" 2\nWorldBegin\n",
          &unknown);
  CHECK_EQ(SettingWarnings(unknown, "Integrator is not converted: an unknown type; 2 unknown "
                                    "settings"),
           1);
  CHECK(!MessageContains(unknown, "secret"));
}

TEST(FilmMaxComponentValueIsReportedNotConverted) {
  Problems problems;
  ParseOk("Film \"rgb\" \"float maxcomponentvalue\" 10\nWorldBegin\n", &problems);
  CHECK_EQ(SettingWarnings(problems, "\"maxcomponentvalue\" is not converted"), 1);
  CHECK_EQ(problems.size(), size_t(1));
  // Without it (pbrt's default: no clamp), nothing is reported.
  Problems unclamped;
  ParseOk("Film \"rgb\" \"integer xresolution\" 64\nWorldBegin\n", &unclamped);
  CHECK(unclamped.empty());
}

TEST(SamplerPixelFilterAndOptionsAreNotedNotConverted) {
  Problems problems;
  const SceneDescription scene = ParseOk(
      "Sampler \"zsobol\" \"integer pixelsamples\" 1024\n"
      "PixelFilter \"gaussian\" \"float sigma\" 0.5 \"float secretwidth\" 1\n"
      "Option \"bool forcediffuse\" true\n"
      "Accelerator \"bvh\"\n"
      "WorldBegin\n",
      &problems);
  CHECK_EQ(problems.size(), size_t(3));  // the accelerator does not change the image
  CHECK_EQ(SettingNotes(problems, "Sampler is not converted: type \"zsobol\"; setting "
                                     "\"pixelsamples\""),
           1);
  CHECK_EQ(SettingNotes(problems, "PixelFilter is not converted: type \"gaussian\"; setting "
                                     "\"sigma\"; 1 unknown setting"),
           1);
  CHECK_EQ(SettingNotes(problems, "Option is not converted: setting \"forcediffuse\""), 1);
  CHECK(!MessageContains(problems, "secret"));
  CHECK_EQ(problems[0].line, 1);
  CHECK_EQ(problems[2].line, 3);
  CHECK(scene.dropped.empty());
  CHECK_EQ(scene.ignored.size(), size_t(4));
}

TEST(RenderSettingWarningsAreNotRefused) {
  // invalidValues=refuse turns only dropped content into errors; these
  // warnings are plain ones.
  Problems problems;
  ParseOk("Integrator \"path\" \"bool regularize\" true\nSampler \"halton\"\nWorldBegin\n",
          &problems);
  const size_t before = problems.size();
  CHECK(before > 0);
  CHECK(usd_scene_import::ApplyErrorPolicy(&problems, usd_scene_import::ErrorPolicy::kRefuse, 0));
  CHECK_EQ(problems.size(), before);
}

TEST(AValueWhereADirectiveIsExpectedIsAnError) {
  SceneDescription scene;
  Problems problems;
  CHECK(!ParsePbrtScene("WorldBegin \"stray\"", &scene, &problems));
  CHECK_EQ(problems[0].line, 1);
  CHECK(!MessageContains(problems, "stray"));
}

// ---------------------------------------------------------------------------
// Transforms and the graphics state

TEST(TransformsComposeOnTheRight) {
  const SceneDescription scene = ParseOk(
      "WorldBegin\n"
      "Translate 1 2 3\nScale 2 2 2\nShape \"sphere\"\n"  // T * S
      "Identity\nRotate 90 0 0 1\nShape \"sphere\"\n"     // +x -> +y
      "Identity\nTransform [ 1 0 0 0  0 1 0 0  0 0 1 0  5 6 7 1 ]\nShape \"sphere\"\n"
      "ConcatTransform [ 2 0 0 0  0 2 0 0  0 0 2 0  0 0 0 1 ]\nShape \"sphere\"\n");
  CHECK_EQ(scene.shapes.size(), size_t(4));
  CheckPoint(Apply(scene.shapes[0].object_to_world, {1, 1, 1}), {3, 4, 5});
  CheckPoint(Apply(scene.shapes[1].object_to_world, {1, 0, 0}), {0, 1, 0});
  // Transform lists the matrix column by column.
  CheckPoint(Apply(scene.shapes[2].object_to_world, {1, 2, 3}), {6, 8, 10});
  // ConcatTransform multiplies on the right: translate(5,6,7) * scale(2).
  CheckPoint(Apply(scene.shapes[3].object_to_world, {1, 1, 1}), {7, 8, 9});
}

TEST(NumbersMayBeBracketed) {
  const SceneDescription scene =
      ParseOk("WorldBegin Translate [ 1 2 3 ] Scale [2 2 2] Shape \"sphere\"");
  CheckPoint(Apply(scene.shapes[0].object_to_world, {1, 1, 1}), {3, 4, 5});
}

TEST(LookAtIsPbrtsCameraFromWorld) {
  const SceneDescription scene =
      ParseOk("LookAt 0 0 -5  0 0 0  0 1 0\nCamera \"perspective\"\nWorldBegin\n");
  const Mat4& m = scene.camera.camera_from_world;
  CheckPoint(Apply(m, {0, 0, -5}), {0, 0, 0});  // the eye is the origin
  CheckPoint(Apply(m, {0, 0, 0}), {0, 0, 5});   // the target is on +z
  CheckPoint(Apply(m, {1, 0, -5}), {1, 0, 0});  // +x stays right
  CHECK(usd_scene_import::Mat3Determinant(m) > 0);
  CHECK(scene.camera.declared);
}

TEST(ADegenerateLookAtIsIgnored) {
  Problems problems;
  const SceneDescription scene =
      ParseOk("LookAt 1 1 1  1 1 1  0 1 0\nCamera \"perspective\"\nWorldBegin\n", &problems);
  CheckPoint(Apply(scene.camera.camera_from_world, {1, 2, 3}), {1, 2, 3});
  CHECK_EQ(scene.dropped.size(), size_t(1));
}

TEST(AttributeScopesRestoreTheWholeState) {
  const SceneDescription scene = ParseOk(
      "WorldBegin\n"
      "NamedMaterial \"outer\"\n"
      "AttributeBegin\n"
      "  Translate 1 0 0\n  ReverseOrientation\n  NamedMaterial \"inner\"\n"
      "  Shape \"sphere\"\n"
      "AttributeEnd\n"
      "Shape \"sphere\"\n");
  CHECK_EQ(scene.shapes.size(), size_t(2));
  CHECK_NEAR(scene.shapes[0].object_to_world[12], 1, 0);
  CHECK(scene.shapes[0].reverse_orientation);
  CHECK_EQ(scene.shapes[0].material.name, std::string("inner"));
  CHECK_NEAR(scene.shapes[1].object_to_world[12], 0, 0);
  CHECK(!scene.shapes[1].reverse_orientation);
  CHECK_EQ(scene.shapes[1].material.name, std::string("outer"));
}

TEST(TransformBeginIsAttributeBeginAsInPbrtV4) {
  // pbrt-v4 parses TransformBegin/End as AttributeBegin/End: the whole graphics
  // state is saved, not only the transform.
  const SceneDescription scene = ParseOk(
      "WorldBegin\n"
      "TransformBegin\n  Translate 1 0 0\n  ReverseOrientation\n  NamedMaterial \"m\"\n"
      "TransformEnd\n"
      "Shape \"sphere\"\n");
  CHECK_NEAR(scene.shapes[0].object_to_world[12], 0, 0);
  CHECK(!scene.shapes[0].reverse_orientation);
  CHECK(scene.shapes[0].material.kind == MaterialRef::Kind::kNone);
}

TEST(ReverseOrientationToggles) {
  const SceneDescription scene = ParseOk(
      "WorldBegin ReverseOrientation Shape \"sphere\" ReverseOrientation Shape \"sphere\"");
  CHECK(scene.shapes[0].reverse_orientation);
  CHECK(!scene.shapes[1].reverse_orientation);
}

TEST(UnbalancedScopesAreWarnings) {
  Problems problems;
  const SceneDescription scene =
      ParseOk("WorldBegin AttributeEnd AttributeBegin Shape \"sphere\"\n", &problems);
  CHECK_EQ(scene.shapes.size(), size_t(1));
  CHECK(!HasError(problems));
  CHECK_EQ(problems.size(), size_t(2));  // the stray End, the open Begin
}

TEST(CoordinateSystemsAreNamedTransforms) {
  const SceneDescription scene = ParseOk(
      "Translate 0 0 5\nCamera \"perspective\"\n"  // cameraFromWorld = translate(0,0,5)
      "WorldBegin\n"
      "Translate 1 0 0\nCoordinateSystem \"mine\"\n"
      "Identity\nCoordSysTransform \"mine\"\nShape \"sphere\"\n"
      "CoordSysTransform \"camera\"\nShape \"sphere\"\n"
      "CoordSysTransform \"world\"\nShape \"sphere\"\n"
      "CoordSysTransform \"nowhere\"\nShape \"sphere\"\n");
  CHECK_EQ(scene.shapes.size(), size_t(4));
  CheckPoint(Apply(scene.shapes[0].object_to_world, {0, 0, 0}), {1, 0, 0});
  // "camera" is worldFromCamera, the inverse of the Camera transform.
  CheckPoint(Apply(scene.shapes[1].object_to_world, {0, 0, 0}), {0, 0, -5});
  CheckPoint(Apply(scene.shapes[2].object_to_world, {0, 0, 0}), {0, 0, 0});
  // An unknown name leaves the transform alone and is recorded.
  CheckPoint(Apply(scene.shapes[3].object_to_world, {0, 0, 0}), {0, 0, 0});
  CHECK_EQ(scene.dropped.size(), size_t(1));
}

TEST(CoordinateSystemsAreNotScopedByAttributes) {
  const SceneDescription scene = ParseOk(
      "WorldBegin\nAttributeBegin\nTranslate 2 0 0\nCoordinateSystem \"kept\"\nAttributeEnd\n"
      "CoordSysTransform \"kept\"\nShape \"sphere\"\n");
  CheckPoint(Apply(scene.shapes[0].object_to_world, {0, 0, 0}), {2, 0, 0});
}

TEST(WorldBeginResetsTheTransform) {
  const SceneDescription scene = ParseOk("Translate 3 0 0\nWorldBegin\nShape \"sphere\"");
  CheckPoint(Apply(scene.shapes[0].object_to_world, {0, 0, 0}), {0, 0, 0});
}

TEST(ActiveTransformSetsTheStartAndEndTransforms) {
  Problems problems;
  const SceneDescription scene = ParseOk(
      "TransformTimes 0.25 0.75\n"
      "WorldBegin\n"
      "ActiveTransform StartTime\nTranslate 1 0 0\n"
      "ActiveTransform EndTime\nTranslate 9 0 0\n"
      "ActiveTransform All\nScale 2 2 2\nShape \"sphere\"\n"
      "AttributeBegin\nIdentity\nShape \"sphere\"\nAttributeEnd\n",
      &problems);
  CHECK(!scene.motion_dropped);
  CHECK(scene.dropped.empty());
  CHECK_NEAR(scene.transform_start_time, 0.25, 0);
  CHECK_NEAR(scene.transform_end_time, 0.75, 0);
  const Shape& moving = scene.shapes[0];
  CHECK(moving.animated);
  CheckPoint(Apply(moving.object_to_world, {1, 0, 0}), {3, 0, 0});
  CheckPoint(Apply(moving.object_to_world_end, {1, 0, 0}), {11, 0, 0});
  // Identity sets both transforms: no motion.
  CHECK(!scene.shapes[1].animated);
}

TEST(TransformTimesDefaultsAndPlace) {
  const SceneDescription scene = ParseOk("WorldBegin\nShape \"sphere\"\n");
  CHECK_NEAR(scene.transform_start_time, 0, 0);
  CHECK_NEAR(scene.transform_end_time, 1, 0);
  CHECK(!scene.shapes[0].animated);
  Problems problems;
  const SceneDescription late = ParseOk("WorldBegin\nTransformTimes 2 3\n", &problems);
  CHECK_NEAR(late.transform_end_time, 1, 0);  // pbrt allows it before WorldBegin only
  CHECK_EQ(late.dropped.size(), size_t(1));
}

TEST(CameraInstancesAndLightsKeepTheirEndTransforms) {
  const SceneDescription scene = ParseOk(
      "ActiveTransform EndTime\nTranslate 0 0 -1\nActiveTransform All\n"
      "Camera \"perspective\"\n"
      "WorldBegin\nObjectBegin \"o\"\nShape \"sphere\"\nObjectEnd\n"
      "ActiveTransform EndTime\nTranslate 0 5 0\nActiveTransform All\n"
      "ObjectInstance \"o\"\nLightSource \"point\"\nLightSource \"point\"\n");
  CHECK(scene.camera.animated);
  CheckPoint(Apply(scene.camera.camera_from_world_end, {0, 0, 0}), {0, 0, -1});
  CHECK(scene.instances[0].animated);
  CheckPoint(Apply(scene.instances[0].transform_end, {0, 0, 0}), {0, 5, 0});
  // pbrt uses a light's start transform; the drop is recorded once.
  CHECK(scene.motion_dropped);
  CheckPoint(Apply(scene.lights[0].object_to_world, {0, 0, 0}), {0, 0, 0});
  CHECK_EQ(scene.dropped.size(), size_t(1));
}

TEST(AnAnimatedAreaLightShapeKeepsItsStartTransform) {
  const SceneDescription scene = ParseOk(
      "WorldBegin\nAreaLightSource \"diffuse\"\n"
      "ActiveTransform EndTime\nTranslate 0 5 0\nActiveTransform All\nShape \"sphere\"\n");
  CHECK(!scene.shapes[0].animated);
  CHECK_EQ(scene.dropped.size(), size_t(1));
}

TEST(NamedCoordinateSystemsKeepBothTransforms) {
  const SceneDescription scene = ParseOk(
      "WorldBegin\nActiveTransform EndTime\nTranslate 4 0 0\nActiveTransform All\n"
      "CoordinateSystem \"moving\"\nIdentity\nCoordSysTransform \"moving\"\n"
      "Shape \"sphere\"\n");
  CHECK(scene.shapes[0].animated);
  CheckPoint(Apply(scene.shapes[0].object_to_world_end, {0, 0, 0}), {4, 0, 0});
}

TEST(ActiveTransformNeedsAKnownWord) {
  SceneDescription scene;
  Problems problems;
  CHECK(!ParsePbrtScene("WorldBegin ActiveTransform Sometime", &scene, &problems));
}

TEST(AttributeDirectiveSetsDefaultsForLaterShapes) {
  const SceneDescription scene = ParseOk(
      "WorldBegin\n"
      "AttributeBegin\n"
      "  Attribute \"shape\" \"float radius\" 3 \"float zmax\" 1\n"
      "  Shape \"sphere\" \"float radius\" 2\n"  // an explicit value wins
      "AttributeEnd\n"
      "Shape \"sphere\"\n");
  CHECK_NEAR(scene.shapes[0].params.Float("radius", 0), 2, 0);
  CHECK_NEAR(scene.shapes[0].params.Float("zmax", 0), 1, 0);
  CHECK(scene.shapes[1].params.FindAny("zmax") == nullptr);
}

TEST(NamedMaterialsTexturesAndMediaAreKeptAsData) {
  const SceneDescription scene = ParseOk(
      "WorldBegin\n"
      "Texture \"checks\" \"spectrum\" \"checkerboard\" \"float uscale\" 4\n"
      "MakeNamedMaterial \"red\" \"string type\" \"diffuse\" \"rgb reflectance\" [1 0 0]\n"
      "MakeNamedMedium \"fog\" \"string type\" \"homogeneous\"\n"
      "MediumInterface \"fog\" \"\"\n"
      "Material \"conductor\"\n"
      "AreaLightSource \"diffuse\" \"rgb L\" [1 1 1]\n"
      "Shape \"sphere\"\n"
      "LightSource \"point\"\n");
  CHECK_EQ(scene.textures.at({"spectrum", "checks"}).tex_class, std::string("checkerboard"));
  CHECK_EQ(scene.named_materials.at("red").type, std::string("diffuse"));
  CHECK_EQ(scene.media.count("fog"), size_t(1));
  CHECK_EQ(scene.inline_materials.size(), size_t(1));
  CHECK(scene.shapes[0].material.kind == MaterialRef::Kind::kInline);
  CHECK_EQ(scene.shapes[0].inside_medium, std::string("fog"));
  CHECK_EQ(scene.shapes[0].outside_medium, std::string(""));
  CHECK_EQ(scene.shapes[0].area_light, 0);
  CHECK_EQ(scene.lights.size(), size_t(2));
  CHECK(scene.lights[0].area);
  CHECK(!scene.lights[1].area);
}

TEST(FilmCameraAndColorSpaceAreRecorded) {
  const SceneDescription scene = ParseOk(
      "ColorSpace \"aces2065-1\"\n"
      "Film \"rgb\" \"integer xresolution\" 640 \"integer yresolution\" [ 480 ]\n"
      "Camera \"orthographic\" \"float screenwindow\" [ -1 1 -1 1 ]\n"
      "WorldBegin\n"
      "Camera \"perspective\"\n");  // after WorldBegin: dropped
  CHECK_EQ(scene.film.params.Int("xresolution", 0), 640);
  CHECK_EQ(scene.film.params.Int("yresolution", 0), 480);
  CHECK_EQ(scene.camera.type, std::string("orthographic"));
  CHECK_EQ(scene.color_space, std::string("aces2065-1"));
  CHECK_EQ(scene.dropped.size(), size_t(1));
}

// ---------------------------------------------------------------------------
// Objects and instances

TEST(ObjectsCollectShapesAndInstancesCarryTheirTransform) {
  const SceneDescription scene = ParseOk(
      "WorldBegin\n"
      "ObjectBegin \"tree\"\n"
      "  Translate 0 1 0\n  Shape \"sphere\"\n"
      "ObjectEnd\n"
      "Shape \"sphere\"\n"  // outside the object: an ordinary shape at the identity
      "Translate 5 0 0\nObjectInstance \"tree\"\n"
      "Translate 5 0 0\nObjectInstance \"tree\"\n");
  CHECK_EQ(scene.objects.size(), size_t(1));
  CHECK_EQ(scene.objects[0].shapes.size(), size_t(1));
  CheckPoint(Apply(scene.objects[0].shapes[0].object_to_world, {0, 0, 0}), {0, 1, 0});
  CHECK_EQ(scene.shapes.size(), size_t(1));
  CHECK_EQ(scene.instances.size(), size_t(2));
  CheckPoint(Apply(scene.instances[0].transform, {0, 0, 0}), {5, 0, 0});
  CheckPoint(Apply(scene.instances[1].transform, {0, 0, 0}), {10, 0, 0});
}

TEST(ObjectBeginIsAnAttributeScope) {
  const SceneDescription scene = ParseOk(
      "WorldBegin\nObjectBegin \"a\"\nTranslate 1 0 0\nReverseOrientation\nObjectEnd\n"
      "Shape \"sphere\"\n");
  CheckPoint(Apply(scene.shapes[0].object_to_world, {0, 0, 0}), {0, 0, 0});
  CHECK(!scene.shapes[0].reverse_orientation);
}

TEST(ObjectProblemsAreWarnings) {
  Problems problems;
  const SceneDescription scene = ParseOk(
      "WorldBegin\n"
      "ObjectBegin \"a\"\nShape \"sphere\"\nObjectInstance \"a\"\nObjectEnd\n"  // instance inside
      "ObjectBegin \"a\"\nShape \"sphere\"\nShape \"sphere\"\nObjectEnd\n"      // redefined
      "ObjectEnd\n",                                                             // none open
      &problems);
  CHECK(!HasError(problems));
  CHECK_EQ(scene.objects.size(), size_t(1));
  CHECK_EQ(scene.objects[0].shapes.size(), size_t(1));
  CHECK(scene.instances.empty());
  CHECK_EQ(scene.dropped.size(), size_t(3));
}

// ---------------------------------------------------------------------------
// Include and Import

TEST(IncludeReadsRelativeToTheIncludingFileAndKeepsTheState) {
  const ParseOptions options = MemoryFiles(
      {{"scenes/geo.pbrt", "Translate 1 0 0\nShape \"sphere\"\nInclude \"parts/more.pbrt\"\n"},
       {"scenes/parts/more.pbrt", "Shape \"sphere\"\nImport \"../tail.pbrt\"\n"},
       {"scenes/tail.pbrt", "Shape \"sphere\"\n"}},
      "scenes");
  Problems problems;
  const SceneDescription scene =
      ParseOk("WorldBegin\nInclude \"geo.pbrt\"\nShape \"sphere\"\n", &problems, options);
  CHECK(problems.empty());
  CHECK_EQ(scene.shapes.size(), size_t(4));
  // The included files continue the graphics state of the including one.
  for (const Shape& shape : scene.shapes) CHECK_NEAR(shape.object_to_world[12], 1, 0);
  CHECK_EQ(scene.includes.size(), size_t(3));
  CHECK(scene.includes[2].is_import);
}

TEST(ImportKeepsItsGraphicsStateToItself) {
  const ParseOptions options = MemoryFiles(
      {{"part.pbrt", "Translate 5 0 0\nReverseOrientation\nShape \"sphere\"\n"
                     "CoordinateSystem \"inner\"\nAttributeBegin\n"}});
  Problems problems;
  const SceneDescription scene = ParseOk(
      "WorldBegin\nTranslate 1 0 0\nImport \"part.pbrt\"\nShape \"sphere\"\n"
      "CoordSysTransform \"inner\"\nShape \"sphere\"\n",
      &problems, options);
  CHECK_EQ(scene.shapes.size(), size_t(3));
  CHECK_NEAR(scene.shapes[0].object_to_world[12], 6, 0);  // the state continues into the file
  CHECK(scene.shapes[0].reverse_orientation);
  CHECK_NEAR(scene.shapes[1].object_to_world[12], 1, 0);  // and does not come back
  CHECK(!scene.shapes[1].reverse_orientation);
  CHECK_NEAR(scene.shapes[2].object_to_world[12], 1, 0);  // "inner" is not known out here
  CHECK(MessageContains(problems, "never closed"));
}

TEST(IncludeContinuesTheStateOfTheIncludingFile) {
  const ParseOptions options =
      MemoryFiles({{"part.pbrt", "Translate 5 0 0\nReverseOrientation\n"}});
  const SceneDescription scene =
      ParseOk("WorldBegin\nInclude \"part.pbrt\"\nShape \"sphere\"\n", nullptr, options);
  CHECK_NEAR(scene.shapes[0].object_to_world[12], 5, 0);
  CHECK(scene.shapes[0].reverse_orientation);
}

TEST(ImportCannotCloseTheScopesOfTheImportingFile) {
  // If the file could close "a", its ObjectBegin directives would grow the
  // object list under the pointer to "a", which is restored after the file.
  const ParseOptions options = MemoryFiles(
      {{"part.pbrt", "ObjectEnd\nAttributeEnd\nObjectBegin \"b\"\nObjectEnd\n"
                     "ObjectBegin \"c\"\nObjectEnd\nObjectBegin \"d\"\nObjectEnd\n"
                     "Shape \"sphere\"\n"}});
  Problems problems;
  const SceneDescription scene = ParseOk(
      "WorldBegin\nAttributeBegin\nObjectBegin \"a\"\nImport \"part.pbrt\"\nShape \"sphere\"\n"
      "ObjectEnd\nAttributeEnd\nShape \"sphere\"\n",
      &problems, options);
  CHECK(!HasError(problems));
  CHECK_EQ(scene.objects.size(), size_t(1));
  CHECK_EQ(scene.objects[0].shapes.size(), size_t(2));
  CHECK_EQ(scene.shapes.size(), size_t(1));
  CHECK(MessageContains(problems, "ObjectEnd without ObjectBegin"));
  CHECK(MessageContains(problems, "unmatched AttributeEnd"));
}

TEST(ShapesOfANestedObjectJoinTheOuterOne) {
  Problems problems;
  const SceneDescription scene = ParseOk(
      "WorldBegin\nObjectBegin \"a\"\nObjectBegin \"b\"\nShape \"sphere\"\nObjectEnd\n"
      "Shape \"sphere\"\nObjectEnd\nShape \"sphere\"\n",
      &problems);
  CHECK_EQ(scene.objects.size(), size_t(1));
  CHECK_EQ(scene.objects[0].shapes.size(), size_t(2));
  CHECK_EQ(scene.shapes.size(), size_t(1));
  CHECK(!MessageContains(problems, "without ObjectBegin"));
}

TEST(ImportBeforeWorldBeginIsSkipped) {
  const ParseOptions options = MemoryFiles({{"part.pbrt", "Shape \"sphere\"\n"}});
  const SceneDescription scene =
      ParseOk("Import \"part.pbrt\"\nWorldBegin\n", nullptr, options);
  CHECK(scene.shapes.empty());
  CHECK_EQ(scene.dropped.size(), size_t(1));
}

TEST(RelativeFilesResolveAgainstTheRootFolderFirst) {
  const ParseOptions options = MemoryFiles({{"scenes/a/inner.pbrt", "Include \"x.pbrt\"\n"},
                                            {"scenes/a/x.pbrt", "Translate 1 0 0\n"},
                                            {"scenes/x.pbrt", "Translate 2 0 0\n"}},
                                           "scenes");
  const SceneDescription scene =
      ParseOk("WorldBegin\nInclude \"a/inner.pbrt\"\nShape \"sphere\"\n", nullptr, options);
  CHECK_NEAR(scene.shapes[0].object_to_world[12], 2, 0);
}

TEST(CoordSysTransformReplacesTheTransformWhateverIsActive) {
  const SceneDescription scene = ParseOk(
      "WorldBegin\nTranslate 3 0 0\nCoordinateSystem \"a\"\nIdentity\n"
      "ActiveTransform EndTime\nCoordSysTransform \"a\"\nActiveTransform All\n"
      "Shape \"sphere\"\n");
  CHECK_NEAR(scene.shapes[0].object_to_world[12], 3, 0);
}

TEST(AnAreaLightOnAShapeInAnObjectIsDropped) {
  const SceneDescription scene = ParseOk(
      "WorldBegin\nAttributeBegin\nAreaLightSource \"diffuse\"\nObjectBegin \"o\"\n"
      "Shape \"sphere\"\nObjectEnd\nAttributeEnd\n");
  CHECK_EQ(scene.objects[0].shapes[0].area_light, -1);
  CHECK_EQ(scene.dropped.size(), size_t(1));
}

TEST(IncludeFallsBackToTheRootFolder) {
  const ParseOptions options = MemoryFiles({{"scenes/a/inner.pbrt", "Include \"shared.pbrt\"\n"},
                                            {"scenes/shared.pbrt", "Shape \"sphere\"\n"}},
                                           "scenes");
  const SceneDescription scene = ParseOk("WorldBegin\nInclude \"a/inner.pbrt\"\n", nullptr, options);
  CHECK_EQ(scene.shapes.size(), size_t(1));
}

TEST(IncludeCyclesAndMissingFilesAreWarnings) {
  const ParseOptions options = MemoryFiles({{"a.pbrt", "Shape \"sphere\"\nInclude \"b.pbrt\"\n"},
                                            {"b.pbrt", "Include \"a.pbrt\"\n"}});
  Problems problems;
  const SceneDescription scene =
      ParseOk("WorldBegin\nInclude \"a.pbrt\"\nInclude \"gone.pbrt\"\n", &problems, options);
  CHECK(!HasError(problems));
  CHECK_EQ(scene.shapes.size(), size_t(1));
  CHECK_EQ(scene.dropped.size(), size_t(2));  // the cycle, the missing file
  CHECK(!MessageContains(problems, "gone"));
}

TEST(IncludeDepthIsBounded) {
  std::map<std::string, std::string> files;
  for (int i = 0; i < 40; ++i)
    files["f" + std::to_string(i) + ".pbrt"] =
        "Shape \"sphere\"\nInclude \"f" + std::to_string(i + 1) + ".pbrt\"\n";
  Problems problems;
  const SceneDescription scene =
      ParseOk("WorldBegin\nInclude \"f0.pbrt\"\n", &problems, MemoryFiles(files));
  CHECK(!HasError(problems));
  CHECK(scene.shapes.size() >= 10 && scene.shapes.size() <= 20);
  CHECK(!scene.dropped.empty());
}

TEST(AnErrorInAnIncludedFileFailsTheScene) {
  const ParseOptions options = MemoryFiles({{"bad.pbrt", "Translate 1 2\n"}});
  SceneDescription scene;
  Problems problems;
  CHECK(!ParsePbrtScene("WorldBegin\nInclude \"bad.pbrt\"\n", options, &scene, &problems));
  CHECK(HasError(problems));
  CHECK(MessageContains(problems, "included file"));
}

TEST(IncludesAreNotFollowedWithoutAReader) {
  Problems problems;
  const SceneDescription scene = ParseOk("WorldBegin\nInclude \"x.pbrt\"\n", &problems);
  CHECK_EQ(scene.includes.size(), size_t(1));
  CHECK_EQ(scene.dropped.size(), size_t(1));
}

TEST(TheRootFileCountsAsActiveForCycles) {
  ParseOptions options = MemoryFiles(
      {{"dir/part.pbrt", "Shape \"sphere\"\nInclude \"root.pbrt\"\n"},
       {"dir/root.pbrt", "WorldBegin\nInclude \"part.pbrt\"\n"}},
      "dir");
  options.root_file = "dir/root.pbrt";
  Problems problems;
  const SceneDescription scene =
      ParseOk("WorldBegin\nInclude \"part.pbrt\"\n", &problems, options);
  CHECK_EQ(scene.shapes.size(), size_t(1));  // not read a second time
  CHECK_EQ(scene.dropped.size(), size_t(1));
}

TEST(NumbersAreReadInTheCLocale) {
  const SceneDescription scene = ParseOk("WorldBegin Translate 1.5 -.5 2e-1 Shape \"sphere\"");
  CheckPoint(Apply(scene.shapes[0].object_to_world, {0, 0, 0}), {1.5, -0.5, 0.2});
}

int main() { return RUN_ALL_TESTS(); }
