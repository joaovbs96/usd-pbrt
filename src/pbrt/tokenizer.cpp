// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0

#include "pbrt/tokenizer.h"

#include <cmath>
#include <cstddef>

#include "usd_scene_import/io/number.h"

namespace usd_pbrt {

namespace {

bool IsSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

bool IsDelimiter(char c) { return IsSpace(c) || c == '"' || c == '[' || c == ']' || c == '#'; }

bool StartsNumber(char c) { return (c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.'; }

}  // namespace

bool Tokenize(std::string_view bytes, std::vector<Token>* tokens,
              usd_scene_import::Problems* problems) {
  size_t i = 0;
  int line = 1;
  while (i < bytes.size()) {
    const char c = bytes[i];
    if (c == '\n') {
      ++line;
      ++i;
    } else if (IsSpace(c)) {
      ++i;
    } else if (c == '#') {
      while (i < bytes.size() && bytes[i] != '\n') ++i;
    } else if (c == '[' || c == ']') {
      Token t;
      t.kind = c == '[' ? TokenKind::kLBracket : TokenKind::kRBracket;
      t.text = bytes.substr(i, 1);
      t.line = line;
      tokens->push_back(t);
      ++i;
    } else if (c == '"') {
      Token t;
      t.kind = TokenKind::kString;
      t.line = line;
      const size_t start = ++i;
      bool closed = false;
      while (i < bytes.size()) {
        if (bytes[i] == '\\') {
          if (i + 1 < bytes.size() && bytes[i + 1] == '\n') break;
          t.has_escapes = true;
          i += 2;
          continue;
        }
        if (bytes[i] == '"') {
          closed = true;
          break;
        }
        if (bytes[i] == '\n') break;
        ++i;
      }
      if (!closed) {
        usd_scene_import::AddError(problems, t.line,
                                   "unterminated string (a string must close on the same line)");
        return false;
      }
      t.text = bytes.substr(start, i - start);
      tokens->push_back(t);
      ++i;  // closing quote
    } else {
      const size_t start = i;
      while (i < bytes.size() && !IsDelimiter(bytes[i])) ++i;
      Token t;
      t.line = line;
      t.text = bytes.substr(start, i - start);
      if (StartsNumber(c)) {
        double v = 0;
        size_t used = 0;
        if (!usd_scene_import::ParseCNumber(t.text, &v, &used) || used != t.text.size() ||
            !std::isfinite(v)) {
          usd_scene_import::AddError(problems, line, "invalid number");
          return false;
        }
        t.kind = TokenKind::kNumber;
        t.number = v;
      } else {
        t.kind = TokenKind::kWord;
      }
      tokens->push_back(t);
    }
  }
  return true;
}

std::string UnescapedString(const Token& token) {
  std::string out;
  out.reserve(token.text.size());
  for (size_t i = 0; i < token.text.size(); ++i) {
    char c = token.text[i];
    if (c == '\\' && i + 1 < token.text.size()) {
      c = token.text[++i];
      switch (c) {
        case 'n': c = '\n'; break;
        case 't': c = '\t'; break;
        case 'b': c = '\b'; break;
        case 'f': c = '\f'; break;
        case 'r': c = '\r'; break;
        default: break;  // \\ \" \' and anything else: the character itself
      }
    }
    out += c;
  }
  return out;
}

}  // namespace usd_pbrt
