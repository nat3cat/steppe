// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Listening inside one note (ADR-0124). The score remains immutable.
#pragma once
#include <supple/music/music.h>
#include <bitset>
#include <span>
#include <variant>

namespace supple::music {

// A zero-based index in score().events, or a fresh test key.
using Strike = std::variant<std::size_t, KeyPress>;

struct TraceBin {
    double low, high, value;  // extrema and first sample of the interval
};
struct TraceSource {
    std::size_t stage = 0;
    std::bitset<64> knobs;
    enum class Channel { Both, Left, Right };
    Channel channel = Channel::Both;
};
struct TraceInput {
    std::string name, id, unit;
    double value = 0;
    std::string rightId;  // other operand of a lifted stereo operation, when different
    std::optional<double> right;
    std::string mute;      // address of this use only, empty if not removable
    bool atStart = false;  // value and right were sampled at the onset, not the cursor
    // Indices in Trace::stages. Keep both sides even if the display
    // groups them together. They may use different knobs from Score::controls.
    TraceSource source, rightSource;
};
struct Harmonic {
    double sine, cosine;
    bool operator==(const Harmonic&) const = default;
};
// A `component [[...]]` processor as the stage runs it. source is the
// canonical text that defines the instrument: comments are removed, so it
// never carries private notes from the program.
struct TraceComponent {
    std::string name;
    std::vector<std::string> inputs;  // process() parameter names, in order
    int states = 0, instructions = 0, cost = 0;
    std::string source;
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
    // Operations with the same inlets. Only trying one establishes whether
    // the program spells this particular stage in one editable place.
    std::vector<std::string> alternatives = {};
    // Written weights, before pitch-dependent attenuation. Only for harmonics().
    std::vector<Harmonic> harmonics = {};
    // Does the indicated line offer a literal list of this size? Several
    // calls may share the line. A trial still has to establish the edit.
    bool hasWeightList(std::string_view source) const;
    // Only on stages that run a component.
    std::optional<TraceComponent> component = {};
};
struct TraceWindow {
    std::int64_t first, frames;  // zero-based, relative to note-on
};
struct Trace {
    Event event;
    double sampleRate = 0, seconds = 0, peak = 0, cursor = 0;
    std::vector<TraceStage> stages;     // source order, operands before users
    std::optional<TraceWindow> window;  // extent when a window was requested
};
struct Comparison {
    audio::AudioData audio;
    double gain = 1;  // linear listening trim already applied
    bool dcRemoved = false;
};
enum class Listen { Tap, Without };

struct StageEdit {
    SourceLoc at{};
    std::string before, after;
    int events = 0;                        // all written strikes whose voice uses this operation
    std::vector<std::string> instruments;  // includes unused playable keyboards
};
struct StageTrial {
    Program program;
    StageEdit edit;
};

// A single function-name replacement which recompiles to exactly the
// requested change, including for stereo signals. Use the returned program
// for the comparison so the musician hears the actual edit.
Result<StageTrial> tryStage(std::string_view source, const Context&, const Strike&,
                            std::string_view address, std::string_view operation,
                            const std::function<bool()>& cancelled = {});

struct HarmonicLevel {
    int harmonic;  // 1 is the fundamental
    double level;  // linear amplitude, preserving the phase of a nonzero weight
};
Result<StageTrial> tryHarmonics(std::string_view source, const Context&, const Strike&,
                                std::string_view address, std::span<const HarmonicLevel>,
                                const std::function<bool()>& cancelled = {});

// Trace the first sample at or after the requested time in seconds, measured
// from note-on. Up to 128 min/max bins share the note axis or a window
// centred on that sample. Measuring a smaller window still visits every
// sample and keeps the levels, addresses and listening decisions intact.
Result<Trace> trace(const Program&, const Strike&, int bins = 0, double seconds = 0,
                    const std::function<bool()>& cancelled = {}, double windowSeconds = 0);
// Listen at one stage, bypass it, or mute one edge into a sum. Addresses
// are opaque. Audio keeps the level, pan and taper of the strike.
Result<Comparison> compare(const Program&, const Strike&, Listen, std::string_view address,
                           const std::function<bool()>& cancelled = {});

// The name the GUI shows for a TraceStage::op, from the operation table.
// Empty when the operation has none (offset, knob, sin, a component, a
// buffer and any name this library does not know): show the stage label.
std::string_view displayName(std::string_view op);

}  // namespace supple::music
