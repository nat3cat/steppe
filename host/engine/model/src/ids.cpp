// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/model/session.h"

#include <charconv>

namespace supple::model {

namespace {
constexpr std::string_view kPrefixes[kKindCount] = {"tr", "it", "tk", "md", "mi", "fx", "sd", "en",
                                                    "ai", "mk", "rg", "tp", "ts", "gr", "ln", "rj",
                                                    "rk", "mo", "cb", "mr", "cx", "sc", "cl"};

// Ids parse by prefix, so every kind needs one and no two may share it. A
// kind added without a prefix leaves an empty one at the end of the array
// (the initializer is shorter than kKindCount) and fails here.
constexpr bool prefixesAreUnique() {
    for (std::size_t i = 0; i < kKindCount; ++i) {
        if (kPrefixes[i].empty()) return false;
        for (std::size_t j = 0; j < i; ++j)
            if (kPrefixes[i] == kPrefixes[j]) return false;
    }
    return true;
}
static_assert(prefixesAreUnique(), "every Kind needs a distinct, non-empty id prefix");
}  // namespace

std::string_view prefix(Kind kind) {
    return kind == Kind::Project ? "project" : kPrefixes[static_cast<std::size_t>(kind)];
}

std::string_view kindWord(Kind kind) {
    static constexpr std::string_view kWords[kKindCount] = {
        "track",    "item",   "take",   "media",      "midi",    "fx",    "route", "env",
        "autoitem", "marker", "region", "tempo",      "timesig", "group", "lane",  "render",
        "rack",     "module", "cable",  "modulation", "context", "scene", "clip"};
    return kind == Kind::Project ? "project" : kWords[static_cast<std::size_t>(kind)];
}

std::optional<Kind> kindFromPrefix(std::string_view p) {
    for (std::size_t i = 0; i < kKindCount; ++i)
        if (kPrefixes[i] == p) return static_cast<Kind>(i);
    return std::nullopt;
}

std::string Id::str() const {
    return *this == kProject ? "project" : std::string(prefix(kind)) + "_" + std::to_string(n);
}

std::optional<Id> Id::parse(std::string_view text) {
    if (text == "project") return kProject;
    const auto us = text.find('_');
    if (us == std::string_view::npos || us + 1 >= text.size()) return std::nullopt;
    auto k = kindFromPrefix(text.substr(0, us));
    if (!k) return std::nullopt;
    const std::string_view digits = text.substr(us + 1);
    if (digits.size() > 1 && digits.front() == '0') return std::nullopt;  // canonical only
    std::uint32_t n = 0;
    auto [end, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), n);
    if (ec != std::errc{} || end != digits.data() + digits.size()) return std::nullopt;
    return Id{*k, n};
}

}  // namespace supple::model
