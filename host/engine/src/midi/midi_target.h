// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The MIDI take a note command works on, and its beats.
#pragma once

#include <cmath>
#include <cstdint>
#include <string>

#include "supple/base/result.h"
#include "supple/model/session.h"

namespace supple::engine::detail {

// Beats from the start of an item (or a clip) to the ticks of its source.
struct MidiFrame {
    double ppq = 960, offset = 0, rate = 1, itemPosition = 0;
    // What a looped item's roll adds to an item beat of this frame: the whole passes the
    // take's start offset skips, in item beats, so a note's place in the roll (the wrapped
    // frame the roll draws it in) is itemPosition + beatOf + shift. A note written before the
    // wrapped offset is drawn before the item's start there, and first plays a pass later. Of an
    // item that begins before its source the first whole pass is shown. 0 when the item does not
    // loop, and for a clip.
    double shift = 0;
    bool clip = false;  // a launcher clip's take has no place in time

    double beatOf(std::int64_t tick) const {
        return (static_cast<double>(tick) / ppq - offset) / rate;
    }
    double ticksIn(double beats) const { return beats * rate * ppq; }
    double tickAt(double beat) const { return (beat * rate + offset) * ppq; }
};

struct MidiTarget {
    model::Id item, take, source;
    const model::MidiSource* midi = nullptr;
    MidiFrame frame;
};

// The active take of an item or a clip. The session outlives the target.
Result<MidiTarget> midiTarget(const model::Session& s, const std::string& owner);

// Whether `owner` is an item whose active take follows the project's key or chords.
bool followingTake(const model::Session& s, model::Id owner);

// Beat values in query results: rounded to 1e-9 beats, so floating noise
// (0.30000000000000004) does not show while every tick stays exact: a tick
// is at least 3e-7 beats (ppq <= 32767, playrate <= 100), so rounding moves a
// value by under 0.002 of a tick and a value read back lands on the same tick.
inline double roundBeats(double v) { return std::round(v * 1e9) / 1e9; }

}  // namespace supple::engine::detail
