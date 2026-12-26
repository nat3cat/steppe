// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: the controllers that go back to rest. Not a public interface.
#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <utility>

#include "supple/base/rt.h"

namespace supple::engine::detail {

// The controllers for which MIDI names a rest (those a reset of all controllers
// returns), with pressure and pitch bend, each by a place of its own. A volume
// or a sound has none and stays where it was put.
struct RestingControllers {
    using Value = std::array<std::uint8_t, 2>;    // the message's data bytes
    using Marks = std::array<std::uint16_t, 16>;  // a bit for each place, by channel
    static constexpr std::size_t kCount = 11, kPressure = 9, kBend = 10;
    static constexpr std::uint16_t kAll = (1u << kCount) - 1;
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

    static bool resetsAll(const std::uint8_t* midi) SUPPLE_RT {
        return (midi[0] & 0xf0) == 0xb0 && midi[1] == 121;
    }
    // The place of a channel message; -1: it has none.
    static int place(const std::uint8_t* midi) SUPPLE_RT {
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
    static std::uint8_t status(std::size_t channel, std::size_t k) SUPPLE_RT {
        return static_cast<std::uint8_t>((k == kPressure ? 0xd0u
                                          : k == kBend   ? 0xe0u
                                                         : 0xb0u) |
                                         channel);
    }
    // The places `midi` moves, a bit each.
    static std::uint16_t moves(const std::uint8_t* midi) SUPPLE_RT {
        if (resetsAll(midi)) return kAll;
        const int k = place(midi);
        return static_cast<std::uint16_t>(k < 0 ? 0 : 1u << k);
    }
    // Whether MIDI names a rest for what `midi` moves, and whether it leaves it there.
    static bool hasRest(const std::uint8_t* midi) SUPPLE_RT { return place(midi) >= 0; }
    static bool atRest(const std::uint8_t* midi) SUPPLE_RT {
        const int k = place(midi);
        return k >= 0 && Value{midi[1], midi[2]} == kRest[std::size_t(k)];
    }
    static void toRest(std::uint8_t* midi) SUPPLE_RT {
        if (const int k = place(midi); k >= 0) {
            midi[1] = kRest[std::size_t(k)][0];
            midi[2] = kRest[std::size_t(k)][1];
        }
    }
    // Whether `midi` puts all that it moves at rest.
    static bool rests(const std::uint8_t* midi) SUPPLE_RT {
        return resetsAll(midi) || atRest(midi);
    }
    // Marks in `away` what `midi` leaves away from rest, and unmarks what it puts there.
    static void note(Marks& away, const std::uint8_t* midi) SUPPLE_RT {
        auto& marks = away[std::size_t(midi[0] & 15)];
        const auto bits = moves(midi);
        marks = static_cast<std::uint16_t>(rests(midi) ? marks & ~bits : marks | bits);
    }
    // Takes each mark out of `marks`: each(channel, place).
    template <class F>
    static void take(Marks& marks, F&& each) SUPPLE_RT {
        for (std::size_t c = 0; c < marks.size(); ++c)
            for (auto left = std::exchange(marks[c], std::uint16_t{0}); left != 0;
                 left = static_cast<std::uint16_t>(left & (left - 1)))
                each(c, std::size_t(std::countr_zero(left)));
    }
};

}  // namespace supple::engine::detail
