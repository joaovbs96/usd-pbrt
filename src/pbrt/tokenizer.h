// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0
//
// Tokenizer for pbrt-v4 scene files. No OpenUSD here.

#ifndef USD_PBRT_TOKENIZER_H
#define USD_PBRT_TOKENIZER_H

#include <string>
#include <string_view>
#include <vector>

#include "usd_scene_import/io/problems.h"

namespace usd_pbrt {

enum class TokenKind {
  kWord,      // a directive name, or an unquoted true / false
  kString,    // "text" (the view is the text between the quotes, escapes not applied)
  kNumber,
  kLBracket,  // [
  kRBracket,  // ]
};

struct Token {
  TokenKind kind = TokenKind::kWord;
  // Views into the source bytes, which must outlive the tokens.
  std::string_view text;
  double number = 0;       // kNumber
  bool has_escapes = false;  // kString
  int line = 1;            // 1-based line where the token starts
};

// Splits the bytes into tokens: whitespace separates, `#` starts a comment to
// the end of the line, strings are in double quotes with backslash escapes and
// may not contain a line break, numbers are read in the C locale. Returns false
// with an error in `problems` (line number, never the file's content) for an
// unterminated string or a malformed number; `tokens` then holds what was read
// before the problem.
bool Tokenize(std::string_view bytes, std::vector<Token>* tokens,
              usd_scene_import::Problems* problems);

// The text of a string token with its escapes (\n, \t, \\, \", \') applied.
std::string UnescapedString(const Token& token);

}  // namespace usd_pbrt

#endif  // USD_PBRT_TOKENIZER_H
