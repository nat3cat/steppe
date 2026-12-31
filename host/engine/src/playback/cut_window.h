// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: how playback fades across a transport cut before it is mixed with
// monitored input, and how what that input goes through starts afresh without a
// click (realtime.md). Not a public interface.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>

#include "realtime/sample_safety.h"
#include "supple/base/rt.h"

namespace supple::engine::detail {

// The curve of a fade, 0 to 1, tabled.
struct FadeCurve {
    static constexpr std::uint32_t kSegments = 256;
    std::array<float, kSegments + 1> points{};
    float at(float x) const noexcept SUPPLE_RT {  // `x`: in segments
        const float f = std::min(x, static_cast<float>(kSegments));
        const auto i = std::min(static_cast<std::uint32_t>(f), kSegments - 1);
        const float frac = f - static_cast<float>(i);
        return points[i] + (points[i + 1] - points[i]) * frac;
    }
};

// The gains of one part of a callback in which the transport cuts what plays,
// or still fades from a cut: a signal x plays as x * up + held * down, where
// `held` is what it last played before the cut (CutTail). CutFade
// (realtime/device_smoothing.h) makes it before the plan's nodes run.
struct CutWindow {
    const float* down = nullptr;  // one gain per frame
    // What plays after the cut rises over `length` frames from where the song's first frame
    // arrives, which is `late` frames after the song was started: so long the latency on the way
    // there. `risen`: the song's frames before the part. Its first `valid` frames are the song's.
    const FadeCurve* curve = nullptr;  // null: nothing rises
    std::int64_t risen = 0, length = 0;
    std::uint32_t valid = 0;
    float up(std::uint32_t i, std::int64_t late) const noexcept SUPPLE_RT {
        if (!curve || i >= valid) return 1;
        const std::int64_t at = risen + i - late;
        if (at < 0) return 0;
        if (at + 1 >= length) return 1;
        return curve->at(static_cast<float>(at + 1) *
                         (static_cast<float>(FadeCurve::kSegments) / static_cast<float>(length)));
    }
    // Whether it has begun to, before the part.
    bool rises() const noexcept SUPPLE_RT { return curve && risen > 0; }
    // Whether the song's first frame since the cut is the part's.
    bool begins() const noexcept SUPPLE_RT { return curve && risen == 0 && !firstStarts; }
    // Up to two fades meet in a part: `first` in the frames before `split`,
    // `second` from there. Each has a number of its own.
    std::uint32_t split = 0;
    std::uint64_t first = 0, second = 0;
    bool firstStarts = false;  // `first` starts with the part's first frame
    bool continues = false;    // the part begins inside a fade, or with a cut
    bool fades = false;        // false: every frame passes, the gains are not filled
    // Whether a cut is at frame `i`.
    bool cutsAt(std::uint32_t i) const noexcept SUPPLE_RT {
        return i == split || (i == 0 && firstStarts);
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

// The rest of a rise that another cut has come into: what has yet to rise there still comes.
struct LateRise {
    const FadeCurve* curve = nullptr;
    std::int64_t at = 0, length = 0;  // its next frame, below 0 one before it begins

    bool running() const noexcept SUPPLE_RT { return at < length; }
    float take() noexcept SUPPLE_RT {
        if (!running()) return 1;
        const std::int64_t now = ++at;
        return now <= 0
                   ? 0
                   : curve->at(static_cast<float>(now) * (static_cast<float>(FadeCurve::kSegments) /
                                                          static_cast<float>(length)));
    }
    void run(float* x, std::uint32_t frames) noexcept SUPPLE_RT {
        for (std::uint32_t i = 0; i < frames && running(); ++i) x[i] *= take();
    }
};

// One channel of a signal that fades at cuts, where it fades: its last sample, and the one the
// fade under way decays from.
struct CutTail {
    float last = 0, held = 0;
    float ending = 0;         // the share in `last` of what it played before the cut
    bool moved = false;       // the plan has changed whether it fades here (move)
    bool known = false;       // to here, and `last` is the last of it (moveHere)
    bool alone = false;       // and nothing goes on fading where it did (staysHere)
    std::uint64_t fade = 0;   // the fade `held` belongs to
    std::uint64_t other = 0;  // the one whose rise is where the plan before had it
    bool behind = false;      // and here is behind that place, on the way out
    LateRise rest;
    std::int64_t late = 0;  // from where what plays after it rises (CutWindow::up)
    FadingStep departing;   // what was ending by another clock (changeClock)

    // Frame `i` of the part, `x` as it plays, `arrives` where the plan has it arrive (`late`).
    // Frames come in order from 0. `here`: whether the plan has it fade here. What it played before
    // a cut ends where it was heard then, and what has begun to rise goes on where and as it began:
    // a plug-in's delay may still hold what has not risen, or what has already, and a plan in which
    // it arrives sooner or later doesn't move the rise. Nor does another cut that comes before it.
    float at(const CutWindow& cut, std::uint32_t i, float x, std::int64_t arrives,
             bool here = true) noexcept SUPPLE_RT {
        const bool begins = i == 0 && std::exchange(moved, false);
        if (begins)
            other =
                !std::exchange(alone, false) && cut.rises() && other != cut.first ? cut.first : 0;
        const bool there = other != 0 && other == (i < cut.split ? cut.first : cut.second);
        const bool rises = here != there;
        if (there && !here && behind)
            rest = {cut.curve, cut.risen + i + 1 - late, cut.length};
        else
            x *= rest.take();
        const float rang = i == 0 && cut.begins() ? last - ending : 0;
        const float ends = decay(cut, i, arrives);
        const float y = ends + (rises ? x * cut.up(i, late) : x);
        // What plug-ins still had on their way as the song starts ends there.
        if (rang != 0 && here && !(begins && known))
            departing.add(rang - (y - ends), static_cast<std::uint32_t>(cut.length));
        if (begins && known && !cut.firstStarts) departing.add(last - y, departing.length);
        last = here ? y : ends;
        return y;
    }
    // A part in which nothing fades, `x` the last frame of what fades here.
    void passed(float x) noexcept SUPPLE_RT {
        last = x;
        ending = 0;
        moved = false;
        other = 0;
    }
    // What is left of what it played before the cut.
    float decay(const CutWindow& cut, std::uint32_t i, std::int64_t arrives) noexcept SUPPLE_RT {
        if (i == 0) {
            enter(cut.first, cut.firstStarts, arrives);
            if (cut.curve && cut.risen <= std::min(late, arrives)) late = arrives;  // not begun
        }
        if (i == cut.split) enter(cut.second, true, arrives);
        return ending = held * cut.down[i];
    }
    // Its fades go by another clock from now on, which doesn't know of the one under way: what is
    // still ending does so on its own.
    void changeClock(std::uint32_t frames) noexcept SUPPLE_RT {
        last -= ending;
        departing.add(std::exchange(ending, 0.0f), frames);
        fade = 0;
    }
    // A plan has it fade elsewhere from now on, where it faded here, or the other way round.
    // `further`: here is behind that place, on the way out.
    void move(bool further) noexcept SUPPLE_RT {
        moved = true;
        known = false;
        behind = further;
    }
    // Here, where `x` was the last of it: a step from there is taken off over `frames`.
    void moveHere(float x, std::uint32_t frames) noexcept SUPPLE_RT {
        move(true);
        last = x;
        known = true;
        if (!departing.running()) departing.length = frames;
    }
    // Here, where `x` was the last of it, and nothing of it comes any more.
    void endsHere(float x, std::uint32_t frames) noexcept SUPPLE_RT { departing.add(x, frames); }
    // But what has begun to rise does so here too: nobody does it elsewhere any more.
    void staysHere() noexcept SUPPLE_RT { alone = true; }

  private:
    // A signal that did not run when a fade started has nothing to decay from.
    void enter(std::uint64_t number, bool starts, std::int64_t arrives) noexcept SUPPLE_RT {
        if (fade == number) return;
        fade = number;
        late = arrives;
        held = starts && !nonFinite(last) ? last : 0.0f;
    }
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
    // fill. 0: it does not. A plan that comes while one fills may start another.
    std::array<std::uint32_t, 4> again{};
    bool restarts = false;  // with the next frame
    bool midway = false;

    void restart(double rate, bool playedOn = false, std::int64_t silent = 0) noexcept SUPPLE_RT {
        length = FadingStep::framesAt(rate);
        restarts = true;
        midway = playedOn;
        restartIn(silent);
    }
    // It goes on for `frames`, and restarts then.
    void restartBehind(double rate, std::int64_t frames) noexcept SUPPLE_RT {
        length = FadingStep::framesAt(rate);
        restartIn(frames);
    }
    // It has been left out until now, and comes in with the next frame.
    void beginAgain(double rate) noexcept SUPPLE_RT {
        settle();
        last = 0;
        restart(rate, true);
    }
    // Beside those that are still to come; one too many takes the place of the last.
    void restartIn(std::int64_t frames) noexcept SUPPLE_RT {
        const auto in = static_cast<std::uint32_t>(std::max<std::int64_t>(frames, 0));
        if (in == 0 || std::find(again.begin(), again.end(), in) != again.end()) return;
        const auto free = std::find(again.begin(), again.end(), 0u);
        *(free != again.end() ? free : std::max_element(again.begin(), again.end())) = in;
    }
    bool waits() const noexcept SUPPLE_RT {
        return std::any_of(again.begin(), again.end(), [](std::uint32_t in) { return in > 0; });
    }
    // It goes on from here as it comes.
    void settle() noexcept SUPPLE_RT {
        fade = {};
        again = {};
        restarts = false;
    }
    bool running() const noexcept SUPPLE_RT { return restarts || fade.running() || waits(); }
    float at(float x) noexcept SUPPLE_RT {
        if (restarts) {
            restarts = false;
            fade.set(last == 0 && !midway ? 0.0f : last - x, length);
        }
        for (std::uint32_t& in : again)
            if (in > 0 && --in == 0) restarts = midway = true;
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
