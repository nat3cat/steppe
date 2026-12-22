// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A bounded filename component between the DSP artifact's prefix and suffix.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>

#include "supple/base/hash.h"

namespace supple::dsp_commands {
inline std::string artifactId(std::string_view id) {
    std::string readable;
    // Reserve the encoded suffix shape so a raw ID cannot impersonate it.
    bool reserved = id.size() >= 17 && id[id.size() - 17] == '-';
    if (reserved)
        for (const char c : id.substr(id.size() - 16))
            reserved &= (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    bool altered = id.size() > 64 || reserved;
    for (const unsigned char c : id) {
        const bool safe = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                          (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        altered |= !safe;
        if (readable.size() < 64) readable += safe ? static_cast<char>(c) : '_';
    }
    if (readable.empty()) {
        readable = "_";
        altered = true;
    }
    if (altered) {
        readable += '-';
        const std::uint64_t hash = fnv1a(id);
        constexpr char hex[] = "0123456789abcdef";
        for (int shift = 60; shift >= 0; shift -= 4) readable += hex[(hash >> shift) & 15];
    }
    return readable;
}
}  // namespace supple::dsp_commands
