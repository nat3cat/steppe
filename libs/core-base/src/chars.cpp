// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include "supple/base/chars.h"

#include <fast_float/fast_float.h>

#include <cmath>
#include <iterator>

namespace supple {
namespace {
template <typename T>
std::from_chars_result parse(const char* first, const char* last, T& value) noexcept {
    // fast_float writes zero/infinity on range errors; std::from_chars keeps
    // the caller's value unchanged. Publish the parsed value only on success.
    T parsed{};
    const auto result = fast_float::from_chars(first, last, parsed);
    if (result.ec == std::errc{}) value = parsed;
    return {result.ptr, result.ec};
}
}  // namespace

std::from_chars_result fromChars(const char* first, const char* last, float& value) noexcept {
    return parse(first, last, value);
}

std::from_chars_result fromChars(const char* first, const char* last, double& value) noexcept {
    return parse(first, last, value);
}

std::optional<double> parseNumber(std::string_view text) noexcept {
    const auto first = text.find_first_not_of(" \t");
    if (first == std::string_view::npos) return std::nullopt;
    text = text.substr(first, text.find_last_not_of(" \t") - first + 1);
    if (text.starts_with('+')) {
        text.remove_prefix(1);
        if (text.starts_with('-')) return std::nullopt;
    }
    double value = 0;
    const auto [end, ec] = fromChars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || end != text.data() + text.size() || !std::isfinite(value))
        return std::nullopt;
    return value;
}

std::string numberText(double value) {
    char text[32];
    const auto result = std::to_chars(text, std::end(text), value);
    return std::string(text, result.ptr);
}
}  // namespace supple
