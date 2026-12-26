// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: the controllers a strip's player and the song share. Not a public
// interface.
#pragma once

#include <array>
#include <bit>
#include <cstdint>
#include <utility>

#include "supple/base/rt.h"

namespace supple::engine::detail {

// A strip someone plays isn't reset when the song stops or jumps (realtime.md),
// so a pedal the song left down would hold the player's notes for good. What
// the song moved therefore goes back to where the player has it, or to rest:
// the controllers for which MIDI names a rest (those a reset of all controllers
// returns), with pressure and pitch bend. A volume or a sound stays.
class PlayerControls {
  public:
    static constexpr std::size_t kCount = 11;

    // `omni`: for a rack's Notes module, which hears a controller alike on every
    // channel and doesn't reset them.
    explicit PlayerControls(bool omni = false) : omni_(omni) {
        for (auto& channel : player_) channel = kRest;
    }

    void played(const std::uint8_t (&midi)[3]) SUPPLE_RT {
        const auto channel = channelOf(midi);
        if (resetsAll(midi)) {
            player_[channel] = kRest;
            moved_[channel] = 0;
        } else if (const int k = index(midi); k >= 0) {
            player_[channel][std::size_t(k)] = {midi[1], midi[2]};
            moved_[channel] = static_cast<std::uint16_t>(moved_[channel] & ~(1u << k));
        }
    }
    void sung(const std::uint8_t (&midi)[3]) SUPPLE_RT {
        const auto channel = channelOf(midi);
        if (resetsAll(midi))
            moved_[channel] = (1u << kCount) - 1;
        else if (const int k = index(midi); k >= 0)
            mark(channel, std::size_t(k));
    }

    // Whether the player's device is heard. Nobody hears of a pedal that comes up
    // while it isn't, so what the player had down then goes to rest at the next cut.
    void hear(bool device) SUPPLE_RT {
        if (std::exchange(device_, device) == device || device) return;
        for (std::size_t c = 0; c < player_.size(); ++c) {
            for (std::size_t k = 0; k < kCount; ++k)
                if (player_[c][k] != kRest[k]) mark(c, k);
            player_[c] = kRest;
        }
    }

    // Each that the song moved, as the message that puts it back.
    template <class F>
    void putBack(F&& send) SUPPLE_RT {
        for (std::size_t c = 0; c < moved_.size(); ++c)
            for (; moved_[c] != 0;
                 moved_[c] = static_cast<std::uint16_t>(moved_[c] & (moved_[c] - 1))) {
                const auto k = std::size_t(std::countr_zero(moved_[c]));
                const auto status = k == kPressure ? 0xd0u : k == kBend ? 0xe0u : 0xb0u;
                send(static_cast<std::uint8_t>(status | c), player_[c][k][0], player_[c][k][1]);
            }
    }
    // `midi`, with the value the player has it at.
    void hold(std::uint8_t (&midi)[3]) const SUPPLE_RT {
        if (const int k = index(midi); k >= 0) {
            const Value& value = player_[channelOf(midi)][std::size_t(k)];
            midi[1] = value[0];
            midi[2] = value[1];
        }
    }
    // The strip's plug-ins were reset, and what the song moved with them.
    void forget() SUPPLE_RT { moved_.fill(0); }

    // Whether MIDI names a rest for what `midi` moves, and whether it leaves it there.
    static bool hasRest(const std::uint8_t (&midi)[3]) SUPPLE_RT { return index(midi) >= 0; }
    static bool atRest(const std::uint8_t (&midi)[3]) SUPPLE_RT {
        const int k = index(midi);
        return k >= 0 && kRest[std::size_t(k)] == Value{midi[1], midi[2]};
    }
    static void toRest(std::uint8_t (&midi)[3]) SUPPLE_RT {
        if (const int k = index(midi); k >= 0) {
            midi[1] = kRest[std::size_t(k)][0];
            midi[2] = kRest[std::size_t(k)][1];
        }
    }

  private:
    using Value = std::array<std::uint8_t, 2>;  // the message's data bytes
    static constexpr std::size_t kPressure = 9, kBend = 10;
    // Modulation, breath, expression, the pedals from sustain to hold 2.
    static constexpr std::array<Value, kCount> kRest{{{1, 0},
                                                      {2, 0},
                                                      {11, 127},
                                                      {64, 0},
                                                      {65, 0},
                                                      {66, 0},
                                                      {67, 0},
                                                      {68, 0},
                                                      {69, 0},
                                                      {0, 0},
                                                      {0, 64}}};

    void mark(std::size_t channel, std::size_t k) SUPPLE_RT {
        moved_[channel] = static_cast<std::uint16_t>(moved_[channel] | (1u << k));
    }
    std::size_t channelOf(const std::uint8_t (&midi)[3]) const SUPPLE_RT {
        return omni_ ? 0 : std::size_t(midi[0] & 15);
    }
    bool resetsAll(const std::uint8_t (&midi)[3]) const SUPPLE_RT {
        return !omni_ && (midi[0] & 0xf0) == 0xb0 && midi[1] == 121;
    }
    static int index(const std::uint8_t (&midi)[3]) SUPPLE_RT {
        switch (midi[0] & 0xf0) {
            case 0xb0:
                for (std::size_t k = 0; k < kPressure; ++k)
                    if (kRest[k][0] == midi[1]) return int(k);
                return -1;
            case 0xd0:
                return int(kPressure);
            case 0xe0:
                return int(kBend);
            default:
                return -1;
        }
    }

    std::array<std::array<Value, kCount>, 16> player_;
    std::array<std::uint16_t, 16> moved_{};  // since the player had them, a bit each
    bool device_ = false, omni_ = false;
};

}  // namespace supple::engine::detail
