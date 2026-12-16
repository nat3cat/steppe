// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

namespace supple::engine {

// The song position of a running frame a listener recorded, from the rows a render with
// `OfflineSettings::songClock` set wrote: linear between block starts, and the last block's
// slope after the last row. Under a master playrate a frame is device time, and the song
// position at it is the start plus the integral of the rate, not the start plus the frame over
// the sample rate; at unity the two are the same. Empty rows: the unity formula.
inline double songSecondsAt(const std::vector<std::pair<std::int64_t, double>>& rows, double frame,
                            double startSeconds, double rate) {
    if (rows.empty()) return startSeconds + frame / rate;
    auto next = std::upper_bound(rows.begin(), rows.end(), frame,
                                 [](double f, const auto& row) { return f < double(row.first); });
    if (next == rows.begin())
        return rows.front().second + (frame - double(rows.front().first)) / rate;
    const auto& at = *(next - 1);
    double slope = 1.0 / rate;  // song seconds per frame
    if (next != rows.end())
        slope = (next->second - at.second) / double(next->first - at.first);
    else if (next - 1 != rows.begin()) {
        const auto& before = *(next - 2);
        slope = (at.second - before.second) / double(at.first - before.first);
    }
    return at.second + (frame - double(at.first)) * slope;
}

}  // namespace supple::engine
