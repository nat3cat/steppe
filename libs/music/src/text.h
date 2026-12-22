// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Text that generated scripts, extracted voices and exported modules share.
// Installed scripts are named by their bytes, so neither function may ever
// write a value differently.
#pragma once
#include <charconv>
#include <string>
#include <string_view>

namespace supple::music::detail {

// The shortest text in general format that reads back as the same double,
// always with a point or exponent so C++ and the component language see a
// double literal: 1.0, 0.0001, 1e+20.
inline std::string realText(double x) {
    char buffer[64];
    const auto r = std::to_chars(buffer, buffer + sizeof buffer, x, std::chars_format::general);
    std::string out(buffer, r.ptr);
    if (out.find_first_of(".eE") == std::string::npos) out += ".0";
    return out;
}

// A single-line label as a string literal of C++ and of Lua.
inline std::string literal(std::string_view text) {
    std::string out = "\"";
    for (const char ch : text) {
        if (ch == '"' || ch == '\\') out += '\\';
        out += ch;
    }
    return out + "\"";
}

}  // namespace supple::music::detail
