// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// The image reader of the environment lights, called directly: .exr files with
// one to four channels, alpha among them, half and float, PIZ and ZIP, tagged
// colour spaces and undecodable compressions, read as float RGB; and the alpha
// of .png files. CPU only. The files in tests/data/images were written by
// OpenEXR (through oiiotool) and by a small PNG writer.
//
// On Linux CTest runs this test with glibc's malloc checker preloaded, which
// aborts the test when a write lands past the end of a heap block.

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

#include "pbrt/environmentReader.h"
#include "test_support.h"

namespace fs = std::filesystem;
using usd_pbrt::FloatImage;

namespace {

struct TempFolder {
  fs::path path;
  TempFolder() {
    path = fs::temp_directory_path() /
           ("usd_pbrt_exr_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(path);
  }
  ~TempFolder() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
  std::string File(const std::string& name) const { return (path / name).generic_string(); }
};

// Writes an uncompressed scanline EXR of float channels (unsigned int with `uint_channels`).
// `channels` are the names in the file's order (OpenEXR keeps them sorted: A, B, G, R);
// value(x, y, name) gives each sample.
void WriteExr(const std::string& path, int w, int h, const std::vector<std::string>& channels,
              const std::function<float(int, int, const std::string&)>& value,
              bool uint_channels = false) {
  std::string out;
  auto put = [&](const void* p, size_t size) { out.append(static_cast<const char*>(p), size); };
  auto put_int = [&](std::int32_t v) { put(&v, 4); };
  auto put_text = [&](const char* s) { out.append(s, std::strlen(s) + 1); };
  auto attribute = [&](const char* name, const char* type, const std::string& bytes) {
    put_text(name);
    put_text(type);
    put_int(static_cast<std::int32_t>(bytes.size()));
    out += bytes;
  };
  const unsigned char magic[4] = {0x76, 0x2f, 0x31, 0x01};
  put(magic, 4);
  put_int(2);
  {
    std::string list;
    for (const std::string& name : channels) {
      list.append(name.c_str(), name.size() + 1);
      const std::int32_t fields[4] = {uint_channels ? 0 : 2 /* float */, 0, 1, 1};
      list.append(reinterpret_cast<const char*>(fields), 16);
    }
    list.push_back('\0');
    attribute("channels", "chlist", list);
  }
  attribute("compression", "compression", std::string(1, '\0'));
  const std::int32_t window[4] = {0, 0, w - 1, h - 1};
  attribute("dataWindow", "box2i", std::string(reinterpret_cast<const char*>(window), 16));
  attribute("displayWindow", "box2i", std::string(reinterpret_cast<const char*>(window), 16));
  attribute("lineOrder", "lineOrder", std::string(1, '\0'));
  const float one = 1.0f, zeros[2] = {0, 0};
  attribute("pixelAspectRatio", "float", std::string(reinterpret_cast<const char*>(&one), 4));
  attribute("screenWindowCenter", "v2f", std::string(reinterpret_cast<const char*>(zeros), 8));
  attribute("screenWindowWidth", "float", std::string(reinterpret_cast<const char*>(&one), 4));
  out.push_back('\0');
  const size_t table = out.size();
  out.resize(table + static_cast<size_t>(h) * 8);
  for (int y = 0; y < h; ++y) {
    const std::uint64_t offset = out.size();
    std::memcpy(&out[table + static_cast<size_t>(y) * 8], &offset, 8);
    put_int(y);
    put_int(static_cast<std::int32_t>(w * channels.size() * 4));
    for (const std::string& name : channels)
      for (int x = 0; x < w; ++x) {
        const float v = value(x, y, name);
        if (uint_channels) {
          put_int(static_cast<std::int32_t>(v));
        } else {
          put(&v, 4);
        }
      }
  }
  std::ofstream file(path, std::ios::binary);
  file.write(out.data(), static_cast<std::streamsize>(out.size()));
}

// A distinct value per pixel and channel; alpha is far from every colour value.
float Sample(int x, int y, const std::string& name) {
  const float base = 0.01f * static_cast<float>(1 + x + 8 * y);
  if (name == "R" || name == "Y") return base;
  if (name == "G") return base + 0.25f;
  if (name == "B") return base + 0.5f;
  return 100.0f + static_cast<float>(x + 8 * y);  // A
}

bool Read(const std::string& path, FloatImage* image) {
  std::string error;
  const bool ok = usd_pbrt::ReadEnvironmentImageFile(path, image, &error);
  if (!ok) std::printf("read failed: %s\n", error.c_str());
  return ok;
}

}  // namespace

TEST(AnRgbaExrReadsItsColourAndDropsAlpha) {
  TempFolder folder;
  const int w = 4, h = 4;
  WriteExr(folder.File("rgba.exr"), w, h, {"A", "B", "G", "R"}, Sample);
  FloatImage image;
  CHECK(Read(folder.File("rgba.exr"), &image));
  CHECK_EQ(image.width, w);
  CHECK_EQ(image.height, h);
  CHECK_EQ(image.rgb.size(), static_cast<size_t>(w) * h * 3);
  if (image.rgb.size() != static_cast<size_t>(w) * h * 3) return;
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      const float* p = &image.rgb[(static_cast<size_t>(y) * w + x) * 3];
      CHECK_EQ(p[0], Sample(x, y, "R"));
      CHECK_EQ(p[1], Sample(x, y, "G"));
      CHECK_EQ(p[2], Sample(x, y, "B"));
    }
}

TEST(AnRgbExrReadsItsColour) {
  TempFolder folder;
  const int w = 3, h = 2;
  WriteExr(folder.File("rgb.exr"), w, h, {"B", "G", "R"}, Sample);
  FloatImage image;
  CHECK(Read(folder.File("rgb.exr"), &image));
  CHECK_EQ(image.rgb.size(), static_cast<size_t>(w) * h * 3);
  if (image.rgb.size() != static_cast<size_t>(w) * h * 3) return;
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      const float* p = &image.rgb[(static_cast<size_t>(y) * w + x) * 3];
      CHECK_EQ(p[0], Sample(x, y, "R"));
      CHECK_EQ(p[1], Sample(x, y, "G"));
      CHECK_EQ(p[2], Sample(x, y, "B"));
    }
}

TEST(ALuminanceExrWithOrWithoutAlphaReadsAsGrey) {
  for (const std::vector<std::string>& channels :
       {std::vector<std::string>{"Y"}, std::vector<std::string>{"A", "Y"}}) {
    TempFolder folder;
    const int w = 4, h = 4;
    WriteExr(folder.File("y.exr"), w, h, channels, Sample);
    FloatImage image;
    CHECK(Read(folder.File("y.exr"), &image));
    CHECK_EQ(image.rgb.size(), static_cast<size_t>(w) * h * 3);
    if (image.rgb.size() != static_cast<size_t>(w) * h * 3) continue;
    for (int y = 0; y < h; ++y)
      for (int x = 0; x < w; ++x) {
        const float* p = &image.rgb[(static_cast<size_t>(y) * w + x) * 3];
        for (int c = 0; c < 3; ++c) CHECK_EQ(p[c], Sample(x, y, "Y"));
      }
  }
}

std::string Image(const std::string& name) { return std::string(USD_PBRT_IMAGE_DATA) + "/" + name; }

TEST(HalfAndPizFilesReadAsTheirUncompressedTwin) {
  FloatImage none, piz;
  CHECK(Read(Image("rgb_half_none.exr"), &none));
  CHECK(Read(Image("rgb_half_piz.exr"), &piz));
  CHECK_EQ(none.width, 32);
  CHECK_EQ(none.height, 16);
  CHECK(none.rgb == piz.rgb);
  // The top left pixel: R 0.1, G 0.2, B 0.3 of the pattern, with noise below 0.01.
  if (none.rgb.size() >= 3) {
    CHECK(none.rgb[0] >= 0.0999f && none.rgb[0] < 0.111f);
    CHECK(none.rgb[2] >= 0.2999f && none.rgb[2] < 0.311f);
  }
}

TEST(AHalfLuminanceFileReadsAsGrey) {
  FloatImage image;
  CHECK(Read(Image("y_half_piz.exr"), &image));
  CHECK_EQ(image.rgb.size(), size_t(32 * 16 * 3));
  for (size_t p = 0; p + 2 < image.rgb.size(); p += 3) {
    CHECK_EQ(image.rgb[p + 1], image.rgb[p]);
    CHECK_EQ(image.rgb[p + 2], image.rgb[p]);
  }
}

TEST(AFloatRgbaZipFileDropsAlpha) {
  FloatImage image;
  CHECK(Read(Image("rgba_float_zip.exr"), &image));
  CHECK_EQ(image.width, 16);
  CHECK_EQ(image.rgb.size(), size_t(16 * 8 * 3));
  if (image.rgb.size() >= 3) CHECK_EQ(image.rgb[0], 0.1f);
}

TEST(AnAcesFileIsConvertedToRec709WithANote) {
  FloatImage tagged, plain;
  std::string note;
  CHECK(usd_pbrt::ReadEnvironmentImageFile(Image("aces_half_piz.exr"), &tagged, &note));
  CHECK(note.find("aces2065-1") != std::string::npos);
  CHECK(Read(Image("rgb_half_piz.exr"), &plain));
  CHECK_EQ(tagged.rgb.size(), plain.rgb.size());
  CHECK(tagged.rgb != plain.rgb);
  for (float v : tagged.rgb) CHECK(v >= 0.0f);
  CHECK_EQ(usd_pbrt::ExrColorSpaceNote(Image("aces_half_piz.exr")), std::string("aces2065-1"));
  CHECK_EQ(usd_pbrt::ExrColorSpaceNote(Image("rgb_half_piz.exr")), std::string(""));
}

TEST(AnUndecodableCompressionIsAClearError) {
  FloatImage image;
  std::string error;
  CHECK(!usd_pbrt::ReadEnvironmentImageFile(Image("aces_half_dwaa.exr"), &image, &error));
  CHECK(error.find("DWAA compression") != std::string::npos);
  // The header is still read: the colour space of a DWAA texture is known.
  CHECK_EQ(usd_pbrt::ExrColorSpaceNote(Image("aces_half_dwaa.exr")), std::string("aces2065-1"));
}

TEST(UnsignedIntegerColourChannelsAreRefused) {
  TempFolder folder;
  WriteExr(folder.File("uint.exr"), 2, 2, {"B", "G", "R"}, Sample, /*uint_channels=*/true);
  FloatImage image;
  std::string error;
  CHECK(!usd_pbrt::ReadEnvironmentImageFile(folder.File("uint.exr"), &image, &error));
  CHECK(error.find("unsigned integers") != std::string::npos);
}

TEST(MissingChannelsAreFilledFromTheLeftOrZero) {
  const int w = 2, h = 2;
  const struct {
    std::vector<std::string> channels;
    const char* want[3];  // the channel each of R, G, B comes from, or "" for zero
  } cases[] = {
      {{"G", "R"}, {"R", "G", "G"}},
      {{"R"}, {"R", "R", "R"}},
      {{"B", "G"}, {"", "G", "B"}},
      {{"A"}, {"", "", ""}},
      {{"G", "R", "Y"}, {"R", "G", "G"}},  // y only while red is free
      {{"diffuse.B", "diffuse.G", "diffuse.R"}, {"R", "G", "B"}},
  };
  for (const auto& c : cases) {
    TempFolder folder;
    auto value = [](int x, int y, const std::string& name) {
      const std::string last = name.substr(name.rfind('.') == std::string::npos ? 0 : name.rfind('.') + 1);
      return Sample(x, y, last);
    };
    WriteExr(folder.File("c.exr"), w, h, c.channels, value);
    FloatImage image;
    CHECK(Read(folder.File("c.exr"), &image));
    CHECK_EQ(image.rgb.size(), size_t(w * h * 3));
    if (image.rgb.size() != size_t(w * h * 3)) continue;
    for (int y = 0; y < h; ++y)
      for (int x = 0; x < w; ++x)
        for (int k = 0; k < 3; ++k) {
          const float want = *c.want[k] ? Sample(x, y, c.want[k]) : 0.0f;
          CHECK_EQ(image.Pixel(x, y)[k], want);
        }
  }
}

TEST(PngAlphaCountsOnlyWhenSomePixelIsTranslucent) {
  const struct {
    const char* name;
    bool alpha;
  } cases[] = {
      {"p8_rgba_opaque.png", false},
      {"p8_rgba_254.png", true},          // one pixel with alpha 254
      {"p8_palette_trns.png", true},      // a palette with a tRNS chunk
      {"p8_ga_alpha.png", false},         // grey and alpha: two channels, not read
      {"p8_rgb.png", false},
      {"p16_rgba_opaque.png", false},
      {"p16_rgba_fffe.png", false},       // the high byte is 0xff
      {"p16_rgba_feff.png", true},
      {"p16_rgba_zero.png", true},
      {"rgb_half_piz.exr", false},        // not a .png
      {"missing.png", false},
  };
  for (const auto& c : cases) {
    const bool got = usd_pbrt::PngHasAlpha(Image(c.name));
    if (got != c.alpha) std::printf("  %s\n", c.name);
    CHECK_EQ(got, c.alpha);
  }
}

int main() { return RUN_ALL_TESTS(); }
