// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Prints skill/generated/music-signals.md from the operation registry
// (operation.h) and the signal limits in the music headers. Each row's
// signature, graph ports, units, trace name and live support come from the
// table; only the one-line musical note per operation is written here, and a
// switch without a default makes a new operation fail the build until it has
// one.
#include <supple/music/music.h>

#include "component.h"
#include "operation.h"
#include "plan.h"

#include <cstddef>
#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace supple::music;
using namespace supple::music::detail;
using optable::Binding;
using optable::Category;
using optable::Info;
using optable::kInfo;
using optable::Port;

std::string_view note(Op op) {
    switch (op) {
        case Op::Number:
            return "Any plain number used where a signal is expected: constant for the whole note";
        case Op::Stereo:
            return "Two mono signals carried as one pair through math, oscillators, filters, "
                   "envelopes and `sample()`. Split one with `local l, r = channels(sig)`";
        case Op::Balance:
            return "Constant-power balance inside the voice: `-1` left, `0` centre, `1` right. "
                   "Pass a mono position";
        case Op::Time:
            return "Time since the note started";
        case Op::Pitch:
            return "The note's frequency (`440` for `emit()`)";
        case Op::Velocity:
            return "Articulation from 0 to 1, independent of mix gain. Defaults to 1";
        case Op::Offset:
            return "The hit's `offset` option from `play()` or `emit()`. Defaults to 0";
        case Op::ByKey:
            return "The number at the note's nearest MIDI key. Sparse without a fallback. "
                   "Declare outside note loops";
        case Op::OneShot:
            return "A gate of 1 with a 2 ms end fade. Holds the note for at least `0.002..30` s, "
                   "or for the durations of a `by_key` map";
        case Op::Knob:
            return "A playable control between `min` and `max`, saved with the instrument. "
                   "`control()` is the score-time number form";
        case Op::Sample:
            return "The item's recording read at a position. Channel 0 (default) mixes to mono, "
                   "1 is left and 2 is right";
        case Op::Add:
            return "Sum. A trace can mute either side on its own";
        case Op::Sub:
            return "Difference. A trace can mute either side on its own";
        case Op::Mul:
            return "Product: gain, envelopes, ring modulation";
        case Op::Div:
            return "Quotient";
        case Op::Pow:
            return "Power";
        case Op::Neg:
            return "The signal upside down";
        case Op::Abs:
            return "Magnitude: full-wave rectifier";
        case Op::Sin:
            return "Sine of a phase in radians. `sin(tau * travel(pitch))` is a sine at the note";
        case Op::Cos:
            return "Cosine of a phase in radians";
        case Op::Exp:
            return "`e` raised to the signal";
        case Op::Tanh:
            return "Soft saturation into `-1..1`";
        case Op::Min:
            return "The lower of two signals, sample by sample";
        case Op::Max:
            return "The higher of two signals, sample by sample";
        case Op::Sine:
            return "Sine wave, `-1..1`";
        case Op::Saw:
            return "Band-limited rising sawtooth, `-1..1`";
        case Op::Triangle:
            return "Triangle wave, `-1..1`";
        case Op::Square:
            return "Band-limited 50% pulse, `-1..1`";
        case Op::Noise:
            return "Deterministic white noise, `-1..1`, different for each note and node";
        case Op::Drift:
            return "Smooth seeded movement in `-1..1`, about `frequency` new values a second. "
                   "`drift(0)` holds one value for the note";
        case Op::Attack:
            return "Exponential rise `1 - exp(-t / time)`";
        case Op::Decay:
            return "Exponential fall `exp(-t / time)`";
        case Op::Adsr:
            return "Linear ADSR. Times `0..60` s, sustain `0..1`. Extends the note by the release";
        case Op::Lowpass:
            return "One pole. With a Q, a resonant low-pass";
        case Op::Highpass:
            return "One pole. With a Q, a resonant high-pass";
        case Op::Bandpass:
            return "Resonant band-pass. Q defaults to 1";
        case Op::ResonantLowpass:
        case Op::ResonantHighpass:
            return "";  // listed with the function that makes them
        case Op::Resonate:
            return "One vibrating mode. `ring` is its fall time and `strike` the level a key "
                   "starts it at. An excitation such as a recording can keep it ringing";
        case Op::Formant:
            return "One moving band of phase-locked sine harmonics of `frequency`";
        case Op::Travel:
            return "Distance since note-on, from zero, at `rate` units per second (either sign). "
                   "Use it for tape, phase or progress through a gesture";
        case Op::Wrap:
            return "Input in turns. Returns the fractional part in [0, 1). "
                   "`wrap(-.25)` is `.75`";
        case Op::Harmonics:
            return "One oscillator playing a harmonic series. The weights are fixed numbers";
        case Op::Component:
            return "Your own per-sample processor in a small C++ subset";
        case Op::Pressure:
            return "The note's pressure from 0 to 1. Reads 0 in a scheduled audio note";
        case Op::Play:
            return "A computed buffer read at a position. Offline only";
    }
    return "";
}

std::string_view heading(Category c) {
    switch (c) {
        case Category::Constant:
            return "Numbers";
        case Category::Input:
            return "Note inputs";
        case Category::Control:
            return "Controls and key maps";
        case Category::Arithmetic:
            return "Arithmetic";
        case Category::Shaping:
            return "Shaping";
        case Category::Phase:
            return "Phase";
        case Category::Oscillator:
            return "Oscillators";
        case Category::Noise:
            return "Noise and drift";
        case Category::Envelope:
            return "Envelopes";
        case Category::Filter:
            return "Filters";
        case Category::Resonator:
            return "Resonators";
        case Category::Stereo:
            return "Stereo";
        case Category::Recording:
            return "Recordings and buffers";
        case Category::Component:
            return "Components";
    }
    return "";
}

std::string_view unitName(std::string_view unit) {
    if (unit == "Hz") return "Hz";
    if (unit == "s") return "seconds";
    if (unit == "rad") return "radians";
    return unit;
}

std::string port(const Port& p) {
    std::string out = "`" + std::string(p.name) + "`";
    if (!p.unit.empty())
        out += " " + std::string(unitName(p.unit));
    else
        out += p.signal ? " signal" : " amount";
    return out;
}

// A port of the row, or of a variant the same Lua function builds (a filter
// with a Q) when the row itself stops short of it.
Port portAt(const Info& row, int slot) {
    if (slot < row.inputs) return row.port(slot);
    for (const auto& other : kInfo)
        if (other.binding == Binding::Variant && other.lua == row.lua && slot < other.inputs)
            return other.port(slot);
    return {};
}
int variantInputs(const Info& row) {
    int inputs = row.inputs;
    for (const auto& other : kInfo)
        if (other.binding == Binding::Variant && other.lua == row.lua && other.inputs > inputs)
            inputs = other.inputs;
    return inputs;
}

// The Lua form, from the arity hint when it spells the call, otherwise from
// the ports. Optional arguments are bracketed.
std::string signature(const Info& row) {
    const std::string lua(row.lua);
    switch (row.binding) {
        case Binding::Literal:
            return "`0.5`";
        case Binding::Value:
            return "`" + lua + "`";
        case Binding::Operator:
            return row.maxArgs == 2 ? "`a " + lua + " b`" : "`" + lua + "a`";
        default:
            break;
    }
    std::string_view usage = row.usage;
    if (usage.starts_with("use ")) {
        usage.remove_prefix(4);
        if (usage.starts_with(lua + "(") || usage.find(":" + lua + "(") != usage.npos)
            return "`" + std::string(usage.substr(0, usage.find(')') + 1)) + "`";
        if (row.op == Op::Component) return "`" + std::string(usage) + "`, then `f(a [, b, c, d])`";
    }
    std::string out = lua + "(";
    for (int slot = 0; slot < row.maxArgs; ++slot) {
        if (slot >= row.minArgs)
            out += slot ? " [, " : "[";
        else if (slot)
            out += ", ";
        out += portAt(row, slot).name;
    }
    for (int slot = row.minArgs; slot < row.maxArgs; ++slot) out += "]";
    return "`" + out + ")`";
}

// Graph ports a trace and the editor show. Those only a variant has are
// bracketed.
std::string ports(const Info& row) {
    const int inputs = variantInputs(row);
    if (inputs == 0)
        return row.maxArgs ? "none: arguments are fixed when the voice is built" : "none";
    // The declaration names a component's inputs, not the table.
    if (row.op == Op::Component)
        return "1 to " + std::to_string(Component::kMaxInputs) + " declared inputs";
    std::string out;
    for (int slot = 0; slot < inputs; ++slot) {
        if (slot) out += ", ";
        out += slot < row.inputs ? port(row.port(slot)) : "[" + port(portAt(row, slot)) + "]";
    }
    return out;
}

// 800000000 as 800,000,000.
std::string grouped(std::uint64_t n) {
    std::string digits = std::to_string(n), out;
    for (std::size_t i = 0; i < digits.size(); ++i) {
        if (i && (digits.size() - i) % 3 == 0) out += ',';
        out += digits[i];
    }
    return out;
}

std::string shown(const Info& row) {
    std::string out = "`" + std::string(row.trace) + "`";
    if (!row.display.empty()) out += " " + std::string(row.display);
    return out;
}

std::string names(std::span<const Op> ops) {
    std::string out;
    for (Op op : ops) {
        if (!out.empty()) out += ", ";
        out += "`" + std::string(opInfo(op).lua) + "`";
    }
    return out;
}

}  // namespace

int main() {
    std::cout
        << "# Signal reference\n\n"
        << "Generated by `music-signals-ref` from the music operation registry and the "
           "limits in the music headers. Regenerate with `tools/gen/update-generated.sh`. "
           "Score functions (`play`, `chord`, `echo` and the rest), chord and scale names and "
           "the program limits are in the [music code "
           "reference](../guides/music-code-reference.md).\n\n"
        << "Each signal stage has two shapes. The **Lua call** is what you write. The "
           "**graph ports** are the inputs the stage keeps in the voice graph, in the order "
           "`music.trace` lists them and the editor shows them: each one takes a signal or a "
           "number and can move during the note. A Lua argument without a port is read once, "
           "as a fixed number, when the voice is built. The trace column is the `op` a "
           "`music.trace` reports, then the name the editor shows when it differs.\n\n"
        << "Frequencies are in Hz, times and positions in seconds, phases in radians and "
           "amounts are plain numbers. A signal port carries sound. Oscillators run backward "
           "at negative frequencies and clamp to half the sample rate. Filter cutoffs clamp "
           "to `0..sample_rate/2` and Q to `0.1..80`.\n";

    for (int c = 0; c <= static_cast<int>(Category::Component); ++c) {
        const auto category = static_cast<Category>(c);
        std::vector<const Info*> rows;
        for (const auto& row : kInfo)
            if (row.category == category && row.binding != Binding::Variant) rows.push_back(&row);
        if (rows.empty()) continue;
        std::cout << "\n## " << heading(category) << "\n\n"
                  << "| Lua call | Graph ports | Output | Trace | Note |\n|---|---|---|---|---|\n";
        for (const Info* row : rows) {
            std::string output(unitName(row->unit));
            if (output.empty()) output = row->op == Op::Stereo ? "pair" : "signal";
            if (!row->live) output += ", offline only";
            std::cout << "| " << signature(*row) << " | " << ports(*row) << " | " << output << " | "
                      << shown(*row) << " | " << note(row->op) << " |\n";
        }
    }

    std::cout << "\n## Swaps\n\n"
              << "A trace offers each of these in place of the others with the same "
                 "arguments.\n\n"
              << "| Family | Operations |\n|---|---|\n"
              << "| Oscillators | " << names(optable::family(optable::Family::Oscillator)) << " |\n"
              << "| Filters | " << names(optable::family(optable::Family::Filter)) << " |\n"
              << "| Resonant filters (with a Q) | "
              << names(optable::family(optable::Family::ResonantFilter)) << " |\n";

    std::vector<Op> offline;
    for (const auto& row : kInfo)
        if (!row.live) offline.push_back(row.op);
    std::cout << "\n## Limits\n\n"
              << "A playable instrument may cost at most " << kLiveNodeLimit
              << " nodes of work per frame after repeated expressions are shared. Each stage "
                 "costs one, except a `formant` ("
              << optable::kFormantCost
              << "), `harmonics` with `n` weights (`2 + ceil(n/2)`) and a component "
                 "(`1 + ceil((instructions + fields) / 4) + delay lanes`). A stereo stage counts "
                 "both sides. "
              << names(offline) << " cannot run in a playable instrument.\n\n"
              << "| Resource | Limit |\n|---|---|\n"
              << "| Work per playable instrument | " << kLiveNodeLimit << " nodes per frame |\n"
              << "| Signal work per render | " << grouped(kCallBudget.renderWork)
              << " node-samples, " << grouped(kJobBudget.renderWork) << " in a job |\n"
              << "| Harmonic weights | 1 to " << Harmonics::kMax
              << " numbers, or as many sine and cosine pairs |\n"
              << "| Components per program | " << kMaxComponents << " |\n"
              << "| One component | " << Component::kMaxSource << " bytes of text, 1 to "
              << Component::kMaxInputs << " inputs, " << Component::kMaxState << " fields, "
              << Component::kMaxInstructions
              << " instructions (each operator, call and distinct constant), "
              << Component::kMaxDepth << " levels of nesting, names up to " << Component::kMaxName
              << " bytes |\n"
              << "| Distinct buffers played | " << kBufferPlays << " |\n";
    return 0;
}
