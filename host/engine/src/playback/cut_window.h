// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: how playback fades across a transport cut before it is mixed with
// monitored input, and how what that input goes through starts afresh without a
// click (realtime.md). Not a public interface.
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

// A step in one channel, taken off over a few ms: what is added to the signal from the frame that
// has the step in it. It runs on its own, so that it outlives what made it.
struct FadingStep {
    float step = 0;
    std::uint32_t left = 0, length = 0;

    static std::uint32_t framesAt(double rate) noexcept SUPPLE_RT {
        return static_cast<std::uint32_t>(rate * kSeconds);
    }
    bool running() const noexcept SUPPLE_RT { return left > 0; }
    // What it adds to the next frame.
    float next() const noexcept SUPPLE_RT {
        if (left == 0) return 0;
        const float g = static_cast<float>(left) / static_cast<float>(length);
        return step * (g * g * (3.0f - 2.0f * g));
    }
    float take() noexcept SUPPLE_RT {
        const float now = next();
        if (left > 0) --left;
        return now;
    }
    void set(float value, std::uint32_t frames) noexcept SUPPLE_RT {
        step = value;
        length = frames;
        left = value == 0 || nonFinite(value) ? 0 : frames;
    }
    // Another step at the next frame, while this one may still run.
    void add(float value, std::uint32_t frames) noexcept SUPPLE_RT {
        if (value != 0) set(next() + value, frames);
    }
    void run(float* x, std::uint32_t frames) noexcept SUPPLE_RT {
        for (std::uint32_t i = 0; i < frames && left > 0; ++i) x[i] += take();
    }

  private:
    static constexpr double kSeconds = 0.003;
};

// One channel of what goes on otherwise from one frame to the next: a rack or a strip that starts
// afresh, or what a new plan plays another way. The step from what it last played to what it plays
// next is taken off, added to the signal, which itself neither waits nor fades. After silence what
// comes is an onset, unless it is said to have played on unheard (`midway`).
struct RestartTail {
    float last = 0;
    FadingStep fade;
    std::uint32_t length = 0;
    // The frames until it restarts once more, midway: at the first one behind a delay that has to
    // fill. 0: it does not.
    std::uint32_t again = 0;
    bool restarts = false;  // with the next frame
    bool midway = false;

    void restart(double rate, bool playedOn = false, std::int64_t silent = 0) noexcept SUPPLE_RT {
        length = FadingStep::framesAt(rate);
        restarts = true;
        midway = playedOn;
        again = static_cast<std::uint32_t>(silent > 0 ? silent : 0);
    }
    // It goes on from here as it comes.
    void settle() noexcept SUPPLE_RT {
        fade = {};
        again = 0;
        restarts = false;
    }
    bool running() const noexcept SUPPLE_RT { return restarts || again > 0 || fade.running(); }
    float at(float x) noexcept SUPPLE_RT {
        if (restarts) {
            restarts = false;
            fade.set(last == 0 && !midway ? 0.0f : last - x, length);
        }
        if (again > 0 && --again == 0) restarts = midway = true;
        if (fade.running()) x += fade.take();
        return last = x;
    }
    // `under`: what `x` was before the signal was added to it.
    void run(float* x, std::uint32_t frames, const float* under = nullptr) noexcept SUPPLE_RT {
        const auto below = [under](std::uint32_t i) SUPPLE_RT { return under ? under[i] : 0.0f; };
        if (!running()) {
            if (frames > 0) last = x[frames - 1] - below(frames - 1);
            return;
        }
        for (std::uint32_t i = 0; i < frames; ++i) x[i] = below(i) + at(x[i] - below(i));
    }
};

}  // namespace supple::engine::detail
