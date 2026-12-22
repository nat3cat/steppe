// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// Case and white space in ASCII. Other bytes, UTF-8 included, pass through
// unchanged and the C locale is never consulted, so the result is the same on
// every machine. For names, keys and file extensions, not for prose.
#pragma once
#include <algorithm>
#include <string>
#include <string_view>

namespace supple::ascii {
constexpr char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
constexpr char upper(char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c; }
constexpr bool isSpace(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }

inline std::string lower(std::string_view text) {
    std::string out(text);
    for (char& c : out) c = lower(c);
    return out;
}

constexpr bool equalsIgnoreCase(std::string_view a, std::string_view b) {
    return std::ranges::equal(
        a, b, {}, [](char c) { return lower(c); }, [](char c) { return lower(c); });
}
constexpr bool startsWithIgnoreCase(std::string_view text, std::string_view prefix) {
    return text.size() >= prefix.size() && equalsIgnoreCase(text.substr(0, prefix.size()), prefix);
}
constexpr bool containsIgnoreCase(std::string_view text, std::string_view needle) {
    return needle.empty() ||
           !std::ranges::search(
                text, needle, {}, [](char c) { return lower(c); }, [](char c) { return lower(c); })
                .empty();
}

// The part of `text` between its leading and trailing white space.
constexpr std::string_view trim(std::string_view text) {
    while (!text.empty() && isSpace(text.front())) text.remove_prefix(1);
    while (!text.empty() && isSpace(text.back())) text.remove_suffix(1);
    return text;
}

constexpr bool isDigit(char c) { return c >= '0' && c <= '9'; }
constexpr bool isAlnum(char c) { return isDigit(c) || (lower(c) >= 'a' && lower(c) <= 'z'); }

// The key a label gives: "High Cut" -> high_cut, "12 dB/oct" -> p12_db_oct.
inline std::string labelKey(std::string_view label) {
    std::string key;
    bool gap = false;
    for (char c : label) {
        if (isAlnum(c)) {
            if (gap && !key.empty()) key += '_';
            gap = false;
            key += lower(c);
        } else {
            gap = true;
        }
    }
    if (!key.empty() && isDigit(key[0])) key.insert(0, 1, 'p');
    return key;
}
}  // namespace supple::ascii
