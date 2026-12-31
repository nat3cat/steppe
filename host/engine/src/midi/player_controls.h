// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: the controllers a strip's player and the song share. Not a public
// interface.
#pragma once

#include <array>
#include <bit>
#include <cstdint>
#include <utility>

#include "midi/resting_controllers.h"
#include "supple/base/rt.h"

namespace supple::engine::detail {

// A strip someone plays isn't reset when the song stops or jumps (realtime.md),
// so a pedal the song left down would hold the player's notes for good. What
// the song moved therefore goes back to where the player has it, or to rest.
class PlayerControls {
  public:
    using Controllers = RestingControllers;
    using Marks = Controllers::Marks;

    // `omni`: for a rack's Notes module, which hears a controller alike on every
    // channel.
    explicit PlayerControls(bool omni = false) : omni_(omni) {
        for (auto& channel : player_) channel = Controllers::kRest;
    }

    void played(const std::uint8_t (&midi)[3]) SUPPLE_RT {
        const auto channel = channelOf(midi);
        const std::uint16_t moves = Controllers::moves(midi);
        if (moves == Controllers::kAll)
            player_[channel] = Controllers::kRest;
        else if (const int k = Controllers::place(midi); k >= 0)
            player_[channel][std::size_t(k)] = {midi[1], midi[2]};
        const auto there = static_cast<std::uint16_t>(~moves);
        moved_[channel] &= there;
        left_[channel] &= there;
    }
    void sung(const std::uint8_t (&midi)[3]) SUPPLE_RT {
        moved_[channelOf(midi)] |= Controllers::moves(midi);
    }

    // Whether the player's device is heard. Nobody hears of a pedal that comes up
    // while it isn't, so what the player had down then is marked in `left`, to be let go of.
    void hear(bool device, Marks& left) SUPPLE_RT {
        if (std::exchange(device_, device) == device || device) return;
        for (std::size_t c = 0; c < player_.size(); ++c)
            for (std::size_t k = 0; k < Controllers::kCount; ++k)
                if (player_[c][k] != Controllers::kRest[k])
                    left[c] |= static_cast<std::uint16_t>(1u << k);
        Marks all;
        all.fill(Controllers::kAll);
        leave(all);
    }
    // Marks in `away` what one of several senders, with `midi`, leaves away from rest here.
    void note(Marks& away, const std::uint8_t (&midi)[3]) const SUPPLE_RT {
        if (Controllers::moves(midi) != 0) Controllers::note(away, heard(midi).data());
    }
    // The same for where that sender's events leave them, whether they are heard here or not.
    void note(RestingValues& values, const std::uint8_t (&midi)[3], bool song) const SUPPLE_RT {
        if (Controllers::moves(midi) != 0) values.hear(heard(midi).data(), song);
    }
    // As `hear` for the marks of a player who isn't heard any more.
    void leave(Marks& played) SUPPLE_RT {
        Controllers::take(played, [&](std::size_t c, std::size_t k) SUPPLE_RT {
            if (player_[c][k] == Controllers::kRest[k]) return;
            player_[c][k] = Controllers::kRest[k];
            const auto bit = static_cast<std::uint16_t>(1u << k);
            moved_[c] |= bit;
            left_[c] |= bit;
        });
    }

    // Each that the song moved, as the message that puts it back:
    // send(status, data1, data2, song). Not `song`: the player who had it there
    // has left, and for whoever hears this strip that is a player's move.
    template <class F>
    void putBack(F&& send) SUPPLE_RT {
        for (std::size_t c = 0; c < moved_.size(); ++c)
            while (moved_[c] != 0) putBack(c, std::size_t(std::countr_zero(moved_[c])), send);
    }
    // One of them alone, if the song moved it.
    template <class F>
    void putBack(std::size_t c, std::size_t k, F&& send) SUPPLE_RT {
        const auto bit = static_cast<std::uint16_t>(1u << k);
        if ((moved_[c] & bit) == 0) return;
        const bool song = (left_[c] & bit) == 0;
        moved_[c] &= static_cast<std::uint16_t>(~bit);
        left_[c] &= static_cast<std::uint16_t>(~bit);
        send(Controllers::status(c, k), player_[c][k][0], player_[c][k][1], song);
    }
    // `midi` puts back what the song moved: with the value the player has it at.
    // False when the song hasn't moved it here since the player had it. It stays
    // marked: at one frame another track may move it, before this one is read.
    bool back(std::uint8_t (&midi)[3]) const SUPPLE_RT {
        if ((moved_[channelOf(midi)] & Controllers::moves(midi)) == 0) return false;
        hold(midi);
        return true;
    }
    // `midi`, with the value the player has it at.
    void hold(std::uint8_t (&midi)[3]) const SUPPLE_RT {
        if (const int k = Controllers::place(midi); k >= 0) {
            const auto& value = player_[channelOf(midi)][std::size_t(k)];
            midi[1] = value[0];
            midi[2] = value[1];
        }
    }
    // Whether `midi` leaves at rest what the player has away from it.
    bool away(const std::uint8_t (&midi)[3]) const SUPPLE_RT {
        const int k = Controllers::place(midi);
        return Controllers::atRest(midi) &&
               player_[channelOf(midi)][std::size_t(k)] != Controllers::kRest[std::size_t(k)];
    }
    Controllers::Value player(std::size_t channel, std::size_t k) const SUPPLE_RT {
        return player_[channel][k];
    }
    // The strip's plug-ins were reset, and what the song moved with them.
    void forget() SUPPLE_RT {
        moved_.fill(0);
        left_.fill(0);
    }

  private:
    std::array<std::uint8_t, 3> heard(const std::uint8_t (&midi)[3]) const SUPPLE_RT {
        return {static_cast<std::uint8_t>((midi[0] & 0xf0) | channelOf(midi)), midi[1], midi[2]};
    }
    std::size_t channelOf(const std::uint8_t (&midi)[3]) const SUPPLE_RT {
        return omni_ ? 0 : std::size_t(midi[0] & 15);
    }
    std::array<std::array<Controllers::Value, Controllers::kCount>, 16> player_;
    Marks moved_{};  // since the player had them
    Marks left_{};   // of these, what a player who left had moved
    bool device_ = false, omni_ = false;
};

}  // namespace supple::engine::detail
