// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Listening inside one note (ADR-0124). The score remains immutable.
#pragma once
#include <supple/music/music.h>
#include <variant>

namespace supple::music {

// A zero-based index in score().events, or a fresh test key.
using Strike = std::variant<std::size_t, KeyPress>;

struct TraceBin {
    double low, high, value;  // extrema and first sample of the interval
};
struct TraceInput {
    std::string name, id, unit;
    double value = 0;
    std::string rightId;  // other operand of a lifted stereo operation, when different
    std::optional<double> right;
    std::string mute;      // address of this use only, empty if not removable
    bool atStart = false;  // value and right were sampled at the onset, not the cursor
};
struct TraceStage {
    std::string id, op, label, unit;
    int line = 0, uses = 0;
    bool stereo = false, output = false;
    bool sound = false, listen = false, bypass = false;
    bool compact = false;  // include on the short path through the voice
    double peak = 0, rms = 0, mean = 0, value = 0;
    // value and each bin's first sample use the left channel. The extrema,
    // peak, RMS and mean cover both channels. right is the right cursor sample.
    std::optional<double> right;
    std::optional<Turn> turn;  // only on a knob moved for this note
    std::vector<TraceBin> bins;
    std::vector<TraceInput> inputs;
};
struct Trace {
    Event event;
    double sampleRate = 0, seconds = 0, peak = 0, cursor = 0;
    std::vector<TraceStage> stages;  // source order, operands before users
};
struct Comparison {
    audio::AudioData audio;
    double gain = 1;  // linear listening trim already applied
    bool dcRemoved = false;
};
enum class Listen { Tap, Without };

// Trace the first sample at or after the requested time in seconds, measured
// from note-on. Up to 128 optional min/max bins per stage share that axis.
Result<Trace> trace(const Program&, const Strike&, int bins = 0, double seconds = 0,
                    const std::function<bool()>& cancelled = {});
// Listen at one stage, bypass it, or mute one edge into a sum. Addresses
// are opaque. Audio keeps the level, pan and taper of the strike.
Result<Comparison> compare(const Program&, const Strike&, Listen, std::string_view address,
                           const std::function<bool()>& cancelled = {});

}  // namespace supple::music
