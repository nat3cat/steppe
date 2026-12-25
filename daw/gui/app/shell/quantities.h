// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Numbers of things and sizes of files, as questions and lists say them.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

namespace supple::gui {

inline std::string counted(std::size_t n, const char* one, const char* many) {
    return std::to_string(n) + " " + (n == 1 ? one : many);
}

inline std::string diskSize(std::int64_t bytes) {
    char text[32] = {};
    if (bytes >= 1'000'000)
        std::snprintf(text, sizeof text, "%.1f MB", static_cast<double>(bytes) / 1e6);
    else
        std::snprintf(text, sizeof text, "%lld kB",
                      static_cast<long long>(std::max<std::int64_t>(1, (bytes + 999) / 1000)));
    return text;
}

}  // namespace supple::gui
