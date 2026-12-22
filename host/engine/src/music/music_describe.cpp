// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "music/music_describe.h"

#include "music/music_automation.h"
#include "music/music_trace.h"

namespace supple::engine::music_code {
namespace {
// Computed buffers (ADR-0150), only for a score that made any. Every field
// depends only on the source, seed and input: peak live bytes and forced
// collections follow the Lua collector, whose timing can vary with the
// per-state string hash seed, so they stay out of answers that agents diff.
music_results::Buffers describeBuffers(const music::Score& score) {
    const auto& stats = score.bufferStats;
    music_results::Buffers out;
    for (const auto& use : score.buffers) {
        const double seconds =
            use.sampleRate > 0 ? static_cast<double>(use.frames) / use.sampleRate : 0.;
        out.played.push_back({use.line, use.frames, music_results::reading(use.sampleRate),
                              music_results::reading(seconds), music_results::reading(use.peak),
                              music_results::reading(use.rms)});
    }
    out.created = static_cast<std::int64_t>(stats.created);
    out.work = static_cast<std::int64_t>(stats.work);
    out.workLimit = static_cast<std::int64_t>(music::kJobBudget.bufferWork);
    out.memoryLimit = static_cast<std::int64_t>(music::kJobBudget.bufferBytes);
    out.playLimit = static_cast<std::int64_t>(music::kBufferPlays);
    out.offlineOnly = !score.buffers.empty();
    if (!score.buffers.empty())
        out.live = "music.instrument refuses a voice that plays a buffer; other voices can go live";
    return out;
}
}  // namespace

music_results::Turns describeTurns(const music::Score& score,
                                   const std::vector<music::Turn>& turns) {
    music_results::Turns out;
    for (const auto& t : turns) out[score.controls[t.control].name] = describeTurn(t);
    return out;
}

music_results::Event describeEvent(const music::Score& score, size_t index) {
    const auto& e = score.events[index];
    music_results::Event out;
    out.event = static_cast<std::int64_t>(index + 1);
    out.line = e.line;
    out.beat = e.beat;
    out.length = e.duration;
    out.pitch = e.pitch;
    out.cents = e.cents;
    out.offset = e.offset;
    out.send = e.send;
    out.gain = e.gain;
    out.pan = e.pan;
    out.velocity = e.velocity;
    out.instrument = e.instrument;
    out.startFrame = e.start;
    out.endFrame = e.end;
    if (e.column) out.column = e.column;
    if (!e.word.empty()) out.word = e.word;
    if (!e.turns.empty()) out.turn = describeTurns(score, e.turns);
    if (e.ring > 0) out.ring = e.ring;
    if (e.channel) out.channel = e.channel;
    if (e.noteIndex >= 0) out.noteIndex = e.noteIndex;
    if (e.releaseVelocity) out.releaseVelocity = e.releaseVelocity;
    if (e.byHand) out.byHand = true;
    return out;
}

music_results::Keyboard describeKeyboard(const music::Keyboard& keys) {
    music_results::Keyboard out{
        keys.gain, keys.voices, std::string(keys.response()), keys.articulation, {}};
    if (keys.pressure) out.pressure = true;
    return out;
}

template <class Report>
Status describe(Report& out, const Request& work, const music::Score& score,
                std::optional<double> at, bool outline) {
    out.kind = score.midi ? "midi" : "audio";
    out.position = work.position;
    out.length = work.recipe.length;
    out.seed = work.recipe.seed;
    out.sampleRate = score.sampleRate;
    out.frames = score.frames;
    out.seconds = static_cast<double>(score.frames) / score.sampleRate;
    out.events = static_cast<std::int64_t>(score.events.size());
    for (const auto& c : score.controls)
        out.controls.push_back({c.name, c.minimum, c.maximum, c.initial, c.value, c.signal});
    out.instruments = score.instruments;
    if (!work.libraryHash.empty()) out.libraryHash = work.libraryHash;
    if (!work.recipeHash.empty()) out.recipeHash = work.recipeHash;
    if (work.item) {
        const auto& it = *work.snapshot.items.find(*work.item);
        out.itemPosition = model::itemSpan(work.snapshot, it).startBeat;
        out.itemLength = model::itemLengthBeats(work.snapshot, it);
    }
    if (work.recipe.input) {
        const auto& range = *work.recipe.input;
        const auto& media =
            work.inputMedia ? *work.snapshot.media.find(*work.inputMedia) : work.recording->media;
        auto input = music_results::inputSchema().decode(describeInput(work.snapshot, range));
        if (!input) return input.error();
        input->sampleRate = media.sampleRate;
        input->channels = media.channels;
        input->seconds = range.frames / media.sampleRate;
        if (!work.sampleInput.empty()) input->selector = work.sampleInput;
        if (range.firstFrame + range.frames > media.frames) input->wrap = true;
        if (score.hitCount) input->hits = *score.hitCount;
        out.input = std::move(*input);
    }
    if (!score.buffers.empty() || score.bufferStats.created || score.bufferStats.work)
        out.buffers = describeBuffers(score);
    if (work.lane) {
        auto lane = json::Value::object();
        describeCurve(lane, work, score, at, outline);
        return music_results::readDrawing(lane, out);
    }
    if constexpr (std::is_same_v<Report, music_results::Check>) {
        if (outline) {
            auto& list = out.outline.emplace();
            for (size_t i = 0; i < score.events.size() && i < 1024; ++i)
                list.push_back(describeEvent(score, i));
            if (score.midi) {
                auto& points = out.midiOutline.emplace();
                for (const auto& c : score.midi->controls) {
                    if (points.size() >= 1024) break;
                    points.push_back({music::controllerLane(c),
                                      static_cast<double>(c.tick) / score.midi->ppq, c.channel + 1,
                                      music::controlKindName(c.kind), static_cast<int>(c.number),
                                      c.value});
                }
            }
        }
        if (at) {
            const auto [frame, beat] = sourceLocation(work, score, *at);
            out.sourceBeat = beat;
            out.sourceFrame = frame;
            auto& active = out.active.emplace();
            int count = 0;
            for (size_t i = 0; i < score.events.size(); ++i) {
                const auto& e = score.events[i];
                if (frame < e.start || frame >= e.end) continue;
                if (++count > 64) continue;
                active.push_back(describeEvent(score, i));
            }
            out.activeCount = count;
        }
    }
    return {};
}

template <class Report>
void describeKey(Report& report, const music::Score& score, const music::KeyPress& key) {
    report.kind = "audio";
    report.key = key.key;
    report.hold = key.hold;
    report.velocity = key.velocity;
    const auto& name = key.instrument.empty() ? score.instruments.front() : key.instrument;
    report.instrument = name;
    const auto& keys = score.keyboards.at(name);
    report.keyboard = describeKeyboard(keys);
    if (keys.pressure) report.pressure = key.pressure;
    if (!key.word.empty()) {
        report.word = key.word;
        report.turn = describeTurns(score, score.instrumentWords.at(name).at(key.word));
    }
}

template Status describe(music_results::Check&, const Request&, const music::Score&,
                         std::optional<double>, bool);
template Status describe(music_results::Preview&, const Request&, const music::Score&,
                         std::optional<double>, bool);
template void describeKey(music_results::Preview&, const music::Score&, const music::KeyPress&);
template void describeKey(music_results::Trace&, const music::Score&, const music::KeyPress&);
}  // namespace supple::engine::music_code
