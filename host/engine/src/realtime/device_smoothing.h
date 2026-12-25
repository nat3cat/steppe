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
#include <vector>

#include "playback/cut_window.h"
#include "supple/base/rt.h"

namespace supple::engine::detail {

// Where the transport cuts what plays (a stop, a pause, a seek or another new
// epoch while playing, a gap the renderer left), the last program sample is
// held and decays to silence over kSeconds under whatever plays next; the
// first valid program audio after the cut rises from silence over the same
// span, however many callbacks or parts of one the pre-roll or gap took. One
// raised cosine shapes both, tabled here off the audio path and read by
// linear interpolation for the device's rate. Nothing fades before the first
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
    static constexpr std::uint32_t kSegments = 256;  // of the tabled curve
    static constexpr std::uint32_t kMaxLength = 1u << 16;

    // Main thread: the curve, 0 -> 1. `series` 0 or 1 keeps the numbers of two
    // clocks apart, so that a signal that goes from one to the other never
    // takes the other's fade for its own.
    explicit CutFade(std::uint64_t series = 0) noexcept : number_(series) {
        for (std::uint32_t i = 0; i <= kSegments; ++i)
            curve_[i] = static_cast<float>(
                0.5 - 0.5 * std::cos(std::numbers::pi * static_cast<double>(i) / kSegments));
    }

    // Main thread, before the backend runs (Engine::start): nothing sounds,
    // nothing is pending. `most`: the frames one window may have.
    void reset(bool enabled, std::uint32_t most) {
        enabled_ = enabled;
        idle();
        downAt_ = upAt_ = 0;
        setLength(48000);
        down_.assign(most, 0.0f);
        up_.assign(most, 1.0f);
    }
    std::uint32_t most() const noexcept SUPPLE_RT { return static_cast<std::uint32_t>(up_.size()); }

    // Audio thread: what plays from the next part on does not continue what
    // played (a new transport epoch). A cut while nothing sounds fades
    // nothing.
    void cut() noexcept SUPPLE_RT { cutPending_ = enabled_; }

    // Audio thread: the device was silenced outright (a process error, a
    // callback longer than the plan's block). No decay goes on under the
    // silence; the program audio after it rises from silence.
    void drop(double rate) noexcept SUPPLE_RT {
        if (!enabled_) return;
        cutPending_ = decaying_ = false;
        if (!sounding_) return;
        setLength(rate);
        rising_ = true;
        upAt_ = 0;
        sounding_ = false;
    }

    // Audio thread: nothing that this clock is for runs any more.
    void idle() noexcept SUPPLE_RT { cutPending_ = sounding_ = decaying_ = rising_ = false; }

    // Audio thread: the gains of the next `frames` (1 to most()) frames. The
    // first `valid` are program audio the transport plays; the rest are not
    // (pre-roll, a gap, a count-in's hold, stopped output) and pass at full
    // gain under the decay. `rate`: the device's, for a fade begun here. The
    // window lasts until the next call.
    const CutWindow& window(std::uint32_t frames, std::uint32_t valid,
                            double rate) noexcept SUPPLE_RT {
        window_ = {.down = down_.data(), .up = up_.data(), .split = frames};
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
        if (window_.fades) fill(0, valid, true);
        if (valid > 0) sounding_ = true;
        if (stops) {
            begin(rate);  // the program stops here
            window_.split = valid;
            window_.second = number_;
        }
        if (window_.fades) fill(valid, frames - valid, false);
        return window_;
    }

  private:
    // A fade under way: the decay, or a rise that has begun (a rise still
    // waiting for program audio shapes nothing yet).
    bool fading() const noexcept SUPPLE_RT { return decaying_ || (rising_ && upAt_ > 0); }

    void setLength(double rate) noexcept SUPPLE_RT {
        const double frames = rate * kSeconds + 0.5;
        length_ =
            frames >= 1.0
                ? static_cast<std::uint32_t>(std::min(frames, static_cast<double>(kMaxLength)))
                : 1u;
        scale_ = static_cast<float>(kSegments) / static_cast<float>(length_);
    }

    // The program stopped after the last frame: that decays, and the next
    // program audio rises.
    void begin(double rate) noexcept SUPPLE_RT {
        setLength(rate);
        number_ += 2;
        downAt_ = upAt_ = 0;
        decaying_ = rising_ = true;
        sounding_ = false;
    }

    // The curve at j / length_ (0 at 0, 1 at length_).
    float gain(std::uint32_t j) const noexcept SUPPLE_RT {
        const float f = std::min(static_cast<float>(j) * scale_, static_cast<float>(kSegments));
        const auto i = std::min(static_cast<std::uint32_t>(f), kSegments - 1);
        const float frac = f - static_cast<float>(i);
        return curve_[i] + (curve_[i + 1] - curve_[i]) * frac;
    }

    // `n` frames' gains from frame `at`. `valid`: whether the rise applies.
    void fill(std::uint32_t at, std::uint32_t n, bool valid) noexcept SUPPLE_RT {
        const std::uint32_t down = decaying_ ? std::min(n, length_ - downAt_) : 0;
        for (std::uint32_t i = 0; i < down; ++i) down_[at + i] = gain(length_ - 1 - downAt_ - i);
        std::fill(down_.begin() + at + down, down_.begin() + at + n, 0.0f);
        downAt_ += down;
        decaying_ = decaying_ && downAt_ < length_;
        const std::uint32_t up = valid && rising_ ? std::min(n, length_ - upAt_) : 0;
        for (std::uint32_t i = 0; i < up; ++i) up_[at + i] = gain(upAt_ + i + 1);
        std::fill(up_.begin() + at + up, up_.begin() + at + n, 1.0f);
        upAt_ += up;
        rising_ = rising_ && upAt_ < length_;
    }

    std::array<float, kSegments + 1> curve_{};
    std::vector<float> down_, up_;
    CutWindow window_;
    std::uint64_t number_ = 0;  // of the last fade begun
    std::uint32_t length_ = 1, downAt_ = 0, upAt_ = 0;
    float scale_ = static_cast<float>(kSegments);
    bool enabled_ = false;
    bool cutPending_ = false;
    bool sounding_ = false;  // the last frame of the last window was program audio
    bool decaying_ = false;  // the held sample decays (downAt_ of length_ frames done)
    bool rising_ = false;    // the next program audio rises (upAt_ of length_ done)
};

// The device's channels, faded at cuts on the finished output. Channels a
// monitored path reaches are left alone, because whoever plays into them would
// hear it, as are, while a fade runs, those any plan excluded since it began.
class DeviceSmoother {
  public:
    static constexpr std::uint32_t kChannels = 64;

    // Main thread, before the backend runs.
    void reset(bool enabled, std::uint32_t most) {
        fade_.reset(enabled, most);
        exclude_ = 0;
        tails_.fill({});
    }
    void cut() noexcept SUPPLE_RT { fade_.cut(); }
    void drop(double rate) noexcept SUPPLE_RT { fade_.drop(rate); }

    // Audio thread: the gains of the next part, for what the plan fades itself
    // (CutTail) and then for apply(). Null: the part is longer than a window.
    const CutWindow* window(std::uint32_t frames, std::uint32_t valid,
                            double rate) noexcept SUPPLE_RT {
        return frames <= fade_.most() ? &fade_.window(frames, valid, rate) : nullptr;
    }

    // Audio thread: shapes the `frames` frames at out[c] + offset of the
    // first `channels` device channels the executor has just written, except
    // those in `exclude` (bit c: channel c), with the window of this part.
    void apply(float* const* out, std::uint32_t channels, std::uint32_t offset,
               std::uint32_t frames, std::uint64_t exclude,
               const CutWindow& cut) noexcept SUPPLE_RT {
        if (frames == 0) return;
        // A plan can change the routing exactly at the cut. The held sample
        // belongs to the previous plan, so its monitored paths stay excluded
        // too. Otherwise disconnecting a monitor could replay its input.
        exclude_ = cut.continues ? exclude_ | exclude : exclude;
        for (std::uint32_t c = 0; c < std::min(channels, kChannels); ++c) {
            float* x = out[c] + offset;
            if (cut.fades && !((exclude_ >> c) & 1u))
                for (std::uint32_t i = 0; i < frames; ++i) x[i] = tails_[c].at(cut, i, x[i]);
            else
                tails_[c].last = x[frames - 1];
        }
    }

    // The same for a part no window was made for, of any length.
    void apply(float* const* out, std::uint32_t channels, std::uint32_t offset,
               std::uint32_t frames, std::uint32_t valid, std::uint64_t exclude,
               double rate) noexcept SUPPLE_RT {
        for (std::uint32_t done = 0; done < frames && fade_.most() > 0;) {
            const std::uint32_t k = std::min(frames - done, fade_.most());
            apply(out, channels, offset + done, k, exclude,
                  fade_.window(k, valid > done ? valid - done : 0, rate));
            done += k;
        }
    }

  private:
    CutFade fade_;
    std::array<CutTail, kChannels> tails_{};
    std::uint64_t exclude_ = 0;  // the channels left alone (a fade's union)
};

}  // namespace supple::engine::detail
