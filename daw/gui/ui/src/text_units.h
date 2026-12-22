// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Steps through UTF-8 text by character and by word, in bytes: what the caret
// and the erasing keys of a text field and a text area move over.
#pragma once

#include <cctype>
#include <cstddef>
#include <string>

namespace supple::ui::text_units {

inline bool continuation(char c) { return (static_cast<unsigned char>(c) & 0xC0) == 0x80; }

inline std::size_t nextBoundary(const std::string& s, std::size_t i) {
    if (i >= s.size()) return s.size();
    ++i;
    while (i < s.size() && continuation(s[i])) ++i;
    return i;
}

inline std::size_t prevBoundary(const std::string& s, std::size_t i) {
    if (i == 0) return 0;
    --i;
    while (i > 0 && continuation(s[i])) --i;
    return i;
}

// '#' belongs to a word: note names ("C#4").
inline bool wordChar(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '#' ||
           (static_cast<unsigned char>(c) & 0x80);
}

// A line's end is a stop of its own.
inline std::size_t nextWord(const std::string& s, std::size_t i) {
    while (i < s.size() && !wordChar(s[i]) && s[i] != '\n') i = nextBoundary(s, i);
    if (i < s.size() && s[i] == '\n') return i + 1;
    while (i < s.size() && wordChar(s[i])) i = nextBoundary(s, i);
    return i;
}

inline std::size_t prevWord(const std::string& s, std::size_t i) {
    if (i > 0 && s[i - 1] == '\n') return i - 1;
    while (i > 0 && !wordChar(s[prevBoundary(s, i)]) && s[i - 1] != '\n') i = prevBoundary(s, i);
    while (i > 0 && wordChar(s[prevBoundary(s, i)])) i = prevBoundary(s, i);
    return i;
}

}  // namespace supple::ui::text_units
