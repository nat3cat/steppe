// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: how playback fades across a transport cut before it is mixed with
// monitored input (realtime.md). Not a public interface.
#pragma once

#include <cstdint>

#include "realtime/sample_safety.h"
#include "supple/base/rt.h"

namespace supple::engine::detail {

// The gains of one part of a callback in which the transport cuts what plays,
// or still fades from a cut: a signal x plays as x * up + held * down, where
// `held` is what it last played before the cut (CutTail). CutFade
// (realtime/device_smoothing.h) makes it before the plan's nodes run.
struct CutWindow {
    const float* down = nullptr;  // one gain per frame, both
    const float* up = nullptr;
    // Up to two fades meet in a part: `first` in the frames before `split`,
    // `second` from there. Each has a number of its own.
    std::uint32_t split = 0;
    std::uint64_t first = 0, second = 0;
    bool firstStarts = false;  // `first` starts with the part's first frame
    bool continues = false;    // the part begins inside a fade, or with a cut
    bool fades = false;        // false: every frame passes, the gains are not filled
};

// One channel of a signal that fades at cuts: its last sample, and the one the
// fade under way decays from.
struct CutTail {
    float last = 0, held = 0;
    std::uint64_t fade = 0;  // the fade `held` belongs to

    // Frame `i` of the part, `x` as it plays. Frames come in order from 0.
    float at(const CutWindow& cut, std::uint32_t i, float x) noexcept SUPPLE_RT {
        if (i == 0) enter(cut.first, cut.firstStarts);
        if (i == cut.split) enter(cut.second, true);
        return last = held * cut.down[i] + x * cut.up[i];
    }

  private:
    // A signal that did not run when a fade started has nothing to decay from.
    void enter(std::uint64_t number, bool starts) noexcept SUPPLE_RT {
        if (fade == number) return;
        fade = number;
        held = starts && !nonFinite(last) ? last : 0.0f;
    }
};

}  // namespace supple::engine::detail
