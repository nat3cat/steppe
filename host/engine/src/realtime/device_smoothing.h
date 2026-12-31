// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: the device callback's transport de-click (realtime.md). Not a
// public interface.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <utility>
#include <vector>

#include "playback/cut_window.h"
#include "supple/base/rt.h"

namespace supple::engine::detail {

// Where the transport cuts what plays (a stop, a pause, a seek or another new
// epoch while playing, a gap the renderer left), the last program sample is
// held and decays to silence over kSeconds under whatever plays next; the
// first valid program audio after the cut rises from silence over the same
// span, however many callbacks or parts of one the pre-roll or gap took, and
// from where it arrives behind the latency on its way: until then what plays is
// silence. One raised cosine shapes both, tabled here off the audio path and
// read by linear interpolation for the device's rate. Nothing fades before the first
// cut (the first play after start()), nor across a loop wrap, a plan swap or
// playback that goes on.
//
// This is the clock of those fades: which gains each frame has. What they
// shape is a device channel (DeviceSmoother) or, on a channel that carries
// monitored input as well, the playback where it joins (CutTail in the plan).
// Callback-owned: the main thread calls reset() only while no callback runs.
class CutFade {
  public:
    static constexpr double kSeconds = 0.003;
    static constexpr std::uint32_t kMaxLength = 1u << 16;
    static constexpr std::int64_t kLongAgo = INT64_MAX / 2;

    // Main thread: the curve, 0 -> 1. `series` 0 or 1 keeps the numbers of two
    // clocks apart, so that a signal that goes from one to the other never
    // takes the other's fade for its own.
    explicit CutFade(std::uint64_t series = 0) noexcept : number_(series) {
        for (std::uint32_t i = 0; i <= FadeCurve::kSegments; ++i)
            curve_.points[i] =
                static_cast<float>(0.5 - 0.5 * std::cos(std::numbers::pi * static_cast<double>(i) /
                                                        FadeCurve::kSegments));
    }

    // Main thread, before the backend runs (Engine::start): nothing sounds,
    // nothing is pending. `most`: the frames one window may have.
    void reset(bool enabled, std::uint32_t most) {
        enabled_ = enabled;
        idle();
        downAt_ = 0;
        upAt_ = 0;
        setLength(48000);
        down_.assign(most, 0.0f);
    }
    std::uint32_t most() const noexcept SUPPLE_RT {
        return static_cast<std::uint32_t>(down_.size());
    }

    // Audio thread: what plays from the next part on does not continue what
    // played (a new transport epoch). A cut while nothing sounds fades
    // nothing.
    void cut() noexcept SUPPLE_RT { cutPending_ = enabled_; }

    // Audio thread: whether something that played is still ending, or will if this is a `cut`:
    // `late` frames behind where it fades.
    bool ending(bool cut, std::int64_t late = 0) const noexcept SUPPLE_RT {
        return decaying_ || (enabled_ && since_ < length_ + late) ||
               (sounding_ && (cutPending_ || (cut && enabled_)));
    }

    // Audio thread: how many frames that takes from here, at least one.
    std::uint32_t endsIn(double rate) const noexcept SUPPLE_RT {
        return decaying_ ? length_ - downAt_ : lengthAt(rate);
    }

    // Audio thread: the device was silenced outright (a process error, a
    // callback longer than the plan's block). No decay goes on under the
    // silence; the program audio after it rises from silence.
    void drop(double rate) noexcept SUPPLE_RT {
        if (!enabled_) return;
        cutPending_ = decaying_ = false;
        since_ = kLongAgo;
        if (!sounding_) return;
        setLength(rate);
        rising_ = true;
        upAt_ = late_ = 0;
        sounding_ = false;
    }

    // Audio thread: a part in which nothing runs that this clock is for. It goes on with the
    // other, so that what joins later, even at a cut, fades as all else does.
    void pass(std::uint32_t frames, std::uint32_t valid, std::int64_t late,
              double rate) noexcept SUPPLE_RT {
        for (std::uint32_t done = 0; done < frames && most() > 0;) {
            const std::uint32_t k = std::min(frames - done, most());
            (void)window(k, valid > done ? valid - done : 0, late, rate);
            done += k;
        }
    }

    // Audio thread: the frames of the fade begun last.
    std::uint32_t length() const noexcept SUPPLE_RT { return length_; }

    // Main thread, before the backend runs: nothing sounds.
    void idle() noexcept SUPPLE_RT {
        cutPending_ = sounding_ = decaying_ = rising_ = false;
        since_ = kLongAgo;
    }

    // Audio thread: the gains of the next `frames` (1 to most()) frames. The
    // first `valid` are program audio the transport plays; the rest are not
    // (pre-roll, a gap, a count-in's hold, stopped output) and pass at full
    // gain under the decay. `late`: the longest way there, in frames. `rate`: the
    // device's, for a fade begun here. The window lasts until the next call.
    const CutWindow& window(std::uint32_t frames, std::uint32_t valid, std::int64_t late,
                            double rate) noexcept SUPPLE_RT {
        window_ = {.down = down_.data(), .split = frames};
        if (!enabled_ || frames == 0) return window_;
        valid = std::min(valid, frames);
        window_.continues = fading() || (sounding_ && (cutPending_ || valid == 0));
        if (sounding_ && (cutPending_ || valid == 0)) {
            begin(rate);
            window_.firstStarts = true;
        }
        cutPending_ = false;
        window_.first = window_.second = number_;
        const bool stops = valid > 0 && valid < frames;
        window_.fades = decaying_ || (rising_ && valid > 0) || stops;
        if (rising_ && valid > 0) {
            window_.curve = &curve_;
            window_.risen = upAt_;
            window_.length = length_;
            window_.valid = valid;
            upAt_ += valid;
            late_ = std::max(late_, late);
            rising_ = upAt_ < length_ + late_;
        }
        if (window_.fades) decay(0, valid);
        if (valid > 0) sounding_ = true;
        since_ += frames;
        if (stops) {
            begin(rate);  // the program stops here
            since_ = frames - valid;
            window_.split = valid;
            window_.second = number_;
        }
        if (window_.fades) decay(valid, frames - valid);
        return window_;
    }

  private:
    // A fade under way: the decay, or a rise that has begun (a rise still
    // waiting for program audio shapes nothing yet).
    bool fading() const noexcept SUPPLE_RT { return decaying_ || (rising_ && upAt_ > 0); }

    static std::uint32_t lengthAt(double rate) noexcept SUPPLE_RT {
        const double frames = rate * kSeconds + 0.5;
        return frames >= 1.0
                   ? static_cast<std::uint32_t>(std::min(frames, static_cast<double>(kMaxLength)))
                   : 1u;
    }
    void setLength(double rate) noexcept SUPPLE_RT {
        length_ = lengthAt(rate);
        scale_ = static_cast<float>(FadeCurve::kSegments) / static_cast<float>(length_);
    }

    // The program stopped after the last frame: that decays, and the next
    // program audio rises.
    void begin(double rate) noexcept SUPPLE_RT {
        setLength(rate);
        number_ += 2;
        downAt_ = 0;
        upAt_ = 0;
        since_ = 0;
        late_ = 0;
        decaying_ = rising_ = true;
        sounding_ = false;
    }

    // The held sample's gains in `n` frames from frame `at`.
    void decay(std::uint32_t at, std::uint32_t n) noexcept SUPPLE_RT {
        const std::uint32_t down = decaying_ ? std::min(n, length_ - downAt_) : 0;
        for (std::uint32_t i = 0; i < down; ++i)
            down_[at + i] = curve_.at(static_cast<float>(length_ - 1 - downAt_ - i) * scale_);
        std::fill(down_.begin() + at + down, down_.begin() + at + n, 0.0f);
        downAt_ += down;
        decaying_ = decaying_ && downAt_ < length_;
    }

    FadeCurve curve_;
    std::vector<float> down_;
    CutWindow window_;
    std::uint64_t number_ = 0;  // of the last fade begun
    std::uint32_t length_ = 1, downAt_ = 0;
    std::int64_t upAt_ = 0;
    std::int64_t late_ = 0;          // the longest way there of any plan since the last fade began
    std::int64_t since_ = kLongAgo;  // the fade begun last began
    float scale_ = static_cast<float>(FadeCurve::kSegments);
    bool enabled_ = false;
    bool cutPending_ = false;
    bool sounding_ = false;  // the last frame of the last window was program audio
    bool decaying_ = false;  // the held sample decays (downAt_ of length_ frames done)
    bool rising_ = false;    // the next program audio rises (upAt_ frames of it went by)
};

// The device's channels, faded at cuts on the finished output. Channels a
// monitored path reaches are left alone, because whoever plays into them would
// hear it. What the song plays there fades where the two join, in the plan that has
// the input: a plan without one leaves the rest of that fade to this.
class DeviceSmoother {
  public:
    static constexpr std::uint32_t kChannels = 64;

    // Main thread, before the backend runs.
    void reset(bool enabled, std::uint32_t most) {
        fade_.reset(enabled, most);
        exclude_ = 0;
        leaves_ = false;
        tails_.fill({});
        heard_.fill(0);
    }
    void cut() noexcept SUPPLE_RT { fade_.cut(); }
    void drop(double rate) noexcept SUPPLE_RT { fade_.drop(rate); }
    bool ending(bool cut, std::int64_t late = 0) const noexcept SUPPLE_RT {
        return fade_.ending(cut, late);
    }
    std::uint32_t endsIn(double rate) const noexcept SUPPLE_RT { return fade_.endsIn(rate); }

    // Audio thread: a plan goes while its strips that input reached still ring on: the channels
    // that it leaves to this fade out what they were last heard to play.
    void leave() noexcept SUPPLE_RT { leaves_ = true; }

    // Audio thread: the gains of the next part, for what the plan fades itself
    // (CutTail) and then for apply(). Null: the part is longer than a window.
    const CutWindow* window(std::uint32_t frames, std::uint32_t valid, std::int64_t late,
                            double rate) noexcept SUPPLE_RT {
        return frames <= fade_.most() ? &fade_.window(frames, valid, late, rate) : nullptr;
    }

    // Audio thread: shapes the `frames` frames at out[c] + offset of the
    // first `channels` device channels the executor has just written, except
    // those in `exclude` (bit c: channel c), with the window of this part.
    // `late`: how far behind the song they play. `shaped`: what a plan before had fade on its way
    // here still does, else that fades here from now on.
    void apply(float* const* out, std::uint32_t channels, std::uint32_t offset,
               std::uint32_t frames, std::uint64_t exclude, std::int64_t late, const CutWindow& cut,
               bool shaped = true) noexcept SUPPLE_RT {
        if (frames == 0) return;
        const std::uint64_t changed = exclude_ ^ exclude;
        exclude_ = exclude;
        const bool leaves = std::exchange(leaves_, false);
        for (std::uint32_t c = 0; c < std::min(channels, kChannels); ++c) {
            float* x = out[c] + offset;
            CutTail& tail = tails_[c];
            const bool here = !((exclude >> c) & 1u);
            if ((changed >> c) & 1u) {
                // One that is monitored from the cut on still ends what the song played there. Its
                // own samples are not held, or disconnecting a monitor could replay its input.
                const bool fades = here && cut.fades && !cut.firstStarts;
                if (fades)
                    tail.moveHere(heard_[c], fade_.length());
                else
                    tail.move(true);
                if (here && !fades && leaves) tail.endsHere(heard_[c], fade_.length());
                if (here && !shaped) tail.staysHere();
            }
            if (cut.fades)
                for (std::uint32_t i = 0; i < frames; ++i) x[i] = tail.at(cut, i, x[i], late, here);
            else {
                tail.rest.run(x, frames);
                tail.passed(here ? x[frames - 1] : 0);
            }
            tail.departing.run(x, frames);
            heard_[c] = x[frames - 1];
        }
    }

    // The same for a part no window was made for, of any length.
    void apply(float* const* out, std::uint32_t channels, std::uint32_t offset,
               std::uint32_t frames, std::uint32_t valid, std::uint64_t exclude, std::int64_t late,
               double rate) noexcept SUPPLE_RT {
        for (std::uint32_t done = 0; done < frames && fade_.most() > 0;) {
            const std::uint32_t k = std::min(frames - done, fade_.most());
            apply(out, channels, offset + done, k, exclude, late,
                  fade_.window(k, valid > done ? valid - done : 0, late, rate), false);
            done += k;
        }
    }

  private:
    CutFade fade_;
    std::array<CutTail, kChannels> tails_{};
    std::array<float, kChannels> heard_{};  // the last frame of each
    std::uint64_t exclude_ = 0;             // the channels left alone
    bool leaves_ = false;
};

}  // namespace supple::engine::detail
