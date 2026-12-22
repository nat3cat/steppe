// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// What an instrument's notes and controllers bring besides their pitch
// (script_processor.h): each voice's expressions, per-note modulation and
// random value, and the controllers last received on any channel.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

#include "core/Notes.h"
#include "core/ParamValues.h"

namespace supple::suite {

class NoteValues {
  public:
    static constexpr int kMaxVoices = 64;
    using Expression = NoteExpression::Type;

    // Main thread, once: room for the voices' modulation of each parameter
    // that takes it.
    explicit NoteValues(const ParamTable& table) : table_(table), slot_(table.count(), -1) {
        for (size_t i = 0; i < table.count(); ++i)
            if (table.at(i).is(pflag::kPolyMod)) {
                slot_[i] = static_cast<int>(amounts_.size());
                amounts_.emplace_back();
            }
        rest();
    }

    // A new note on voice v: its expressions neutral, its modulation none,
    // its random value drawn.
    void begin(int v) {
        const auto at = static_cast<size_t>(v);
        expressions_[at] = {1.0, 0.5, 0.0, 0.0, 0.0, 0.0, 0.0};
        for (auto& amounts : amounts_) amounts[at] = 0.0;
        // PCG32's step, as the script's Random takes it.
        random_ = random_ * 6364136223846793005ULL + 1442695040888963407ULL;
        const auto bits = static_cast<uint32_t>(((random_ >> 18u) ^ random_) >> 27u);
        const auto turn = static_cast<uint32_t>(random_ >> 59u);
        const uint32_t word = (bits >> turn) | (bits << ((32u - turn) & 31u));
        drawn_[at] = word / 2147483648.0 - 1.0;
    }
    // As before any note: every voice neutral, the controllers at rest, and the
    // random values from the start.
    void rest() {
        for (int v = 0; v < kMaxVoices; ++v) begin(v);
        controllers_.fill(0.0);
        aftertouch_ = pitchBend_ = 0.0;
        random_ = 0x853c49e6748fea9bULL;
        drawn_.fill(0.0);
    }

    void receive(const MidiMessage& m) {
        if (m.isPitchBend()) pitchBend_ = m.pitchBend();
        if (m.isChannelPressure()) aftertouch_ = m.pressure();
        if (m.isController() && m.controller() >= 0 && m.controller() < 128)
            controllers_[static_cast<size_t>(m.controller())] = m.value() / 127.0;
    }
    void setExpression(int v, Expression type, double value) {
        expressions_[static_cast<size_t>(v)][static_cast<size_t>(type)] = value;
    }
    double expression(int v, int which) const {
        return which >= 0 && which < 7
                   ? expressions_[static_cast<size_t>(v)][static_cast<size_t>(which)]
                   : 0.0;
    }

    // Parameter `param` (its table index) moved for voice v by the host.
    bool modulates(int param) const {
        return param >= 0 && static_cast<size_t>(param) < slot_.size() &&
               slot_[static_cast<size_t>(param)] >= 0;
    }
    void setModulation(int param, int v, double amount) {
        amounts_[static_cast<size_t>(slot_[static_cast<size_t>(param)])][static_cast<size_t>(v)] =
            amount;
    }
    double modulated(int param, int v, double value) const {
        const auto at = static_cast<size_t>(param);
        return modulatedPlain(table_.at(at), value,
                              amounts_[static_cast<size_t>(slot_[at])][static_cast<size_t>(v)]);
    }

    // Source k of script::detail::kInstrumentSources, for voice v, playing
    // `voice` (null: no voice, for whom a note's own sources have nothing).
    template <class Voice>
    double source(int k, const Voice* voice, int v) const {
        switch (k) {
            case 0:  // velocity
                return voice ? voice->velocity : 0.0;
            case 1:  // key
                return voice ? std::clamp((voice->note.key - 60) / 60.0, -1.0, 1.0) : 0.0;
            case 2:  // random
                return voice ? drawn_[static_cast<size_t>(v)] : 0.0;
            case 3:
                return voice ? expression(v, static_cast<int>(Expression::Pressure)) : 0.0;
            case 4:  // slide
                return voice ? expression(v, static_cast<int>(Expression::Brightness)) : 0.0;
            case 5:  // modwheel
                return controllers_[1];
            case 6:  // breath
                return controllers_[2];
            case 7:  // expression
                return controllers_[11];
            case 8:
                return aftertouch_;
            case 9:
                return pitchBend_;
            default:
                return 0.0;
        }
    }

  private:
    const ParamTable& table_;
    // Each voice's note expressions, in CLAP's order.
    std::array<std::array<double, 7>, kMaxVoices> expressions_{};
    // Per modulated parameter (slot_, by table index) each voice's amount.
    std::vector<int> slot_;
    std::vector<std::array<double, kMaxVoices>> amounts_;
    std::array<double, 128> controllers_{};
    double aftertouch_ = 0.0, pitchBend_ = 0.0;
    uint64_t random_ = 0;
    std::array<double, kMaxVoices> drawn_{};
};

}  // namespace supple::suite
