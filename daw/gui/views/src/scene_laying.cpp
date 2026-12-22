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

std::int64_t sceneBars(const model::Session& s, model::Id scene, int bar) {
    constexpr std::int64_t kMost = 100000;  // scene.insert's bars
    const time::TimeMap& map = *s.timeMap;
    const double start = map.beatOfBar(bar);
    double end = start;
    for (const auto& e : s.clips) {
        const model::Clip& clip = *e.value;
        if (clip.scene != scene) continue;
        // A MIDI clip's length is in beats, an audio clip's in seconds.
        end = std::max(end, clip.kind == model::ClipKind::Midi
                                ? start + clip.length
                                : map.beatAt(map.secondsAt(start) + clip.length));
    }
    std::int64_t bars = 1;
    while (bars < kMost && map.beatOfBar(bar + static_cast<int>(bars)) < end - 1e-9) ++bars;
    return bars;
}

}  // namespace supple::views
