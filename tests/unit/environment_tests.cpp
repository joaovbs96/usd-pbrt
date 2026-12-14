// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// Image environment lights without OpenUSD: the packaged path, the dome frame,
// the lat-long image made from a map, the cache, and the conversion of an
// image infinite light.

#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "pbrt/environment.h"
#include "pbrt/geometry.h"
#include "pbrt/lights.h"
#include "pbrt/parser.h"
#include "test_support.h"
#include "test_util.h"
#include "usd_scene_import/io/equal_area.h"
#include "usd_scene_import/io/file_read.h"
#include "usd_scene_import/io/float_image.h"
#include "usd_scene_import/io/math.h"
#include "usd_scene_import/io/rgbe.h"

using namespace usd_pbrt;
using namespace test_util;
using namespace usd_scene_import;
namespace fs = std::filesystem;

namespace {

// A little-endian PFM with the rows given top to bottom.
std::string MakePfm(int w, int h, const std::vector<float>& rgb_top_down) {
  std::string out = "PF\n" + std::to_string(w) + " " + std::to_string(h) + "\n-1.0\n";
  for (int y = h - 1; y >= 0; --y)
    for (int x = 0; x < w * 3; ++x) {
      const float f = rgb_top_down[static_cast<size_t>(y * w * 3 + x)];
      char b[4];
      std::memcpy(b, &f, 4);
      out.append(b, 4);
    }
  return out;
}

// An n x n equal-area map with a lobe around `axis` (and a dim floor).
std::vector<float> LobeMap(int n, const Vec3& axis, double power) {
  std::vector<float> rgb(static_cast<size_t>(n) * n * 3);
  for (int y = 0; y < n; ++y)
    for (int x = 0; x < n; ++x) {
      const Vec3 d = usd_scene_import::EqualAreaSquareToSphere((x + 0.5) / n, (y + 0.5) / n);
      const double dot = d[0] * axis[0] + d[1] * axis[1] + d[2] * axis[2];
      const float v = 0.1f + static_cast<float>(std::pow(std::max(0.0, dot), power));
      float* p = &rgb[(static_cast<size_t>(y) * n + x) * 3];
      p[0] = v;
      p[1] = v * 0.5f;
      p[2] = v * 0.25f;
    }
  return rgb;
}

ImageReader MemoryImages(std::map<std::string, std::string> files) {
  auto shared = std::make_shared<std::map<std::string, std::string>>(std::move(files));
  return [shared](const std::string& path, FloatImage* image, std::string* error) {
    auto it = shared->find(path);
    if (it == shared->end()) {
      *error = "missing";
      return false;
    }
    return ReadPfm(it->second, kMaxEnvironmentSide, size_t(kMaxEnvironmentSide) * kMaxEnvironmentSide,
                   image, error);
  };
}

ImageReader DiskImages() {
  return [](const std::string& path, FloatImage* image, std::string* error) {
    std::string bytes;
    return ReadLocalFile(path, kMaxEnvironmentSourceBytes, &bytes, error) &&
           ReadPfm(bytes, kMaxEnvironmentSide, size_t(kMaxEnvironmentSide) * kMaxEnvironmentSide,
                   image, error);
  };
}

// A scratch folder that is removed at the end.
struct TempFolder {
  fs::path path;
  TempFolder() {
    path = fs::temp_directory_path() /
           ("usd_pbrt_env_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(path);
  }
  ~TempFolder() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
  std::string File(const std::string& name) const { return (path / name).generic_string(); }
  void Write(const std::string& name, const std::string& bytes) const {
    fs::create_directories((path / name).parent_path());
    std::ofstream out(path / name, std::ios::binary);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  }
};

bool HasDrop(const std::vector<Dropped>& list, const std::string& text) {
  for (const auto& d : list)
    if (d.what.find(text) != std::string::npos) return true;
  return false;
}

struct Converted {
  bool ok = false;
  LightValues light;
  std::vector<Dropped> dropped;
};

Converted ConvertLight(const std::string& world, LightOptions options) {
  Converted c;
  const SceneDescription scene = ParseOk("WorldBegin\n" + world + "\n");
  CHECK(!scene.lights.empty());
  Problems problems;
  GeometryReport report{&problems, &c.dropped};
  LightConverter converter(options, &report);
  c.ok = converter.Convert(scene.lights[0], &c.light);
  return c;
}

}  // namespace

// ---------------------------------------------------------------------------
// The packaged path

TEST(ThePackagedPathHasOneForm) {
  EnvironmentRequest request;
  std::string error;
  CHECK(ParseEnvironmentPackagedPath("textures/sky.pfm.latlong.hdr", &request, &error));
  CHECK_EQ(request.source, std::string("textures/sky.pfm"));
  CHECK(!request.flip_z);
  CHECK(ParseEnvironmentPackagedPath("sky.EXR.zflip.latlong.hdr", &request, &error));
  CHECK_EQ(request.source, std::string("sky.EXR"));
  CHECK(request.flip_z);
  // Building and parsing agree.
  EnvironmentRequest built;
  built.source = "a/b c/map.pfm";
  built.flip_z = true;
  EnvironmentRequest parsed;
  CHECK(ParseEnvironmentPackagedPath(EnvironmentPackagedPath(built), &parsed, &error));
  CHECK_EQ(parsed.source, built.source);
  CHECK(parsed.flip_z);
  CHECK_EQ(EnvironmentPackagedPath({"x.pfm", false}), std::string("x.pfm.latlong.hdr"));
  CHECK_EQ(EnvironmentPackagedPath({"x.pfm", true}), std::string("x.pfm.zflip.latlong.hdr"));
}

TEST(PackagedPathsOutsideTheFormAreRefused) {
  EnvironmentRequest request;
  std::string error;
  const char* bad[] = {
      "",
      ".latlong.hdr",
      "sky.pfm",                       // no suffix
      "sky.pfm.latlong.png",           // wrong suffix
      "sky.pfm.hdr",
      "sky.pfm.LATLONG.HDR",
      "sky.png.latlong.hdr",           // other source type
      "sky.hdr.latlong.hdr",
      "sky.latlong.hdr",
      "../a/../sky.pfm.latlong.hdr",   // ".." after a named folder
      "a/../sky.pfm.latlong.hdr",
      "a/./sky.pfm.latlong.hdr",
      "/sky.pfm.latlong.hdr",          // absolute
      "C:/sky.pfm.latlong.hdr",
      "C:sky.pfm.latlong.hdr",
      "\\sky.pfm.latlong.hdr",
      "a\\sky.pfm.latlong.hdr",
      "a//sky.pfm.latlong.hdr",
      "a/sky.pfm/.latlong.hdr",
      "file:sky.pfm.latlong.hdr",
      "a[b].pfm.latlong.hdr",
      "a.pbrt[b.pfm.latlong.hdr",
      "dir /sky.pfm.latlong.hdr",      // names that end in a space or a dot
      "dir./sky.pfm.latlong.hdr",
      ".pfm.latlong.hdr",
      "a/.exr.latlong.hdr",
      "sky.pfm.zflip.zflip.latlong.hdr",
      "sky.pfm.zflip.latlong.hdr.latlong.hdr",
  };
  for (const char* path : bad) {
    CHECK(!ParseEnvironmentPackagedPath(path, &request, &error));
    CHECK(!error.empty());
  }
  CHECK(!ParseEnvironmentPackagedPath(std::string("sky\0.pfm.latlong.hdr", 20), &request, &error));
  CHECK(!ParseEnvironmentPackagedPath("sky\n.pfm.latlong.hdr", &request, &error));
  CHECK(!ParseEnvironmentPackagedPath(std::string(2000, 'a') + ".pfm.latlong.hdr", &request, &error));
  CHECK(!IsSafeEnvironmentSource("a/b/.."));
  CHECK(!IsSafeEnvironmentSource("../.."));
  CHECK(IsSafeEnvironmentSource("../textures/sky.exr"));
  CHECK(IsSafeEnvironmentSource("../../bistro/textures/sky.exr"));
  CHECK(IsSafeEnvironmentSource("a/b.c/d-e_f g.PFM"));
  CHECK(IsSafeEnvironmentSource("ünï/sky.exr"));
}

TEST(AnImageMayLieOutsideTheSceneFolder) {
  TempFolder folder;
  folder.Write("scene/maps/sky.pfm", "x");
  folder.Write("other/sky.pfm", "x");
  const std::string root = folder.File("scene");
  std::string source;
  CHECK(EnvironmentSourceRelativeToRoot(root, folder.File("scene/maps/sky.pfm"), &source));
  CHECK_EQ(source, std::string("maps/sky.pfm"));
  CHECK(EnvironmentSourceRelativeToRoot(root, root + "/maps/../maps/sky.pfm", &source));
  CHECK_EQ(source, std::string("maps/sky.pfm"));
  CHECK(EnvironmentSourceRelativeToRoot(root, folder.File("other/sky.pfm"), &source));
  CHECK_EQ(source, std::string("../other/sky.pfm"));
  CHECK(EnvironmentSourceRelativeToRoot(root, root + "/../other/sky.pfm", &source));
  CHECK_EQ(source, std::string("../other/sky.pfm"));
  CHECK(!EnvironmentSourceRelativeToRoot(root, folder.File("scene/maps/sky.png"), &source));
  CHECK(!EnvironmentSourceRelativeToRoot(root, root, &source));
}

// ---------------------------------------------------------------------------
// The dome frame

namespace {

Mat4 Mirror() { return ScaleMatrix(1, 1, -1); }

Vec3 Normalized(Vec3 v) {
  const double len = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
  return {v[0] / len, v[1] / len, v[2] / len};
}

// What a renderer reads for a world direction `w`: the dome's frame is
// (mirror at /Scene) * local, the image is read at the direction in that frame
// (z negated for a flipped image). pbrt reads the map at the direction in the
// light's frame, looking at the scene as written (the world seen through the
// mirror at /Scene).
void CheckFrame(const Mat4& ctm, bool world_mirrored, bool expect_flip, bool expect_approx) {
  const DomeFrame frame = ComputeDomeFrame(ctm, world_mirrored);
  CHECK_EQ(frame.flip_z, expect_flip);
  CHECK_EQ(frame.approximated, expect_approx);
  const Mat4 scene_mirror = world_mirrored ? Mirror() : Mat4Identity();
  const Mat4 world = Mat4Multiply(scene_mirror, frame.local);
  // A rotation: positive determinant, orthonormal columns.
  CHECK(Mat3Determinant(world) > 0);
  for (int a = 0; a < 3; ++a)
    for (int b = a; b < 3; ++b) {
      double dot = 0;
      for (int r = 0; r < 3; ++r)
        dot += world[static_cast<size_t>(a * 4 + r)] * world[static_cast<size_t>(b * 4 + r)];
      CHECK_NEAR(dot, a == b ? 1.0 : 0.0, 1e-9);
    }
  if (expect_approx) return;
  Mat4 world_inverse, ctm_inverse;
  CHECK(Mat4Invert(world, &world_inverse));
  CHECK(Mat4Invert(ctm, &ctm_inverse));
  const struct { double x, y, z; } samples[] = {{1, 0, 0},  {0, 1, 0},    {0, 0, 1},   {0.3, -0.5, 0.8},
                                                {-0.7, 0.2, -0.4}, {0.1, 0.9, -0.2}};
  for (const auto& s : samples) {
    const Vec3 w = Normalized({s.x, s.y, s.z});
    Vec3 d = Normalized(TransformDirection(world_inverse, w));
    if (frame.flip_z) d[2] = -d[2];
    // pbrt: world as written = mirror * w, then the inverse light transform.
    const Vec3 p = TransformDirection(scene_mirror, w);
    const Vec3 want = Normalized(TransformDirection(ctm_inverse, p));
    CheckPoint(d, want, 1e-5);  // the test ball's matrix has six digits
  }
}

}  // namespace

TEST(TheDomeFrameReadsTheMapAsPbrtDoes) {
  const Mat4 identity = Mat4Identity();
  const Mat4 level = RotateMatrix(-90, 1, 0, 0);  // the usual: the map's +z up
  const Mat4 turned = Mat4Multiply(RotateMatrix(37, 0, 1, 0), level);
  // The test ball's light: columns (-0.3865, 0, 0.9223), (-0.9223, 0, -0.3865), (0, 1, 0).
  const Mat4 ball = {-0.386527, 0, 0.922278, 0, -0.922278, 0, -0.386527, 0, 0, 1, 0, 0, 0, 0, 0, 1};
  const Mat4 mirrored = Mat4Multiply(ScaleMatrix(-1, 1, 1), level);
  const Mat4 scaled = Mat4Multiply(ScaleMatrix(3, 3, 3), turned);

  // det(ctm) > 0: the image is mirrored only when the scene is left-handed.
  CheckFrame(identity, false, false, false);
  CheckFrame(identity, true, true, false);
  CheckFrame(level, false, false, false);
  CheckFrame(level, true, true, false);
  CheckFrame(turned, true, true, false);
  CheckFrame(scaled, true, true, false);  // a uniform scale is dropped, as in pbrt
  // det(ctm) < 0: the other way round.
  CheckFrame(ball, true, false, false);
  CheckFrame(ball, false, true, false);
  CheckFrame(mirrored, true, false, false);
  CheckFrame(mirrored, false, true, false);
}

TEST(AScaleOrShearOnTheLightIsReported) {
  CheckFrame(ScaleMatrix(1, 2, 1), true, true, true);
  Mat4 shear = Mat4Identity();
  shear[4] = 0.5;  // y axis leans towards x
  CheckFrame(shear, false, false, true);
  Mat4 collapsed = Mat4Identity();
  collapsed[0] = collapsed[1] = collapsed[2] = 0;
  const DomeFrame frame = ComputeDomeFrame(collapsed, true);
  CHECK(frame.approximated);
  CHECK(!frame.flip_z);
}

// ---------------------------------------------------------------------------
// The lat-long image

TEST(TheHdrOfAMapHasItsLobeAtTheRightPixel) {
  const int n = 64;
  const Vec3 axis = Normalized({0.5, 0.2, 0.7});
  const std::string pfm = MakePfm(n, n, LobeMap(n, axis, 40));
  const ImageReader reader = MemoryImages({{"sky.pfm", pfm}});
  for (bool flip : {false, true}) {
    std::string hdr, error;
    CHECK(BuildEnvironmentHdr("sky.pfm", flip, reader, &hdr, &error));
    FloatImage latlong;
    CHECK(DecodeRadianceHdr(hdr, 1u << 24, &latlong, &error));
    CHECK_EQ(latlong.width, DefaultLatLongWidth(n));
    CHECK_EQ(latlong.width, 1024);
    CHECK_EQ(latlong.height, 512);
    int bx = 0, by = 0;
    float best = -1;
    for (int y = 0; y < latlong.height; ++y)
      for (int x = 0; x < latlong.width; ++x)
        if (latlong.Pixel(x, y)[0] > best) {
          best = latlong.Pixel(x, y)[0];
          bx = x;
          by = y;
        }
    const Vec3 shown = flip ? Vec3{axis[0], axis[1], -axis[2]} : axis;
    double u, v;
    LatLongCoordinates(shown, &u, &v);
    CHECK(std::abs(bx - u * latlong.width) <= 8);  // a 64 x 64 map is coarse
    CHECK(std::abs(by - v * latlong.height) <= 8);
    // Colour ratios of the map survive: g = r / 2, b = r / 4.
    const float* p = latlong.Pixel(bx, by);
    CHECK_NEAR(p[1] / p[0], 0.5, 0.01);
    CHECK_NEAR(p[2] / p[0], 0.25, 0.01);
  }
}

TEST(TheMeanOfTheHdrMatchesTheMeanOfTheMap) {
  const int n = 64;
  const std::string pfm = MakePfm(n, n, LobeMap(n, Normalized({-0.3, 0.6, 0.4}), 4));
  FloatImage map;
  std::string error;
  CHECK(ReadPfm(pfm, 4096, 1u << 24, &map, &error));
  const EqualAreaStatistics source = ComputeEqualAreaStatistics(map);
  std::string hdr;
  CHECK(BuildEnvironmentHdr("sky.pfm", false, MemoryImages({{"sky.pfm", pfm}}), &hdr, &error));
  FloatImage latlong;
  CHECK(DecodeRadianceHdr(hdr, 1u << 24, &latlong, &error));
  // The mean over the sphere: weight each row by its solid angle.
  double sum[3] = {0, 0, 0}, weight = 0;
  for (int y = 0; y < latlong.height; ++y) {
    const double w = std::sin((y + 0.5) / latlong.height * kPi);
    for (int x = 0; x < latlong.width; ++x)
      for (int c = 0; c < 3; ++c) sum[c] += latlong.Pixel(x, y)[c] * w;
    weight += w * latlong.width;
  }
  for (int c = 0; c < 3; ++c) CHECK_NEAR(sum[c] / weight, source.mean[c], source.mean[c] * 0.02);
}

TEST(AnUnusableMapGivesNoHdr) {
  std::string hdr, error;
  const ImageReader reader = MemoryImages({{"wide.pfm", MakePfm(4, 2, std::vector<float>(24, 1.0f))},
                                           {"junk.pfm", "not an image"}});
  CHECK(!BuildEnvironmentHdr("wide.pfm", false, reader, &hdr, &error));
  CHECK(error.find("square") != std::string::npos);
  CHECK(!BuildEnvironmentHdr("junk.pfm", false, reader, &hdr, &error));
  CHECK(error.find("not a usable PFM") != std::string::npos);
  CHECK(error.find("not an image") == std::string::npos);  // never quotes the file
  CHECK(!BuildEnvironmentHdr("missing.pfm", false, reader, &hdr, &error));
  CHECK(!BuildEnvironmentHdr("wide.pfm", false, ImageReader(), &hdr, &error));
  // A reader may hand over an image above the limit.
  const ImageReader huge = [](const std::string&, FloatImage* image, std::string*) {
    image->width = image->height = kMaxEnvironmentSide + 1;
    return true;
  };
  CHECK(!BuildEnvironmentHdr("x.pfm", false, huge, &hdr, &error));
  CHECK(error.find("size limit") != std::string::npos);
}

// ---------------------------------------------------------------------------
// Opening a packaged path

TEST(TheImageIsMadeOnceAndAgainWhenTheFileChanges) {
  TempFolder folder;
  const std::string scene = folder.File("scene.pbrt");
  folder.Write("maps/sky.pfm", MakePfm(8, 8, std::vector<float>(8 * 8 * 3, 1.0f)));
  EnvironmentCache().Clear();
  std::shared_ptr<const std::string> first, second, third;
  std::string error;
  bool computed = false;
  const std::string packaged = "maps/sky.pfm.latlong.hdr";
  CHECK(OpenEnvironmentHdr(scene, packaged, DiskImages(), &first, &error, &computed));
  CHECK(computed);
  CHECK(OpenEnvironmentHdr(scene, packaged, DiskImages(), &second, &error, &computed));
  CHECK(!computed);
  CHECK(first.get() == second.get());  // the same bytes, not a copy
  // A different file size is a different image.
  folder.Write("maps/sky.pfm", MakePfm(16, 16, std::vector<float>(16 * 16 * 3, 2.0f)));
  CHECK(OpenEnvironmentHdr(scene, packaged, DiskImages(), &third, &error, &computed));
  CHECK(computed);
  FloatImage image;
  CHECK(DecodeRadianceHdr(*third, 1u << 24, &image, &error));
  CHECK_NEAR(image.Pixel(10, 10)[0], 2.0, 0.01);
  // The flip is another image.
  CHECK(OpenEnvironmentHdr(scene, "maps/sky.pfm.zflip.latlong.hdr", DiskImages(), &second, &error,
                           &computed));
  CHECK(computed);
  CHECK(EnvironmentCache().TotalBytes() <= kEnvironmentCacheBytes);
}

TEST(OnlyLocalRelativeFilesAreOpened) {
  TempFolder folder;
  const std::string scene = folder.File("scene/scene.pbrt");
  folder.Write("scene/maps/sky.pfm", MakePfm(8, 8, std::vector<float>(8 * 8 * 3, 1.0f)));
  folder.Write("secret.pfm", MakePfm(8, 8, std::vector<float>(8 * 8 * 3, 1.0f)));
  fs::create_directories(folder.path / "scene" / "maps" / "folder.pfm");
  std::shared_ptr<const std::string> bytes;
  std::string error;
  CHECK(OpenEnvironmentHdr(scene, "maps/sky.pfm.latlong.hdr", DiskImages(), &bytes, &error));
  // A relative name may climb out of the scene's folder, as pbrt's can.
  CHECK(OpenEnvironmentHdr(scene, "../secret.pfm.latlong.hdr", DiskImages(), &bytes, &error));
  CHECK(!OpenEnvironmentHdr(scene, "../missing.pfm.latlong.hdr", DiskImages(), &bytes, &error));
  CHECK(!OpenEnvironmentHdr(scene, folder.File("secret.pfm") + ".latlong.hdr", DiskImages(),
                            &bytes, &error));
  CHECK(!OpenEnvironmentHdr(scene, "maps/missing.pfm.latlong.hdr", DiskImages(), &bytes, &error));
  CHECK(!OpenEnvironmentHdr(scene, "maps/folder.pfm.latlong.hdr", DiskImages(), &bytes, &error));
  CHECK(!error.empty());
  CHECK(!OpenEnvironmentHdr(scene, "maps/sky.pfm.hdr", DiskImages(), &bytes, &error));
  std::string source;
  EnvironmentRequest request;
  request.source = "maps/sky.pfm";
  CHECK(LocateEnvironmentSource(scene, request, &source, &error));
  request.source = "maps/missing.pfm";
  CHECK(!LocateEnvironmentSource(scene, request, &source, &error));
  // A network path as the scene folder is never touched.
  request.source = "maps/sky.pfm";
  CHECK(!LocateEnvironmentSource("//server/share/scene.pbrt", request, &source, &error));
}

// ---------------------------------------------------------------------------
// The conversion of an image infinite light

namespace {

LightOptions ImageOptions(const std::string& root, std::map<std::string, std::string> files,
                          bool image_environment) {
  LightOptions options;
  options.root_dir = root;
  options.image_reader = MemoryImages(std::move(files));
  options.image_environment = image_environment;
  return options;
}

}  // namespace

TEST(AnImageInfiniteLightKeepsItsImageForTheDome) {
  const std::string pfm = MakePfm(4, 4, std::vector<float>(48, 0.5f));
  const Converted c = ConvertLight(
      "LightSource \"infinite\" \"string filename\" \"maps/sky.pfm\" \"float scale\" 3",
      ImageOptions("scenes", {{"scenes/maps/sky.pfm", pfm}}, true));
  CHECK(c.ok);
  for (const auto& d : c.dropped) std::fprintf(stderr, "DBG dropped: %s\n", d.what.c_str());
  CHECK_EQ(c.light.source, std::string("image"));
  CHECK_EQ(c.light.environment_source, std::string("maps/sky.pfm"));
  CHECK_NEAR(c.light.color[0], 1, 0);
  CHECK_NEAR(c.light.intensity, 3, 0);
  CHECK(c.dropped.empty());
}

TEST(AnImageInfiniteLightWithIlluminanceIsScaledByThePbrtSum) {
  const int n = 32;
  const std::string pfm = MakePfm(n, n, std::vector<float>(static_cast<size_t>(n * n * 3), 1.0f));
  const Converted c = ConvertLight(
      "LightSource \"infinite\" \"string filename\" \"sky.pfm\" \"float illuminance\" 5",
      ImageOptions("", {{"sky.pfm", pfm}}, true));
  CHECK_EQ(c.light.source, std::string("image"));
  CHECK_NEAR(c.light.intensity, 5 / (kPi / 2), 0.02);
}

TEST(AMapThatIsNotSquareFallsBackToTheMeanWithAWarning) {
  const std::string pfm = MakePfm(4, 2, {1, 2, 3, 1, 2, 3, 1, 2, 3, 1, 2, 3,
                                         1, 2, 3, 1, 2, 3, 1, 2, 3, 1, 2, 3});
  const Converted c = ConvertLight("LightSource \"infinite\" \"string filename\" \"sky.pfm\"",
                                   ImageOptions("", {{"sky.pfm", pfm}}, true));
  CHECK_EQ(c.light.source, std::string("image mean"));
  CHECK(c.light.environment_source.empty());
  CHECK_NEAR(c.light.color[1], 2, 1e-6);
  CHECK(HasDrop(c.dropped, "not square"));
}

TEST(AMapOutsideTheSceneFolderKeepsItsImage) {
  const std::string pfm = MakePfm(4, 4, std::vector<float>(48, 0.5f));
  const Converted c = ConvertLight(
      "LightSource \"infinite\" \"string filename\" \"../textures/sky.pfm\"",
      ImageOptions("scenes/inner", {{"scenes/inner/../textures/sky.pfm", pfm}}, true));
  CHECK_EQ(c.light.source, std::string("image"));
  CHECK_EQ(c.light.environment_source, std::string("../textures/sky.pfm"));
  CHECK(c.dropped.empty());
}

TEST(UniformModeAndMissingImagesKeepTheOldResults) {
  const std::string pfm = MakePfm(4, 4, std::vector<float>(48, 0.5f));
  const Converted uniform = ConvertLight("LightSource \"infinite\" \"string filename\" \"sky.pfm\"",
                                         ImageOptions("", {{"sky.pfm", pfm}}, false));
  CHECK_EQ(uniform.light.source, std::string("image mean"));
  CHECK(uniform.light.environment_source.empty());
  CHECK(HasDrop(uniform.dropped, "mean"));
  const Converted missing = ConvertLight("LightSource \"infinite\" \"string filename\" \"nope.pfm\"",
                                         ImageOptions("", {}, true));
  CHECK_EQ(missing.light.source, std::string("image fallback"));
  CHECK_NEAR(missing.light.color[0], 1, 0);
  CHECK(HasDrop(missing.dropped, "not read"));
  const Converted png = ConvertLight("LightSource \"infinite\" \"string filename\" \"sky.png\"",
                                     ImageOptions("", {}, true));
  CHECK_EQ(png.light.source, std::string("image fallback"));
}

int main() { return RUN_ALL_TESTS(); }
