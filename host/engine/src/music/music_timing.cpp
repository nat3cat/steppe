// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <algorithm>
#include <cmath>
#include "music/music_mix.h"
#include "playrate/song_clock.h"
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

namespace {
Result<time::TimeMap> recordedTempo(const model::MusicRecipe& recipe) {
    std::vector<time::TempoPoint> points;
    for (const auto& p : recipe.tempo)
        points.push_back({p.beat, p.bpm, p.ramp ? time::TempoShape::Ramp : time::TempoShape::Step});
    return time::TimeMap::create(std::move(points), {{1, 4, 4}});
}

std::int64_t frameAt(const model::AudioWarpMap& warp, double elapsed, double rate, bool loop,
                     std::int64_t frames) {
    auto pos = time::samplesAt(warp.sourceAt(elapsed), rate);
    if (loop && frames > 0) {
        pos %= frames;
        if (pos < 0) pos += frames;
    }
    return pos;
}
}  // namespace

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
        auto old = recordedTempo(recipe);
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

namespace {
// The display clock keeps only the routing through time. In particular
// it doesn't keep the project, rendered audio, source code or compiler.
struct SourceClock {
    std::shared_ptr<const model::SessionTimeMap> map;
    std::shared_ptr<const Mix::Clock> clock;
    double origin, start, length, rate;
    std::int64_t frames;
    bool loop = false;
    model::Take timing;
    std::optional<model::AudioWarpMap> warp;

    SourceClock(const Request& work, const music::Score& score)
        : map(work.snapshot.timeMap),
          origin(work.position),
          start(work.position),
          length(score.midi ? static_cast<double>(score.midi->length) / score.midi->ppq
                            : work.recipe.length),
          rate(score.sampleRate),
          frames(score.frames) {
        if (work.mix) clock = work.mix->clock;
        if (work.lane && work.lane->item)
            loop = work.snapshot.autoItems.find(*work.lane->item)->loop;
        if (!work.item) return;
        const auto& it = *work.snapshot.items.find(*work.item);
        start = model::itemSpan(work.snapshot, it).startBeat;
        loop = it.loop;
        const auto& take = *work.playback;
        const bool midi = score.midi.has_value();
        // putTake starts fresh when the source type changes.
        if ((take.source->kind == model::Kind::Midi) != midi) return;
        timing.startOffset = take.startOffset;
        timing.playrate = take.playrate;
        if (!midi) {
            timing.pitch = take.pitch;
            timing.preservePitch = take.preservePitch;
            timing.pitchMode = take.pitchMode;
            timing.stretchMarkers = take.stretchMarkers;
            warp.emplace(timing, loop && rate > 0 ? static_cast<double>(frames) / rate : 0.);
        }
    }
    SourceClock(const SourceClock&) = delete;
    SourceClock& operator=(const SourceClock&) = delete;

    double beatAt(double beat) const {
        double pos = timing.startOffset + timing.playrate * beat;
        if (loop && length > 0) {
            pos = std::fmod(pos, length);
            if (pos < 0) pos += length;
        }
        return pos;
    }
    std::int64_t audioFrame(double elapsed) const {
        return frameAt(*warp, elapsed, rate, loop, frames);
    }
    double audioBeat(std::int64_t pos) const {
        if (pos < 0 || pos >= frames) return -1;
        return std::max(0., map->beatAt(map->secondsAt(origin) + double(pos) / rate) - origin);
    }
    double cursor(double seconds) const {
        const auto from = map->secondsAt(start);
        const auto elapsed =
            clock ? songSecondsAt(*clock, seconds * rate, from, rate) - from : seconds;
        if (!warp) return beatAt(map->beatAt(from + elapsed) - start);
        return audioBeat(audioFrame(elapsed));
    }
};
}  // namespace

SourceLocation sourceLocation(const Request& work, const music::Score& score, double beat) {
    const SourceClock clock(work, score);
    const auto& map = *clock.map;
    double pos = clock.beatAt(beat);
    if (clock.warp) {
        // Locate the *playing* recording first. The audition clock uses
        // the remapped take, which may run for twice as long after an
        // edit to the tempo. Only then locate this beat in the new score.
        const auto elapsed = map.secondsAt(clock.start + beat) - map.secondsAt(clock.start);
        const auto& take = *work.snapshot.takes.find(*work.previous);
        const auto& recipe = *take.music;
        const auto* media = work.snapshot.media.find(*take.source);
        if (!media || media->sampleRate <= 0 || recipe.tempo.empty()) {
            const auto frame = clock.audioFrame(elapsed);
            return {frame, clock.audioBeat(frame)};
        }
        const model::AudioWarpMap warp(
            take, clock.loop ? static_cast<double>(media->frames) / media->sampleRate : 0);
        const auto frame = frameAt(warp, elapsed, media->sampleRate, clock.loop, media->frames);
        if (frame < 0 || frame >= media->frames) return {-1, -1.};
        auto recorded = recordedTempo(recipe);
        if (!recorded) return {-1, -1.};
        pos = std::max(0., recorded->beatAt(recorded->secondsAt(recipe.origin) +
                                            double(frame) / media->sampleRate) -
                               recipe.origin);
    } else if (pos < 0 || pos >= clock.length)
        return {-1, -1.};
    return {time::samplesAt(map.secondsAt(clock.origin + pos), clock.rate) -
                time::samplesAt(map.secondsAt(clock.origin), clock.rate),
            pos};
}

std::function<double(double)> scoreClock(const Request& work, const music::Score& score,
                                         std::optional<int> event) {
    if (!work.mix) {
        const double offset = event ? score.events[*event - 1].beat : 0.;
        return [map = work.snapshot.timeMap, origin = work.position, offset](double seconds) {
            return std::max(0., map->beatAt(map->secondsAt(origin + offset) + seconds) - origin);
        };
    }
    return [cursor = std::make_shared<const SourceClock>(work, score)](double seconds) {
        return cursor->cursor(seconds);
    };
}
}  // namespace supple::engine::music_code
