// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// The environment image as a host reads it: through the asset resolver and
// OpenUSD's Hio, the call a Hydra renderer makes for a dome light's texture.
// CPU only. The plugin is loaded from PXR_PLUGINPATH_NAME.

#include <chrono>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <pxr/base/tf/stringUtils.h>
#include <pxr/base/tf/diagnostic.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/imaging/hio/image.h>
#include <pxr/imaging/hio/types.h>
#include <pxr/usd/ar/asset.h>
#include <pxr/usd/ar/resolver.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdLux/domeLight.h>

#include "test_support.h"
#include "usd_scene_import/io/equal_area.h"
#include "usd_scene_import/io/float_image.h"
#include "usd_scene_import/io/rgbe.h"

PXR_NAMESPACE_USING_DIRECTIVE
namespace fs = std::filesystem;
using usd_scene_import::FloatImage;

namespace {

struct TempFolder {
  fs::path path;
  TempFolder() {
    path = fs::temp_directory_path() /
           ("usd_pbrt_hio_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(path / "maps");
  }
  ~TempFolder() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
  std::string File(const std::string& name) const { return (path / name).generic_string(); }
};

// An n x n equal-area map with a lobe around +x (and a floor), rows from the top.
std::vector<float> LobeMap(int n) {
  std::vector<float> rgb(static_cast<size_t>(n) * n * 3);
  for (int y = 0; y < n; ++y)
    for (int x = 0; x < n; ++x) {
      const auto d = usd_scene_import::EqualAreaSquareToSphere((x + 0.5) / n, (y + 0.5) / n);
      const float v = 0.1f + static_cast<float>(std::pow(std::max(0.0, d[0]), 20));
      float* p = &rgb[(static_cast<size_t>(y) * n + x) * 3];
      p[0] = v;
      p[1] = v * 0.5f;
      p[2] = v * 0.25f;
    }
  return rgb;
}

void WritePfm(const std::string& path, int n, const std::vector<float>& top_down) {
  std::ofstream out(path, std::ios::binary);
  out << "PF\n" << n << " " << n << "\n-1.0\n";
  for (int y = n - 1; y >= 0; --y)
    out.write(reinterpret_cast<const char*>(&top_down[static_cast<size_t>(y) * n * 3]),
              static_cast<std::streamsize>(n * 3 * sizeof(float)));
}

void WriteScene(const std::string& path, const std::string& filename) {
  std::ofstream out(path);
  out << "LookAt 0 1 5  0 0 0  0 1 0\nCamera \"perspective\"\nWorldBegin\n"
         "AttributeBegin\n  Rotate -90 1 0 0\n  LightSource \"infinite\" \"string filename\" \""
      << filename << "\"\nAttributeEnd\nShape \"sphere\"\n";
}

// The dome's texture asset path of the scene in `scene_path`.
SdfAssetPath DomeTexture(const std::string& scene_path) {
  UsdStageRefPtr stage = UsdStage::Open(scene_path);
  CHECK(stage);
  if (!stage) return SdfAssetPath();
  UsdLuxDomeLight dome(stage->GetPrimAtPath(SdfPath("/Scene/Lights/Dome")));
  CHECK(dome);
  SdfAssetPath texture;
  dome.GetTextureFileAttr().Get(&texture);
  return texture;
}

// The pixels Hio reads for `path`: the call a renderer makes.
bool ReadWithHio(const std::string& path, int* w, int* h, int* components,
                 std::vector<float>* data) {
  HioImageSharedPtr image = HioImage::OpenForReading(path);
  if (!image) return false;
  *w = image->GetWidth();
  *h = image->GetHeight();
  const HioFormat format = image->GetFormat();
  if (format != HioFormatFloat32Vec3 && format != HioFormatFloat32Vec4) return false;
  *components = HioGetComponentCount(format);
  data->assign(static_cast<size_t>(*w) * *h * *components, 0.0f);
  HioImage::StorageSpec spec;
  spec.width = *w;
  spec.height = *h;
  spec.depth = 1;
  spec.format = format;
  spec.flipped = false;
  spec.data = data->data();
  return image->Read(spec);
}

// Writes an uncompressed scanline EXR of float RGB with a `chromaticities` attribute
// (red, green, blue, white x and y). Hio cannot write the attribute.
void WriteExrWithChromaticities(const std::string& path, int n, const std::vector<float>& rgb,
                                const float* chromaticities) {
  std::string out;
  auto put = [&](const void* p, size_t size) { out.append(static_cast<const char*>(p), size); };
  auto put_int = [&](std::int32_t v) { put(&v, 4); };
  auto put_text = [&](const char* s) { out.append(s, std::strlen(s) + 1); };
  auto attribute = [&](const char* name, const char* type, const std::string& value) {
    put_text(name);
    put_text(type);
    put_int(static_cast<std::int32_t>(value.size()));
    out += value;
  };
  const unsigned char magic[4] = {0x76, 0x2f, 0x31, 0x01};
  put(magic, 4);
  put_int(2);
  {
    std::string channels;
    for (const char* name : {"B", "G", "R"}) {
      channels.append(name, 2);
      const std::int32_t fields[4] = {2 /* float */, 0, 1, 1};
      channels.append(reinterpret_cast<const char*>(fields), 16);
    }
    channels.push_back('\0');
    attribute("channels", "chlist", channels);
  }
  attribute("compression", "compression", std::string(1, '\0'));
  const std::int32_t window[4] = {0, 0, n - 1, n - 1};
  attribute("dataWindow", "box2i", std::string(reinterpret_cast<const char*>(window), 16));
  attribute("displayWindow", "box2i", std::string(reinterpret_cast<const char*>(window), 16));
  attribute("lineOrder", "lineOrder", std::string(1, '\0'));
  const float one = 1.0f, zeros[2] = {0, 0};
  attribute("pixelAspectRatio", "float", std::string(reinterpret_cast<const char*>(&one), 4));
  attribute("screenWindowCenter", "v2f", std::string(reinterpret_cast<const char*>(zeros), 8));
  attribute("screenWindowWidth", "float", std::string(reinterpret_cast<const char*>(&one), 4));
  attribute("chromaticities", "chromaticities",
            std::string(reinterpret_cast<const char*>(chromaticities), 32));
  out.push_back('\0');
  const size_t table = out.size();
  const std::uint64_t chunk_bytes = 8 + static_cast<std::uint64_t>(n) * 3 * 4;
  out.resize(table + static_cast<size_t>(n) * 8);
  for (int y = 0; y < n; ++y) {
    const std::uint64_t offset = out.size();
    std::memcpy(&out[table + static_cast<size_t>(y) * 8], &offset, 8);
    put_int(y);
    put_int(n * 3 * 4);
    for (int c = 2; c >= 0; --c)  // B, G, R
      for (int x = 0; x < n; ++x) put(&rgb[(static_cast<size_t>(y) * n + x) * 3 + c], 4);
  }
  (void)chunk_bytes;
  std::ofstream file(path, std::ios::binary);
  file.write(out.data(), static_cast<std::streamsize>(out.size()));
}

}  // namespace

TEST(AnExrDomeWithAcesPrimariesIsConvertedToRec709WithoutAdaptation) {
  TempFolder folder;
  const int n = 16;
  const float source[3] = {0.5f, 0.25f, 0.1f};
  std::vector<float> map(static_cast<size_t>(n) * n * 3);
  for (size_t i = 0; i < map.size(); ++i) map[i] = source[i % 3];
  // ACES2065-1 (AP0, D60 white), as an EXR attribute stores it.
  const float aces[8] = {0.7347f, 0.2653f, 0.0f, 1.0f, 0.0001f, -0.077f, 0.32168f, 0.33767f};
  WriteExrWithChromaticities(folder.File("maps/sky.exr"), n, map, aces);
  WriteScene(folder.File("scene.pbrt"), "maps/sky.exr");
  const SdfAssetPath texture = DomeTexture(folder.File("scene.pbrt"));
  int w = 0, h = 0, components = 0;
  std::vector<float> pixels;
  CHECK(ReadWithHio(texture.GetResolvedPath(), &w, &h, &components, &pixels));
  CHECK(w > 0 && h > 0);
  if (w <= 0 || h <= 0) return;
  // AP0 to XYZ (ACES 2065-1 primaries, white kept as D60), then XYZ to Rec. 709: no adaptation.
  const double xyz_from_ap0[9] = {0.9525523959, 0.0, 0.0000936786, 0.3439664498, 0.7281660966,
                                  -0.0721325464, 0.0, 0.0, 1.0088251844};
  const double rec709_from_xyz[9] = {3.2404542, -1.5371385, -0.4985314, -0.9692660, 1.8760108,
                                     0.0415560, 0.0556434, -0.2040259, 1.0572252};
  double xyz[3] = {0, 0, 0}, expected[3] = {0, 0, 0};
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j) xyz[i] += xyz_from_ap0[i * 3 + j] * source[j];
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j) expected[i] += rec709_from_xyz[i * 3 + j] * xyz[j];
  // The raw values would be (0.5, 0.25, 0.1); the converted ones are clearly different.
  CHECK(std::abs(expected[0] - 0.5) > 0.05);
  const size_t mid = (static_cast<size_t>(h / 2) * w + w / 2) * components;
  for (int c = 0; c < 3; ++c) CHECK_NEAR(pixels[mid + c], expected[c], 0.02 * expected[c] + 1e-3);
}

TEST(HioReadsTheLatLongImageOfAPfmDome) {
  TempFolder folder;
  const int n = 32;
  const std::vector<float> map = LobeMap(n);
  WritePfm(folder.File("maps/sky.pfm"), n, map);
  WriteScene(folder.File("scene.pbrt"), "maps/sky.pfm");

  const SdfAssetPath texture = DomeTexture(folder.File("scene.pbrt"));
  CHECK(TfStringEndsWith(texture.GetAssetPath(), "/scene.pbrt[maps/sky.pfm.zflip.latlong.hdr]"));
  const std::string resolved = texture.GetResolvedPath();
  CHECK(!resolved.empty());
  CHECK_EQ(ArGetResolver().GetExtension(resolved), std::string("hdr"));

  // Through the resolver: bytes that decode as a Radiance image.
  std::shared_ptr<ArAsset> asset = ArGetResolver().OpenAsset(ArResolvedPath(resolved));
  CHECK(asset != nullptr);
  FloatImage expected;
  std::string error;
  if (asset) {
    const std::shared_ptr<const char> buffer = asset->GetBuffer();
    CHECK(usd_scene_import::DecodeRadianceHdr(std::string(buffer.get(), asset->GetSize()), 1u << 24,
                                              &expected, &error));
  }
  CHECK_EQ(expected.width, 1024);
  CHECK_EQ(expected.height, 512);

  // Through Hio: the size is right and the pixels are the ones of the asset.
  int w = 0, h = 0, components = 0;
  std::vector<float> pixels;
  CHECK(ReadWithHio(resolved, &w, &h, &components, &pixels));
  CHECK_EQ(w, 1024);
  CHECK_EQ(h, 512);
  if (w == 1024 && h == 512 && expected.width == 1024) {
    double worst = 0;
    for (int y = 0; y < h; y += 7)
      for (int x = 0; x < w; x += 5)
        for (int c = 0; c < 3; ++c)
          worst = std::max(worst, std::fabs(double(pixels[(static_cast<size_t>(y) * w + x) * components + c]) -
                                            expected.Pixel(x, y)[c]));
    CHECK_NEAR(worst, 0, 1e-6);
  }
}

TEST(HioReadsAnExrDomeWhenTheBuildCan) {
  TempFolder folder;
  const int n = 16;
  const std::vector<float> map = LobeMap(n);
  // Write the map as an EXR with Hio itself (half floats, as most pbrt-v4 maps are).
  {
    HioImageSharedPtr writer = HioImage::OpenForWriting(folder.File("maps/sky.exr"));
    if (!writer) {
      std::printf("note: no EXR writer in this OpenUSD; the EXR test is skipped\n");
      return;
    }
    HioImage::StorageSpec spec;
    spec.width = n;
    spec.height = n;
    spec.depth = 1;
    spec.format = HioFormatFloat32Vec3;
    spec.flipped = false;
    spec.data = const_cast<float*>(map.data());
    if (!writer->Write(spec)) {
      std::printf("note: the EXR writer failed; the EXR test is skipped\n");
      return;
    }
  }
  WriteScene(folder.File("scene.pbrt"), "maps/sky.exr");
  const SdfAssetPath texture = DomeTexture(folder.File("scene.pbrt"));
  CHECK(TfStringEndsWith(texture.GetAssetPath(), "/scene.pbrt[maps/sky.exr.zflip.latlong.hdr]"));
  int w = 0, h = 0, components = 0;
  std::vector<float> pixels;
  CHECK(ReadWithHio(texture.GetResolvedPath(), &w, &h, &components, &pixels));
  CHECK_EQ(w, 1024);
  CHECK_EQ(h, 512);
  // The flipped read of a lobe at +x: with z mirrored it is still at +x, which is
  // the lat-long pixel at a quarter of the width, half the height.
  if (w == 1024 && h == 512) {
    size_t best = 0;
    for (size_t i = 0; i < pixels.size() / components; ++i)
      if (pixels[i * components] > pixels[best * components]) best = i;
    const int bx = static_cast<int>(best % w), by = static_cast<int>(best / w);
    CHECK(std::abs(bx - 256) <= 20);
    CHECK(std::abs(by - 256) <= 20);
  }
}

TEST(AnUnreadableOrNonSquareExrFallsBackToAUniformDome) {
  TempFolder folder;
  // A file called .exr that is not one: the image reader refuses it, the dome is uniform.
  {
    std::ofstream out(folder.File("maps/junk.exr"), std::ios::binary);
    out << "this is not an exr file";
  }
  WriteScene(folder.File("scene.pbrt"), "maps/junk.exr");
  const SdfAssetPath texture = DomeTexture(folder.File("scene.pbrt"));
  CHECK(texture.GetAssetPath().empty());
}

TEST(AMapOutsideTheSceneFolderIsReadThroughTheResolver) {
  TempFolder folder;
  const int n = 16;
  fs::create_directories(folder.path / "textures");
  WritePfm(folder.File("textures/sky.pfm"), n, LobeMap(n));
  fs::create_directories(folder.path / "scenes");
  WriteScene(folder.File("scenes/scene.pbrt"), "../textures/sky.pfm");
  const SdfAssetPath texture = DomeTexture(folder.File("scenes/scene.pbrt"));
  CHECK(TfStringEndsWith(texture.GetAssetPath(),
                         "/scenes/scene.pbrt[../textures/sky.pfm.zflip.latlong.hdr]"));
  int w = 0, h = 0, components = 0;
  std::vector<float> pixels;
  CHECK(ReadWithHio(texture.GetResolvedPath(), &w, &h, &components, &pixels));
  CHECK_EQ(w, 1024);
  CHECK_EQ(h, 512);
  // The image, not a constant: the lobe is far brighter than the floor.
  if (w == 1024 && h == 512) {
    float lo = pixels[0], hi = pixels[0];
    for (size_t i = 0; i < pixels.size() / components; ++i) {
      lo = std::min(lo, pixels[i * components]);
      hi = std::max(hi, pixels[i * components]);
    }
    CHECK(hi > 4 * lo);
  }
}

TEST(AMissingMapGivesNoTextureAndNoInventedDome) {
  TempFolder folder;
  fs::create_directories(folder.path / "scenes");
  WriteScene(folder.File("scenes/scene.pbrt"), "../textures/nope.pfm");
  const SdfAssetPath texture = DomeTexture(folder.File("scenes/scene.pbrt"));
  CHECK(texture.GetAssetPath().empty());
  UsdStageRefPtr stage = UsdStage::Open(folder.File("scenes/scene.pbrt"));
  CHECK(stage);
  if (!stage) return;
  UsdLuxDomeLight dome(stage->GetPrimAtPath(SdfPath("/Scene/Lights/Dome")));
  GfVec3f color(0);
  dome.GetColorAttr().Get(&color);
  // The dome keeps pbrt's default white; the image's mean is never made up.
  CHECK_NEAR(color[0], 1, 1e-6);
}

TEST(OtherPathsDoNotResolve) {
  TempFolder folder;
  WritePfm(folder.File("maps/sky.pfm"), 8, LobeMap(8));
  WriteScene(folder.File("scene.pbrt"), "maps/sky.pfm");
  const std::string scene = folder.File("scene.pbrt");
  CHECK(!ArGetResolver().Resolve(scene + "[maps/sky.pfm.latlong.hdr]").empty());
  for (const char* packaged : {"../scene.pbrt.latlong.hdr", "maps/sky.pfm.hdr", "maps/nope.pfm.latlong.hdr",
                               "/maps/sky.pfm.latlong.hdr", "maps\\sky.pfm.latlong.hdr",
                               "maps/../sky.pfm.latlong.hdr"}) {
    CHECK(ArGetResolver().Resolve(scene + "[" + packaged + "]").empty());
  }
}

int main() { return RUN_ALL_TESTS(); }
