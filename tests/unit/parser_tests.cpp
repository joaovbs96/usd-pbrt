// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0

#include <clocale>
#include <cstdio>
#include <string>
#include <vector>

#include "pbrt/camera.h"
#include "pbrt/parser.h"
#include "pbrt/tokenizer.h"
#include "test_support.h"

using namespace usd_pbrt;
using usd_scene_import::HasError;
using usd_scene_import::Problems;

namespace {

bool MessageContains(const Problems& problems, const std::string& text) {
  for (const auto& p : problems)
    if (p.message.find(text) != std::string::npos) return true;
  return false;
}

}  // namespace

TEST(TokenizesDirectivesStringsNumbersAndBrackets) {
  std::vector<Token> tokens;
  Problems problems;
  const std::string text =
      "# a comment\n"
      "Shape \"trianglemesh\" \"point3 P\" [ 0 0 0  1.5e0 -2 +3 ]\n"
      "\"bool twosided\" true # trailing\n";
  CHECK(Tokenize(text, &tokens, &problems));
  CHECK(problems.empty());
  CHECK_EQ(tokens.size(), size_t(13));
  CHECK(tokens[0].kind == TokenKind::kWord);
  CHECK_EQ(std::string(tokens[0].text), std::string("Shape"));
  CHECK_EQ(tokens[0].line, 2);
  CHECK(tokens[1].kind == TokenKind::kString);
  CHECK_EQ(std::string(tokens[1].text), std::string("trianglemesh"));
  CHECK(tokens[3].kind == TokenKind::kLBracket);
  CHECK(tokens[4].kind == TokenKind::kNumber);
  CHECK_NEAR(tokens[7].number, 1.5, 1e-12);
  CHECK_NEAR(tokens[8].number, -2, 1e-12);
  CHECK_NEAR(tokens[9].number, 3, 1e-12);
  CHECK(tokens[10].kind == TokenKind::kRBracket);
  CHECK_EQ(tokens[11].line, 3);
  CHECK(tokens[12].kind == TokenKind::kWord);
  CHECK_EQ(std::string(tokens[12].text), std::string("true"));
}

TEST(BracketsNeedNoSpaces) {
  std::vector<Token> tokens;
  Problems problems;
  CHECK(Tokenize("A[1 2]\"s\"[3]", &tokens, &problems));
  CHECK_EQ(tokens.size(), size_t(9));
}

TEST(StringEscapesAreAppliedOnRequest) {
  std::vector<Token> tokens;
  Problems problems;
  const std::string text = "\"a\\\"b\\\\c\\n\"";
  CHECK(Tokenize(text, &tokens, &problems));
  CHECK_EQ(tokens.size(), size_t(1));
  CHECK(tokens[0].has_escapes);
  CHECK_EQ(UnescapedString(tokens[0]), std::string("a\"b\\c\n"));
}

TEST(UnterminatedStringsAndBadNumbersAreErrorsWithLines) {
  std::vector<Token> tokens;
  Problems problems;
  CHECK(!Tokenize("Shape\n\"abc\n\"def\"", &tokens, &problems));
  CHECK(HasError(problems));
  CHECK_EQ(problems[0].line, 2);
  CHECK(!MessageContains(problems, "abc"));

  problems.clear();
  tokens.clear();
  CHECK(!Tokenize("Translate 1 2 3x", &tokens, &problems));
  CHECK_EQ(problems[0].line, 1);
  CHECK(MessageContains(problems, "invalid number"));

  problems.clear();
  tokens.clear();
  CHECK(!Tokenize("\"open", &tokens, &problems));
  problems.clear();
  tokens.clear();
  CHECK(!Tokenize("\"backslash at end\\", &tokens, &problems));
  // A backslash does not carry a string onto the next line.
  problems.clear();
  tokens.clear();
  CHECK(!Tokenize("Shape\n\"a\\\nb\"", &tokens, &problems));
  CHECK_EQ(problems[0].line, 2);
}

TEST(FindsWorldBeginAndRecordsIncludes) {
  SceneDescription scene;
  Problems problems;
  const std::string text =
      "LookAt 0 0 5 0 0 0 0 1 0\n"
      "Include \"cameras/view.pbrt\"\n"
      "WorldBegin\n"
      "  Import \"materials.pbrt\"\n"
      "  # Include \"commented.pbrt\"\n";
  CHECK(ParsePbrtScene(text, &scene, &problems));
  CHECK_EQ(scene.version, std::string("v4"));
  CHECK_EQ(scene.includes.size(), size_t(2));
  CHECK_EQ(scene.includes[0].file, std::string("cameras/view.pbrt"));
  CHECK(!scene.includes[0].is_import);
  CHECK_EQ(scene.includes[0].line, 2);
  CHECK(scene.includes[1].is_import);
  CHECK_EQ(scene.includes[1].line, 4);
}

TEST(AFileWithoutWorldBeginIsNotAScene) {
  SceneDescription scene;
  Problems problems;
  CHECK(!ParsePbrtScene("Shape \"sphere\"\n", &scene, &problems));
  CHECK(MessageContains(problems, "no WorldBegin"));
  problems.clear();
  CHECK(!ParsePbrtScene("", &scene, &problems));
  problems.clear();
  // A quoted "WorldBegin" is data, not the directive.
  CHECK(!ParsePbrtScene("Texture \"WorldBegin\" \"float\" \"constant\"", &scene, &problems));
}

TEST(IncludeNeedsAFileName) {
  SceneDescription scene;
  Problems problems;
  CHECK(!ParsePbrtScene("Include WorldBegin", &scene, &problems));
  CHECK(MessageContains(problems, "no file name"));
  problems.clear();
  CHECK(!ParsePbrtScene("WorldBegin\nImport", &scene, &problems));
}

// ---------------------------------------------------------------------------
// Spectrum files

TEST(SpectrumFilesAreWavelengthValuePairs) {
  std::vector<double> pairs;
  CHECK(ParseSpectrumFile("# measured\n400 0.5\n500 .25 # tail\n6e2 +1e-1\n", &pairs));
  CHECK_EQ(pairs.size(), size_t(6));
  CHECK_NEAR(pairs[3], 0.25, 0);
  CHECK_NEAR(pairs[4], 600, 0);
  CHECK_NEAR(pairs[5], 0.1, 1e-15);
  CHECK(!ParseSpectrumFile("400 0.5 500", &pairs));       // odd count
  CHECK(!ParseSpectrumFile("500 0.5 400 0.5", &pairs));   // not increasing
  CHECK(!ParseSpectrumFile("400 0.5 400 0.6", &pairs));   // not strictly increasing
  CHECK(!ParseSpectrumFile("400, 0.5", &pairs));          // other characters
  CHECK(!ParseSpectrumFile("# nothing\n", &pairs));
  CHECK(pairs.empty());
}

TEST(NamedSpectraAreNotFiles) {
  for (const char* name : {"glass-BK7", "metal-Au-k", "metal-CuZn-eta", "stdillum-F12",
                           "illum-acesD60", "canon_eos_5d_mkiv_g", "sony_ilce_9_b"})
    CHECK(IsPbrtNamedSpectrum(name));
  for (const char* name : {"glass-X", "metal-Pb-eta", "stdillum-F13", "lamp.spd", "nikon_d850"})
    CHECK(!IsPbrtNamedSpectrum(name));
}

TEST(ASpectrumFileBecomesAnInlineSpectrum) {
  ParseOptions options;
  options.root_dir = "scene";
  options.base_dir = "scene";
  options.reader = [](const std::string& path, std::string* bytes, std::string* error) {
    if (path == "scene/spd/lamp.spd") {
      *bytes = "400 1\n700 2\n";
      return true;
    }
    if (path == "scene/bad.spd") {
      *bytes = "400 1 700";
      return true;
    }
    *error = "missing";
    return false;
  };
  SceneDescription scene;
  Problems problems;
  CHECK(ParsePbrtScene("WorldBegin\nLightSource \"point\" \"spectrum I\" \"spd/lamp.spd\"\n"
                       "Material \"conductor\" \"spectrum eta\" \"metal-Au-eta\"\n"
                       "Material \"diffuse\" \"spectrum reflectance\" \"bad.spd\"\n"
                       "Material \"diffuse\" \"spectrum reflectance\" \"none.spd\"\n",
                       options, &scene, &problems));
  const Param* lamp = scene.lights[0].params.FindAny("I");
  CHECK(lamp != nullptr);
  CHECK(lamp && lamp->strings.empty() && lamp->numbers.size() == 4 && lamp->numbers[3] == 2);
  // A named spectrum stays a name.
  CHECK_EQ(scene.inline_materials[0].params.FindAny("eta")->strings[0],
           std::string("metal-Au-eta"));
  // A malformed or missing file drops the parameter.
  CHECK(scene.inline_materials[1].params.FindAny("reflectance") == nullptr);
  CHECK(scene.inline_materials[2].params.FindAny("reflectance") == nullptr);
  CHECK_EQ(scene.dropped.size(), size_t(2));
  CHECK(!MessageContains(problems, "none.spd"));
}

// ---------------------------------------------------------------------------
// Numbers do not depend on the process locale

namespace {

// Switches LC_NUMERIC to a locale with a decimal comma for the scope; false
// when the system has none.
struct CommaLocale {
  std::string saved;
  bool active = false;
  CommaLocale() {
    const char* current = std::setlocale(LC_NUMERIC, nullptr);
    saved = current ? current : "C";
    for (const char* name : {"de_DE.UTF-8", "de_DE.utf8", "de_DE", "German_Germany.1252",
                             "de-DE", "fr_FR.UTF-8", "fr_FR"}) {
      if (std::setlocale(LC_NUMERIC, name) && std::localeconv()->decimal_point[0] == ',') {
        active = true;
        return;
      }
    }
    std::setlocale(LC_NUMERIC, saved.c_str());
  }
  ~CommaLocale() { std::setlocale(LC_NUMERIC, saved.c_str()); }
};

}  // namespace

TEST(NumbersAreReadAndWrittenTheSameUnderADecimalCommaLocale) {
  CommaLocale locale;
  if (!locale.active) {
    std::printf("  (skipped: no locale with a decimal comma)\n");
    return;
  }
  SceneDescription scene;
  Problems problems;
  CHECK(ParsePbrtScene("WorldBegin Shape \"sphere\" \"float radius\" 1.5", &scene, &problems));
  CHECK_NEAR(scene.shapes[0].params.Float("radius", 0), 1.5, 0);
  std::vector<double> pairs;
  CHECK(ParseSpectrumFile("400 0.5\n700 0.25\n", &pairs));
  CHECK_EQ(pairs.size(), size_t(4));
  CHECK_NEAR(pairs[1], 0.5, 0);
  CHECK_EQ(FormatNumber(1.5), std::string("1.5"));
  CHECK_EQ(FormatNumber(-0.125), std::string("-0.125"));
  // A realistic camera's lens file.
  LensSystem lens;
  std::string error;
  CHECK(AnalyseLens("50 5 1.5 20\n0 95 0 20\n", 10, 5, &lens, &error));
  CHECK_NEAR(lens.focal_length, 100, 1e-9);
}

int main() { return RUN_ALL_TESTS(); }
