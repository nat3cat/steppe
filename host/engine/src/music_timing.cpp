// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <algorithm>
#include <cmath>
#include "music_publish.h"
#include "supple/model/audio_warp.h"

namespace supple::engine::music_code {

Status rememberTempo(model::MusicRecipe& recipe, const time::TimeMap& map, double origin) {
    recipe.origin = origin;
    const auto& points = map.tempo();
    auto first = std::upper_bound(points.begin(), points.end(), origin,
                                  [](double beat, const auto& p) { return beat < p.beat; });
    if (first != points.begin()) --first;
    if (first->beat > 0) recipe.tempo.push_back({0, first->bpm, false});
    for (auto it = first; it != points.end(); ++it) {
        const bool ramp = it->shape == time::TempoShape::Ramp;
        recipe.tempo.push_back({it->beat, it->bpm, ramp});
        if (recipe.tempo.size() > 4096)
            return Error("music.tempo", "the source crosses too many tempo changes", "/length",
                         "shorten the item to span fewer than 4096 tempo points");
        // A ramp needs its next point, even beyond the item end.
        if (it->beat >= origin + recipe.length || (!ramp && std::next(it) != points.end() &&
                                                   std::next(it)->beat > origin + recipe.length))
            break;
    }
    return {};
}

Status mapSource(Request& work, const model::Item& item, const model::Take& take) {
    const auto& s = work.snapshot;
    const auto span = model::itemSpan(s, item);
    const auto& recipe = *take.music;
    work.recipe.length = recipe.length;
    auto& playback = work.playback.emplace(take);
    const auto& now = *s.timeMap;
    if (take.source->kind == model::Kind::Midi)
        work.position = span.startBeat - take.startOffset / take.playrate;
    else if (take.startOffset == 0 && take.stretchMarkers.empty())
        work.position = span.startBeat;
    else {
        if (recipe.tempo.empty())
            return Error("music.timing", "this take lacks its original tempo map", "/item",
                         "copy its source from music.get to a new item");
        std::vector<time::TempoPoint> points;
        for (const auto& p : recipe.tempo)
            points.push_back(
                {p.beat, p.bpm, p.ramp ? time::TempoShape::Ramp : time::TempoShape::Step});
        auto old = time::TimeMap::create(std::move(points), {{1, 4, 4}});
        if (!old) return old.error();
        // Beat zero of the score may be hidden by a trim. Locate it first,
        // then transfer source coordinates through musical time. The item
        // side of each stretch marker still belongs to the user's edit.
        const double zero = old->secondsAt(recipe.origin);
        const auto beat = [&](double seconds) {
            return old->beatAt(zero + seconds) - recipe.origin;
        };
        work.position = span.startBeat - beat(-model::audioItemAt(take, 0));
        auto remap = [&](double seconds) {
            if (seconds == 0) return 0.;
            const auto mapped =
                now.secondsAt(work.position + beat(seconds)) - now.secondsAt(work.position);
            return std::abs(mapped - seconds) < 1e-10 ? seconds : mapped;
        };
        playback.startOffset = remap(take.startOffset);
        for (auto& m : playback.stretchMarkers) m.sourcePos = remap(m.sourcePos);
        SUPPLE_TRY(model::validateWarpMap(playback, "/item"));
    }
    if (work.position < -1e-8)
        return Error("music.origin", "the full source starts before the project", "/item",
                     "move the item later or use the source from music.get on a new item");
    work.position = std::max(0., work.position);
    return {};
}

}  // namespace supple::engine::music_code
