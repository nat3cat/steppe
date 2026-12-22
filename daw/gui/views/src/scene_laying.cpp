// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/views/scene_laying.h"

#include <algorithm>

namespace supple::views {

int barAtOrAfter(const time::TimeMap& map, double beat) {
    const time::BarBeat at = map.barBeat(std::max(0.0, beat));
    return map.beatOfBar(at.bar) < beat - 1e-9 ? at.bar + 1 : at.bar;
}

int barAfterArrangement(const model::Session& s) {
    double end = 0;
    for (const auto& e : s.items) end = std::max(end, model::itemEndBeat(s, *e.value));
    for (const auto& e : s.regions) {
        const model::Region& rg = *e.value;
        if (!rg.section) continue;
        end = std::max(end,
                       rg.timebase == model::Timebase::Time ? s.timeMap->beatAt(rg.end) : rg.end);
    }
    return barAtOrAfter(*s.timeMap, end);
}

double laidEnd(const model::Session& s, const model::Clip& clip, double start) {
    return clip.kind == model::ClipKind::Midi
               ? start + clip.length
               : s.timeMap->beatAt(s.timeMap->secondsAt(start) + clip.length);
}

std::int64_t sceneBars(const model::Session& s, model::Id scene, int bar) {
    constexpr int kMost = 100000;  // scene.insert's bars
    const double start = s.timeMap->beatOfBar(bar);
    double end = start;
    for (const auto& e : s.clips)
        if (e.value->scene == scene) end = std::max(end, laidEnd(s, *e.value, start));
    return std::clamp(barAtOrAfter(*s.timeMap, end) - bar, 1, kMost);
}

}  // namespace supple::views
