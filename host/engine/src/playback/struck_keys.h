// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <algorithm>
#include <cstddef>
#include <optional>
#include <utility>
#include <vector>

#include "supple/midi/midi.h"

namespace supple::engine::detail {

// The compiled onsets of one item or clip by the key they are written on: which of them a key's
// pressure belongs to. That is the last one begun when it comes, one that begins with it included.
class StruckKeys {
  public:
    // Only for notes that a pressure can be asked for.
    explicit StruckKeys(const midi::Sequence& notes)
        : asked_(std::any_of(notes.controls.begin(), notes.controls.end(), [](const auto& c) {
              return c.kind == midi::ControlKind::PolyPressure;
          })) {}

    void add(int channel, int key, double begins, std::size_t event) {
        if (!asked_) return;
        auto& onsets = keys_[index(channel, key)];
        onsets.insert(std::upper_bound(onsets.begin(), onsets.end(), begins, before),
                      {begins, event});
    }
    std::optional<std::size_t> at(int channel, int key, double beat) const {
        const auto& onsets = keys_[index(channel, key)];
        const auto after = std::upper_bound(onsets.begin(), onsets.end(), beat + 1e-9, before);
        if (after == onsets.begin()) return {};
        return (after - 1)->second;
    }

  private:
    using Onset = std::pair<double, std::size_t>;
    static bool before(double beat, const Onset& onset) { return beat < onset.first; }
    static std::size_t index(int channel, int key) {
        return static_cast<std::size_t>((channel & 15) * 128 + (key & 127));
    }

    bool asked_;
    std::vector<std::vector<Onset>> keys_ = std::vector<std::vector<Onset>>(asked_ ? 16 * 128 : 0);
};

}  // namespace supple::engine::detail
