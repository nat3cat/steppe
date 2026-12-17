// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// One description of every signal operation, indexed by Op. Code that names,
// draws, swaps, extracts or prices an operation reads it here instead of
// keeping its own switch. The table is plain constexpr data, so it can also
// generate reference tables and editor completion.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace supple::music::detail {

// Operands precede their users. A voice holds only nodes reachable from its
// output, with local indices. Shared nodes are evaluated once per note.
// The enumerator order is internal: never persist it (instrument.cpp keeps
// stable names for that).
enum class Op {
    Number,
    Stereo,  // pair of mono roots, never a sample-rate operand
    Balance,
    Time,
    Pitch,
    Velocity,
    Offset,
    ByKey,
    OneShot,
    Knob,
    Sample,
    Add,
    Sub,
    Mul,
    Div,
    Pow,
    Neg,
    Abs,
    Sin,
    Cos,
    Exp,
    Tanh,
    Min,
    Max,
    Sine,
    Saw,
    Triangle,
    Square,
    Noise,
    Drift,
    Attack,
    Decay,
    Adsr,
    Lowpass,
    Highpass,
    Bandpass,
    ResonantLowpass,
    ResonantHighpass,
    Resonate,
    Formant,
    Travel,
    Wrap,
    Harmonics,
    Component,  // x indexes Plan::components, y is its extra work per frame
    Pressure,
    Play  // x indexes Plan::buffers, a is the position in seconds
};
inline constexpr std::size_t kOpCount = static_cast<std::size_t>(Op::Play) + 1;

namespace optable {

// How music code reaches the operation.
enum class Binding : std::uint8_t {
    Literal,   // a plain number becomes a node when a signal needs it
    Value,     // a predefined global signal such as pitch
    Function,  // a global function
    Operator,  // a signal metamethod: written with `lua` as its infix
    Method,    // a buffer method, b:play(position)
    Variant,   // chosen by a Function's arguments; shares its Lua name
};

// One heading per reference table.
enum class Category : std::uint8_t {
    Constant,
    Input,
    Control,
    Arithmetic,
    Shaping,
    Phase,
    Oscillator,
    Noise,
    Envelope,
    Filter,
    Resonator,
    Stereo,
    Recording,
    Component,
};

// Properties the trace and the source extractor test. Several can hold.
enum Flag : std::uint16_t {
    kOscillator = 1 << 0,    // a pitched tone at its frequency port
    kGenerator = 1 << 1,     // makes sound with no audio input
    kFilter = 1 << 2,        // signal, cutoff [, Q]
    kSum = 1 << 3,           // either operand can be muted on its own
    kKeepsSilence = 1 << 4,  // silent whenever its first input is silent
    kBypass = 1 << 5,        // listening without it passes its first input
    kControlStage = 1 << 6,  // shown compact in a trace: a control source
};

// Rows are bounded by Node::kInputs. Ports past `inputs` are never wired.
struct Port {
    std::string_view name;
    std::string_view unit;
    bool signal;  // carries sound, as opposed to a frequency, time or amount
};
inline constexpr Port kInput{"input", "", true}, kOther{"other", "", true};

// Swap families: operations a trace offers in place of each other with the
// same arguments. The order is the order offered.
enum class Family : std::uint8_t { None, Oscillator, Filter, ResonantFilter };

// Work charged per frame by workPerFrame(). Dynamic cases read the node.
enum class Cost : std::uint8_t {
    Node,       // one unit
    Formant,    // a bounded bank: kFormantCost units
    Harmonics,  // 2 + (pairs + 1) / 2 units, pairs in Node::y
    Component,  // 1 + Node::y units from componentWork()
};
inline constexpr std::size_t kFormantCost = 16;

struct Info {
    Op op = Op::Number;
    std::string_view lua = {};      // what the author writes; the infix for an Operator
    std::string_view trace = {};    // music.trace "op", also the stage label
    std::string_view display = {};  // the GUI's name, empty to show the stage label
    std::string_view local = {};    // base of the local name in an extracted voice
    Binding binding = Binding::Function;
    Category category = Category::Constant;
    std::uint16_t flags = 0;
    std::int8_t minArgs = 1, maxArgs = 1;  // Lua arguments, after any method receiver
    std::int8_t inputs = 0;                // node operand slots at most
    std::array<Port, 4> ports{};
    std::string_view unit = {};  // of the stage's own output, when it has one
    std::int8_t pitchSlot = -1;  // operand whose peak says whether it is audible
    Family family = Family::None;
    bool live = true;  // can run in a generated live instrument
    Cost cost = Cost::Node;
    std::string_view usage = {};  // hint when the Lua arity is wrong

    constexpr bool is(Flag f) const { return (flags & f) != 0; }
    // Unwired or beyond the table: a plain operand.
    constexpr Port port(int slot) const {
        if (slot >= 0 && slot < inputs) return ports[static_cast<std::size_t>(slot)];
        return slot ? kOther : kInput;
    }
};

namespace table {
using enum Binding;
using enum Category;
inline constexpr Port in = kInput, other = kOther;
inline constexpr Port hz(std::string_view name) { return {name, "Hz", false}; }
inline constexpr Port seconds(std::string_view name) { return {name, "s", false}; }
inline constexpr Port amount(std::string_view name) { return {name, "", false}; }
inline constexpr Port radians(std::string_view name) { return {name, "rad", false}; }
inline constexpr std::array<Port, 4> pair{in, other, {}, {}};
inline constexpr std::array<Port, 4> one(Port p) { return {p, {}, {}, {}}; }
inline constexpr std::array<Port, 4> two(Port p, Port q) { return {p, q, {}, {}}; }
inline constexpr std::array<Port, 4> filterPorts{in, hz("cutoff"), amount("Q"), {}};
inline constexpr std::uint16_t kOsc = kOscillator | kGenerator;
inline constexpr std::uint16_t kFilt = kFilter | kKeepsSilence | kBypass;
inline constexpr std::string_view kOne = "expected one signal or number";
inline constexpr std::string_view kTwo = "expected two signals or numbers";
inline constexpr std::string_view kFilterUse = "use filter(signal, frequency_hz [, Q])";

inline constexpr Info kInfo[] = {
    {.op = Op::Number,
     .trace = "number",
     .display = "Number",
     .local = "value",
     .binding = Literal,
     .category = Constant,
     .minArgs = 0,
     .maxArgs = 0},
    {.op = Op::Stereo,
     .lua = "stereo",
     .trace = "stereo",
     .display = "Stereo",
     .local = "pair",
     .category = Stereo,
     .minArgs = 2,
     .maxArgs = 2,
     .inputs = 2,
     .ports = two({"left", "", true}, {"right", "", true}),
     .usage = "use stereo(left, right)"},
    {.op = Op::Balance,
     .lua = "pan",
     .trace = "pan",
     .display = "Pan",
     .local = "left",
     .category = Stereo,
     .flags = kKeepsSilence,
     .minArgs = 2,
     .maxArgs = 2,
     .inputs = 2,
     .ports = two(in, amount("pan")),
     .usage = "use pan(signal, position)"},
    {.op = Op::Time,
     .lua = "t",
     .trace = "t",
     .display = "Time",
     .local = "t",
     .binding = Value,
     .category = Input,
     .minArgs = 0,
     .maxArgs = 0,
     .unit = "s"},
    {.op = Op::Pitch,
     .lua = "pitch",
     .trace = "pitch",
     .display = "Pitch",
     .local = "pitch",
     .binding = Value,
     .category = Input,
     .flags = kControlStage,
     .minArgs = 0,
     .maxArgs = 0,
     .unit = "Hz"},
    {.op = Op::Velocity,
     .lua = "velocity",
     .trace = "velocity",
     .display = "Velocity",
     .local = "velocity",
     .binding = Value,
     .category = Input,
     .flags = kControlStage,
     .minArgs = 0,
     .maxArgs = 0},
    {.op = Op::Offset,
     .lua = "offset",
     .trace = "offset",
     .local = "offset",
     .binding = Value,
     .category = Input,
     .flags = kControlStage,
     .minArgs = 0,
     .maxArgs = 0,
     .unit = "s"},
    {.op = Op::ByKey,
     .lua = "by_key",
     .trace = "by_key",
     .display = "Key map",
     .local = "keys",
     .category = Control,
     .maxArgs = 2,
     .usage = "use by_key({C2=0, [38]=0.25} [, fallback])"},
    // The operand, when wired, is a by_key map of durations.
    {.op = Op::OneShot,
     .lua = "oneshot",
     .trace = "oneshot",
     .display = "One-shot",
     .local = "ring",
     .category = Control,
     .flags = kControlStage,
     .inputs = 1,
     .ports = one(seconds("time")),
     .usage = "use oneshot(seconds)"},
    {.op = Op::Knob,
     .lua = "knob",
     .trace = "knob",
     .local = "dial",
     .category = Control,
     .flags = kControlStage,
     .minArgs = 4,
     .maxArgs = 4,
     .usage = "use knob(name, initial, min, max) or control(name, initial, min, max)"},
    {.op = Op::Sample,
     .lua = "sample",
     .trace = "sample",
     .display = "Recording",
     .local = "recording",
     .category = Recording,
     .flags = kGenerator,
     .maxArgs = 2,
     .inputs = 1,
     .ports = one(seconds("position")),
     .usage = "use sample(seconds [, channel])"},
    {.op = Op::Add,
     .lua = "+",
     .trace = "add",
     .display = "Sum",
     .local = "signal",
     .binding = Operator,
     .category = Arithmetic,
     .flags = kSum,
     .minArgs = 2,
     .maxArgs = 2,
     .inputs = 2,
     .ports = pair,
     .usage = kTwo},
    {.op = Op::Sub,
     .lua = "-",
     .trace = "sub",
     .display = "Difference",
     .local = "signal",
     .binding = Operator,
     .category = Arithmetic,
     .flags = kSum,
     .minArgs = 2,
     .maxArgs = 2,
     .inputs = 2,
     .ports = pair,
     .usage = kTwo},
    {.op = Op::Mul,
     .lua = "*",
     .trace = "mul",
     .display = "Multiply",
     .local = "signal",
     .binding = Operator,
     .category = Arithmetic,
     .minArgs = 2,
     .maxArgs = 2,
     .inputs = 2,
     .ports = pair,
     .usage = kTwo},
    {.op = Op::Div,
     .lua = "/",
     .trace = "div",
     .display = "Divide",
     .local = "signal",
     .binding = Operator,
     .category = Arithmetic,
     .minArgs = 2,
     .maxArgs = 2,
     .inputs = 2,
     .ports = two(in, amount("divisor")),
     .usage = kTwo},
    {.op = Op::Pow,
     .lua = "^",
     .trace = "pow",
     .display = "Power",
     .local = "signal",
     .binding = Operator,
     .category = Arithmetic,
     .minArgs = 2,
     .maxArgs = 2,
     .inputs = 2,
     .ports = two(in, amount("exponent")),
     .usage = kTwo},
    // Lua passes a second, dummy operand to unary metamethods.
    {.op = Op::Neg,
     .lua = "-",
     .trace = "neg",
     .display = "Negate",
     .local = "signal",
     .binding = Operator,
     .category = Arithmetic,
     .flags = kKeepsSilence,
     .inputs = 1,
     .ports = one(in)},
    {.op = Op::Abs,
     .lua = "abs",
     .trace = "abs",
     .display = "Magnitude",
     .local = "signal",
     .category = Shaping,
     .flags = kKeepsSilence,
     .inputs = 1,
     .ports = one(in),
     .usage = kOne},
    {.op = Op::Sin,
     .lua = "sin",
     .trace = "sin",
     .local = "signal",
     .category = Shaping,
     .flags = kGenerator,
     .inputs = 1,
     .ports = one(radians("phase")),
     .usage = kOne},
    {.op = Op::Cos,
     .lua = "cos",
     .trace = "cos",
     .local = "signal",
     .category = Shaping,
     .flags = kGenerator,
     .inputs = 1,
     .ports = one(radians("phase")),
     .usage = kOne},
    {.op = Op::Exp,
     .lua = "exp",
     .trace = "exp",
     .local = "signal",
     .category = Shaping,
     .inputs = 1,
     .ports = one(in),
     .usage = kOne},
    {.op = Op::Tanh,
     .lua = "tanh",
     .trace = "tanh",
     .display = "Saturation",
     .local = "signal",
     .category = Shaping,
     .flags = kKeepsSilence | kBypass,
     .inputs = 1,
     .ports = one(in),
     .usage = kOne},
    {.op = Op::Min,
     .lua = "min",
     .trace = "min",
     .local = "signal",
     .category = Shaping,
     .minArgs = 2,
     .maxArgs = 2,
     .inputs = 2,
     .ports = pair,
     .usage = kTwo},
    {.op = Op::Max,
     .lua = "max",
     .trace = "max",
     .local = "signal",
     .category = Shaping,
     .minArgs = 2,
     .maxArgs = 2,
     .inputs = 2,
     .ports = pair,
     .usage = kTwo},
    {.op = Op::Sine,
     .lua = "sine",
     .trace = "sine",
     .display = "Sine",
     .local = "tone",
     .category = Oscillator,
     .flags = kOsc,
     .inputs = 1,
     .ports = one(hz("frequency")),
     .pitchSlot = 0,
     .family = Family::Oscillator,
     .usage = kOne},
    {.op = Op::Saw,
     .lua = "saw",
     .trace = "saw",
     .display = "Saw",
     .local = "tone",
     .category = Oscillator,
     .flags = kOsc,
     .inputs = 1,
     .ports = one(hz("frequency")),
     .pitchSlot = 0,
     .family = Family::Oscillator,
     .usage = kOne},
    {.op = Op::Triangle,
     .lua = "triangle",
     .trace = "triangle",
     .display = "Triangle",
     .local = "tone",
     .category = Oscillator,
     .flags = kOsc,
     .inputs = 1,
     .ports = one(hz("frequency")),
     .pitchSlot = 0,
     .family = Family::Oscillator,
     .usage = kOne},
    {.op = Op::Square,
     .lua = "square",
     .trace = "square",
     .display = "Square",
     .local = "tone",
     .category = Oscillator,
     .flags = kOsc,
     .inputs = 1,
     .ports = one(hz("frequency")),
     .pitchSlot = 0,
     .family = Family::Oscillator,
     .usage = kOne},
    {.op = Op::Noise,
     .lua = "noise",
     .trace = "noise",
     .display = "Noise",
     .local = "air",
     .category = Noise,
     .flags = kGenerator,
     .minArgs = 0,
     .maxArgs = 0,
     .usage = "use noise()"},
    {.op = Op::Drift,
     .lua = "drift",
     .trace = "drift",
     .display = "Drift",
     .local = "motion",
     .category = Noise,
     .inputs = 1,
     .ports = one(hz("frequency")),
     .usage = kOne},
    {.op = Op::Attack,
     .lua = "attack",
     .trace = "attack",
     .display = "Attack",
     .local = "rise",
     .category = Envelope,
     .flags = kControlStage,
     .inputs = 1,
     .ports = one(seconds("time")),
     .usage = kOne},
    {.op = Op::Decay,
     .lua = "decay",
     .trace = "decay",
     .display = "Decay",
     .local = "fall",
     .category = Envelope,
     .flags = kControlStage,
     .inputs = 1,
     .ports = one(seconds("time")),
     .usage = kOne},
    {.op = Op::Adsr,
     .lua = "adsr",
     .trace = "adsr",
     .display = "ADSR",
     .local = "env",
     .category = Envelope,
     .flags = kControlStage,
     .minArgs = 4,
     .maxArgs = 4,
     .usage = "use adsr(attack_seconds, decay_seconds, sustain_level, release_seconds)"},
    // With a Q, lowpass and highpass make their resonant variants.
    {.op = Op::Lowpass,
     .lua = "lowpass",
     .trace = "lowpass",
     .display = "Low-pass",
     .local = "filtered",
     .category = Filter,
     .flags = kFilt,
     .minArgs = 2,
     .maxArgs = 3,
     .inputs = 2,
     .ports = filterPorts,
     .family = Family::Filter,
     .usage = kFilterUse},
    {.op = Op::Highpass,
     .lua = "highpass",
     .trace = "highpass",
     .display = "High-pass",
     .local = "filtered",
     .category = Filter,
     .flags = kFilt,
     .minArgs = 2,
     .maxArgs = 3,
     .inputs = 2,
     .ports = filterPorts,
     .family = Family::Filter,
     .usage = kFilterUse},
    // Without a Q, a bandpass supplies Q=1 and sets Node::implicitQ.
    {.op = Op::Bandpass,
     .lua = "bandpass",
     .trace = "bandpass",
     .display = "Band-pass",
     .local = "filtered",
     .category = Filter,
     .flags = kFilt,
     .minArgs = 2,
     .maxArgs = 3,
     .inputs = 3,
     .ports = filterPorts,
     .family = Family::ResonantFilter,
     .usage = kFilterUse},
    {.op = Op::ResonantLowpass,
     .lua = "lowpass",
     .trace = "lowpass",
     .display = "Low-pass",
     .local = "filtered",
     .binding = Variant,
     .category = Filter,
     .flags = kFilt,
     .minArgs = 3,
     .maxArgs = 3,
     .inputs = 3,
     .ports = filterPorts,
     .family = Family::ResonantFilter,
     .usage = kFilterUse},
    {.op = Op::ResonantHighpass,
     .lua = "highpass",
     .trace = "highpass",
     .display = "High-pass",
     .local = "filtered",
     .binding = Variant,
     .category = Filter,
     .flags = kFilt,
     .minArgs = 3,
     .maxArgs = 3,
     .inputs = 3,
     .ports = filterPorts,
     .family = Family::ResonantFilter,
     .usage = kFilterUse},
    {.op = Op::Resonate,
     .lua = "resonate",
     .trace = "resonate",
     .display = "Resonator",
     .local = "mode",
     .category = Resonator,
     .flags = kGenerator,
     .minArgs = 3,
     .maxArgs = 4,
     .inputs = 4,
     .ports = {{{"excitation", "", true}, hz("frequency"), seconds("ring"), amount("strike")}},
     .pitchSlot = 1,
     .usage = "use resonate(excitation, frequency_hz, ring_seconds [, strike])"},
    // A band of upper partials is judged by its energy, not its fundamental.
    {.op = Op::Formant,
     .lua = "formant",
     .trace = "formant",
     .display = "Formant",
     .local = "tone",
     .category = Oscillator,
     .flags = kOsc,
     .minArgs = 3,
     .maxArgs = 3,
     .inputs = 3,
     .ports = {{hz("frequency"), hz("centre"), hz("width"), {}}},
     .cost = Cost::Formant,
     .usage = "use formant(frequency_hz, centre_hz, width_hz)"},
    {.op = Op::Travel,
     .lua = "travel",
     .trace = "travel",
     .display = "Travel",
     .local = "distance",
     .category = Phase,
     .inputs = 1,
     .ports = one(amount("rate")),
     .usage = kOne},
    {.op = Op::Wrap,
     .lua = "wrap",
     .trace = "wrap",
     .display = "Wrap",
     .local = "position",
     .category = Phase,
     .flags = kKeepsSilence,
     .inputs = 1,
     .ports = one(in),
     .usage = kOne},
    {.op = Op::Harmonics,
     .lua = "harmonics",
     .trace = "harmonics",
     .display = "Harmonics",
     .local = "tone",
     .category = Oscillator,
     .flags = kOsc,
     .minArgs = 2,
     .maxArgs = 2,
     .inputs = 1,
     .ports = one(hz("frequency")),
     .cost = Cost::Harmonics,
     .usage = "use harmonics(frequency_hz, weights)"},
    // A component's input names and count come from its declaration.
    {.op = Op::Component,
     .lua = "component",
     .trace = "component",
     .local = "processed",
     .category = Category::Component,
     .flags = kGenerator,
     .maxArgs = 4,
     .inputs = 4,
     .ports = {{in, other, other, other}},
     .cost = Cost::Component,
     .usage = "use local f = component [[struct Name : Processor { ... };]]"},
    {.op = Op::Pressure,
     .lua = "pressure",
     .trace = "pressure",
     .display = "Pressure",
     .local = "pressure",
     .binding = Value,
     .category = Input,
     .flags = kControlStage,
     .minArgs = 0,
     .maxArgs = 0},
    {.op = Op::Play,
     .lua = "play",
     .trace = "buffer",
     .local = "buffer",
     .binding = Method,
     .category = Recording,
     .flags = kGenerator,
     .inputs = 1,
     .ports = one(seconds("position")),
     .live = false,
     .usage = "use b:play(position_seconds), e.g. ir:play(t)"},
};

inline constexpr Op kOscillators[] = {Op::Sine, Op::Triangle, Op::Saw, Op::Square};
inline constexpr Op kFilters[] = {Op::Lowpass, Op::Highpass};
inline constexpr Op kResonantFilters[] = {Op::ResonantLowpass, Op::Bandpass, Op::ResonantHighpass};
}  // namespace table

inline constexpr std::span<const Info, kOpCount> kInfo{table::kInfo};

constexpr bool ordered() {
    for (std::size_t i = 0; i < kOpCount; ++i)
        if (static_cast<std::size_t>(kInfo[i].op) != i) return false;
    return true;
}
static_assert(std::size(table::kInfo) == kOpCount, "one row per Op");
static_assert(ordered(), "rows in Op order");

constexpr std::span<const Op> family(Family f) {
    switch (f) {
        case Family::Oscillator:
            return table::kOscillators;
        case Family::Filter:
            return table::kFilters;
        case Family::ResonantFilter:
            return table::kResonantFilters;
        case Family::None:
            break;
    }
    return {};
}
constexpr bool consistent() {
    for (const auto& row : kInfo) {
        if (row.inputs < 0 || row.inputs > 4 || row.minArgs > row.maxArgs) return false;
        if (row.trace.empty() || row.local.empty()) return false;
        if ((row.binding == Binding::Literal) != row.lua.empty()) return false;
        for (int slot = 0; slot < row.inputs; ++slot)
            if (row.ports[static_cast<std::size_t>(slot)].name.empty()) return false;
        if (row.pitchSlot >= row.inputs) return false;
        bool listed = row.family == Family::None;
        for (Op member : family(row.family)) listed = listed || member == row.op;
        if (!listed) return false;
    }
    return true;
}
static_assert(consistent(), "operation rows are well formed");

}  // namespace optable

constexpr const optable::Info& opInfo(Op o) { return optable::kInfo[static_cast<std::size_t>(o)]; }

}  // namespace supple::music::detail
