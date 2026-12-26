// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <algorithm>
#include <cstddef>
#include <optional>
#include <utility>
#include <vector>

#include "supple/midi/midi.h"

namespace supple::model {

// Notes by the key they are written on, to say which of them a key's pressure belongs to
// (docs/specs/midi.md): the last one begun when it comes, one that begins with it included. Beats
// or ticks are the caller's, a note's index too.
class StruckKeys {
  public:
    // Whether there is a pressure to ask for. Without one no note is kept.
    explicit StruckKeys(const std::vector<midi::Control>& controls)
        : asked_(std::any_of(controls.begin(), controls.end(), [](const auto& c) {
              return c.kind == midi::ControlKind::PolyPressure;
          })) {}
    explicit operator bool() const { return asked_; }

    void add(int channel, int key, double begins, std::size_t note) {
        if (!asked_) return;
        auto& notes = keys_[index(channel, key)];
        notes.insert(std::upper_bound(notes.begin(), notes.end(), begins, before), {begins, note});
    }
    std::optional<std::size_t> at(int channel, int key, double beat) const {
        const auto& notes = keys_[index(channel, key)];
        const auto after = std::upper_bound(notes.begin(), notes.end(), beat + 1e-9, before);
        if (after == notes.begin()) return {};
        return (after - 1)->second;
    }
    // Of a source that repeats: before a key's first note its last one still holds.
    std::optional<std::size_t> around(int channel, int key, double beat) const {
        const auto note = at(channel, key, beat);
        const auto& notes = keys_[index(channel, key)];
        return note || notes.empty() ? note : notes.back().second;
    }

  private:
    using Begun = std::pair<double, std::size_t>;
    static bool before(double beat, const Begun& note) { return beat < note.first; }
    static std::size_t index(int channel, int key) {
        return static_cast<std::size_t>((channel & 15) * 128 + (key & 127));
    }

    bool asked_;
    std::vector<std::vector<Begun>> keys_ = std::vector<std::vector<Begun>>(asked_ ? 16 * 128 : 0);
};

}  // namespace supple::model
