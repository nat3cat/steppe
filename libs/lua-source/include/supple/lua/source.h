// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <supple/base/result.h>
#include <cstddef>
#include <optional>
#include <string_view>

namespace supple::lua::source {

enum class Kind { Name, Number, String, LongString, Comment, LongComment, Symbol };

struct Token {
    Kind kind;
    std::size_t begin, end;  // Half-open byte range, including delimiters
    SourceLoc loc;
};

// A single pass over borrowed, possibly incomplete text. Skip whitespace,
// retain comments. No VM or parser. The Lua loader still decides validity.
class Scanner {
  public:
    explicit Scanner(std::string_view text) : text_(text) {}
    std::optional<Token> next();

  private:
    void advance(std::size_t end);
    std::string_view text_;
    std::size_t pos_ = 0;
    SourceLoc loc_{1, 1};
};
}  // namespace supple::lua::source
