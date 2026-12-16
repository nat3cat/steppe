// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// One movement of the pedal can change a whole passage. Keep a player's
// complete controller lane when rewriting the notes, including a deliberate
// deletion. A single event has no independent duration to merge by itself.
#include "compiler.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace supple::music {

std::string controllerLane(const midi::Control& c) {
    using Kind = midi::ControlKind;
    auto id = "ch" + std::to_string(c.channel + 1) + ":";
    switch (c.kind) {
        case Kind::ProgramChange:
            return id + "program";
        case Kind::ChannelPressure:
            return id + "pressure";
        case Kind::PolyPressure:
            return id + "poly" + std::to_string(c.number);
        case Kind::PitchBend:
            return id + "bend";
        case Kind::CC:
            // Bank select belongs to a program. Pair MSB/LSB values,
            // and keep a parameter number and its data entry together.
            const int cc = c.number >= 32 && c.number <= 63 ? c.number - 32 : c.number;
            if (cc == 0) return id + "program";
            if (cc == 6 || (cc >= 96 && cc <= 101)) return id + "parameters";
            return id + "cc" + std::to_string(cc);
    }
    return {};
}

namespace detail {
namespace {
using Kind = midi::ControlKind;
using Controls = std::vector<midi::Control>;
struct Versions {
    Controls original, played, fresh;
};

Status controllerLanes(Builder& b) {
    auto& score = b.plan.score;
    auto& seq = *score.midi;
    const auto& edits = b.context.edits;
    std::map<std::string, Versions> lanes;
    auto collect = [&](const Controls& points, Controls Versions::* where) {
        for (const auto& point : points) {
            if (point.channel >= 16 || point.number > 127) return false;
            auto id = controllerLane(point);
            if (id.empty()) return false;
            (lanes[std::move(id)].*where).push_back(point);
        }
        return true;
    };
    const auto& fresh = score.edits ? score.edits->generated : seq;
    if (!collect(fresh.controls, &Versions::fresh) ||
        (edits && (!collect(edits->generated.controls, &Versions::original) ||
                   !collect(edits->played.controls, &Versions::played))))
        return Error("music.edits", "invalid MIDI controller lane", "/edits",
                     "choose leave to write a clean take");

    std::set<std::string> reset;
    if (edits) {
        for (const auto& id : edits->codeLanes)
            if (!lanes.contains(id) || !reset.insert(id).second)
                return Error("music.edits", "unknown or repeated MIDI lane " + id, "/code_lanes",
                             "give each lane id from music.check once");
        seq.controls.clear();
    }
    for (const auto& [id, v] : lanes) {
        const bool changed = edits && v.original != v.played;
        const bool played = changed && !reset.contains(id);
        const auto& points = played ? v.played : v.fresh;
        score.midiLanes.push_back({id, points.size(), played, edits && v.original != v.fresh,
                                   changed, v.played.size(), v.fresh.size()});
        if (!edits) continue;
        if (!played && !points.empty() && points.back().tick >= seq.length)
            return Error("music.edits.conflict",
                         "new controller in " + id + " falls outside the played period", "/edits",
                         "move the point earlier or choose leave to use the score's length");
        if (seq.controls.size() + points.size() > 65536)
            return Error("music.edits", "too many control changes for one take", "/edits",
                         "thin the changes or choose leave for a clean take");
        seq.controls.insert(seq.controls.end(), points.begin(), points.end());
    }
    if (edits) {
        seq.canonicalize();
        score.edits->unchanged = seq == edits->played;
    }
    return {};
}
}  // namespace

Status resolveLanes(Builder& b) {
    SUPPLE_TRY(controllerLanes(b));
    auto& score = b.plan.score;
    const auto& seq = *score.midi;
    if (std::none_of(seq.controls.begin(), seq.controls.end(), [](const auto& c) {
            return c.kind == Kind::CC && c.number == 64 && c.value >= 64;
        }))
        return {};

    // The reference sound and the part reader agree on the damper.
    // Keep finger durations on the notes. The longer reference gate is
    // included in both preview work accounting and active-note queries.
    const auto held = rings(seq);
    const auto release = time::samplesAt(b.plan.voices[b.midiVoice].release, score.sampleRate);
    for (std::size_t i = 0; i < score.events.size(); ++i) {
        auto& e = score.events[i];
        const auto index = static_cast<std::size_t>(e.noteIndex);
        if (index >= held.size()) continue;
        const auto& n = seq.notes[index];
        if (held[index] <= n.length) continue;
        e.ring = static_cast<double>(held[index]) / seq.ppq;
        const auto off = b.frame(static_cast<double>(n.start + held[index]) / seq.ppq);
        b.plan.noteOff[i] = off;
        e.end = std::min(score.frames, off + release);
    }
    return {};
}
}  // namespace detail
}  // namespace supple::music
