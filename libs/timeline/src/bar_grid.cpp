// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/time/bar_grid.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace supple::time {

namespace {
constexpr double kNear = 1e-9;  // quarter notes, as TimeMap::barBeat snaps to a bar line
}

double BarGrid::inBar(double index) const {
    const bool second = std::fmod(index, 2.0) == 1.0;
    return index * step_ + (second ? swing_ * step_ / 2 : 0.0);
}

double BarGrid::lastIndex(int bar) const {
    const double end = map_.barLength(bar) - kNear;
    const double last = std::max(0.0, std::ceil(end / step_) - 1);
    return last > 0 && inBar(last) >= end ? last - 1 : last;  // swung onto the next bar line
}

BarGrid::Line BarGrid::before(double beat) const {
    const BarBeat at = map_.barBeat(beat);
    double index = std::floor((at.quarters + kNear) / step_);
    if (inBar(index) > at.quarters + kNear) --index;
    return {at.bar, std::min(index, lastIndex(at.bar))};
}

double BarGrid::lineBefore(double beat) const {
    const Line line = before(beat);
    return map_.beatOfBar(line.bar) + inBar(line.index);
}

double BarGrid::lineAfter(double beat) const {
    const Line line = before(beat);
    if (line.index < lastIndex(line.bar)) return map_.beatOfBar(line.bar) + inBar(line.index + 1);
    return line.bar < std::numeric_limits<int>::max()
               ? map_.beatOfBar(line.bar + 1)
               : map_.beatOfBar(line.bar) + map_.barLength(line.bar);
}

double BarGrid::nearestLine(double beat) const {
    const double before = lineBefore(beat), after = lineAfter(beat);
    return beat - before < after - beat ? before : after;
}

std::int64_t BarGrid::numberBefore(double beat) const {
    const Line line = before(beat);
    const auto& meter = map_.meter();
    std::int64_t number = static_cast<std::int64_t>(line.index);
    for (std::size_t i = 0; i < meter.size(); ++i) {
        const bool last = i + 1 == meter.size() || line.bar < meter[i + 1].bar;
        const std::int64_t end = last ? line.bar : meter[i + 1].bar;
        number += (end - meter[i].bar) * linesIn(meter[i].bar);
        if (last) break;
    }
    return number;
}

double BarGrid::beatOf(std::int64_t number) const {
    const auto& meter = map_.meter();
    std::size_t i = 0;
    for (; i + 1 < meter.size(); ++i) {
        const std::int64_t lines =
            std::int64_t{meter[i + 1].bar - meter[i].bar} * linesIn(meter[i].bar);
        if (number < lines) break;
        number -= lines;
    }
    const std::int64_t each = linesIn(meter[i].bar);
    const std::int64_t bars = (number < 0 ? number - each + 1 : number) / each;
    return map_.beatOfBar(static_cast<int>(meter[i].bar + bars)) +
           inBar(static_cast<double>(number - bars * each));
}

}  // namespace supple::time
