// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Source beats mapped to item beats; visible loop passes are bounded for drawing.
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

namespace supple::model {

inline std::vector<double> visibleLoopPasses(double position, double length, double sourceLength,
                                             bool loop, double from, double to,
                                             std::size_t limit = 8192) {
    std::vector<double> out;
    if (!(sourceLength > 0) || !std::isfinite(sourceLength) || !(length > 0)) return out;
    const double low = std::max(position, from), high = std::min(position + length, to);
    if (high < low) return out;
    if (!loop) {
        out.push_back(position);
        return out;
    }
    const double first = std::max(0.0, std::floor((low - position) / sourceLength));
    const double last = std::floor((high - position) / sourceLength);
    if (!std::isfinite(first) || !std::isfinite(last)) return out;
    double previous = -1;
    for (std::size_t n = 0; n < limit; ++n) {
        const double pass = first + static_cast<double>(n);
        if (pass > last || pass == previous) break;
        const double start = position + pass * sourceLength;
        if (start >= position + length) break;
        out.push_back(start);
        previous = pass;
    }
    return out;
}

struct SourceBeatMapping {
    double offset = 0, rate = 1, sourceLength = 0;
    double period() const { return sourceLength / rate; }
    // Where in the source pass 0 begins. An item that repeats it may begin before it (a negative
    // offset): that is within the pass before.
    double sourceOffset(bool loop) const {
        if (!loop || !(sourceLength > 0)) return offset;
        const double in = std::fmod(offset, sourceLength), up = in + sourceLength;
        return in >= 0 ? in : up < sourceLength ? up : 0;
    }
    // The pass that an editor shows the source in: the first, or the first whole one of an item
    // that begins before its source.
    int shownPass(bool loop) const { return loop && offset < 0 && sourceOffset(true) > 0 ? 1 : 0; }
    // How much later than an item that doesn't repeat it would play the source, in item beats.
    double shownShift(bool loop) const {
        return (offset - sourceOffset(loop) + shownPass(loop) * sourceLength) / rate;
    }
    double itemBeat(double sourceBeat, double pass = 0, bool loop = false) const {
        return (sourceBeat + pass * sourceLength - sourceOffset(loop)) / rate;
    }
    // tail: the largest note-end extension beyond one source period, in item
    // beats. Playback chases at most the preceding source cycle at item start.
    std::vector<double> visibleOrigins(double duration, bool loop, double from, double to,
                                       double tail = 0) const {
        if (!(rate > 0) || !std::isfinite(rate) || !(duration > 0) || !std::isfinite(duration) ||
            !(tail >= 0) || !std::isfinite(tail))
            return {};
        const double origin = itemBeat(0, 0, loop);
        if (!std::isfinite(origin)) return {};
        if (!loop)
            return std::min(duration, to) >= std::max(0.0, from) ? std::vector<double>{origin}
                                                                 : std::vector<double>{};
        if (!(period() > 0) || !std::isfinite(period())) return {};
        const double first = origin - period();
        const double span = duration - first;
        if (!std::isfinite(span)) return {};
        return visibleLoopPasses(first, span, period(), true, from - tail, to);
    }
};

}  // namespace supple::model
