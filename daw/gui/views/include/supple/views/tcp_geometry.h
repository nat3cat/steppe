// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <algorithm>
#include <cmath>

namespace supple::views {

// Shared by TCP drawing, resize hit testing and the layout's height clamp.
struct TcpRowGeometry {
    static constexpr float kWidth = 276;
    static constexpr float kCellWidth = 25, kCellHeight = 22, kCellGap = 1;
    static constexpr float kStateTop = 4, kMixTop = 29, kLinkTop = 54;
    static constexpr float kLeft = 11, kMark = 16, kMeterWidth = 10;
    static constexpr float kResizeGrip = 4, kMinHeight = 24;
    static constexpr float kMixHeight = 40, kFullHeight = 58;
    static constexpr float kAllLinesHeight = kLinkTop + kCellHeight + kResizeGrip;

    // The same three lines compress to fit previously saved heights. The
    // grip below the controls remains available even at the smallest size.
    static float width(float viewport) {
        return viewport < 640 ? 206.f : viewport < 875 ? 238.f : kWidth;
    }
    explicit TcpRowGeometry(float height) {
        const float lines = height >= kFullHeight ? 3 : height >= kMixHeight ? 2 : 1;
        const float available = height - kResizeGrip;
        const bool dense = available < lines * (kCellHeight + 3);
        top = dense ? 2.f : kStateTop;
        const float gap = dense ? 2.f : 3.f;
        cell = std::min(kCellHeight, std::floor((available - top - (lines - 1) * gap) / lines));
        mix = top + cell + gap;
        links = mix + cell + gap;
    }
    float top, cell, mix, links;
};

}  // namespace supple::views
