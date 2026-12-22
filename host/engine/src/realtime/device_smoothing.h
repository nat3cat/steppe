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

#include "realtime/sample_safety.h"
#include "supple/base/rt.h"

namespace supple::engine::detail {

// Where the transport cuts what the device's playback channels play (a stop,
// a pause, a seek or another new epoch while playing, a gap the renderer
// left), the callback holds the last program sample each channel delivered
// and lets it decay to silence over kSeconds under whatever plays next; the
// first valid program audio after the cut rises from silence over the same
// span, however many callbacks or parts of one the pre-roll or gap took. One
// raised cosine shapes both, tabled here off the audio path and read by
// linear interpolation for the device's rate. Nothing is shaped before the
// first cut (the first play after start()), nor across a loop wrap, a plan
// swap or playback that goes on. Channels a monitored path reaches are never
// shaped, nor while a fade runs those any plan excluded since it began.
// Callback-owned: the main thread calls reset() only while no callback runs.
class DeviceSmoother {
  public:
    static constexpr double kSeconds = 0.003;
    static constexpr std::uint32_t kChannels = 64;
    static constexpr std::uint32_t kSegments = 256;  // of the tabled curve
    static constexpr std::uint32_t kBlock = 64;      // frames whose gains are computed together
    static constexpr std::uint32_t kMaxLength = 1u << 16;

    DeviceSmoother() noexcept {  // main thread: the curve, 0 → 1
        for (std::uint32_t i = 0; i <= kSegments; ++i)
            curve_[i] = static_cast<float>(
                0.5 - 0.5 * std::cos(std::numbers::pi * static_cast<double>(i) / kSegments));
    }

    // Main thread, before the backend runs (Engine::start): nothing sounds,
    // nothing is pending.
    void reset(bool enabled) noexcept {
        enabled_ = enabled;
        cutPending_ = sounding_ = decaying_ = rising_ = false;
        length_ = 1;
        scale_ = static_cast<float>(kSegments);
        downAt_ = upAt_ = 0;
        exclude_ = 0;
        held_.fill(0.0f);
        last_.fill(0.0f);
    }

    // Audio thread: what plays from the next part on does not continue what
    // played (a new transport epoch). A cut while nothing sounds shapes
    // nothing.
    void cut() noexcept SUPPLE_RT { cutPending_ = enabled_; }

    // Audio thread: the device was silenced outright (a process error, a
    // callback longer than the plan's block). No decay goes on under the
    // silence; the program audio after it rises from silence.
    void drop(std::uint32_t channels, double rate) noexcept SUPPLE_RT {
        if (!enabled_) return;
        cutPending_ = false;
        if (sounding_) {
            setLength(rate);
            rising_ = true;
            upAt_ = 0;
            sounding_ = false;
        }
        decaying_ = false;
        std::fill_n(last_.begin(), std::min(channels, kChannels), 0.0f);
    }

    // Audio thread: shapes the `frames` frames at out[c] + offset of the
    // first `channels` device channels the executor has just written, except
    // those in `exclude` (bit c: channel c). The first `valid` frames are
    // program audio the transport plays; the rest are not (pre-roll, a gap,
    // a count-in's hold, stopped output) and pass at full gain under the
    // decay. `rate`: the device's, for a fade begun here.
    void apply(float* const* out, std::uint32_t channels, std::uint32_t offset,
               std::uint32_t frames, std::uint32_t valid, std::uint64_t exclude,
               double rate) noexcept SUPPLE_RT {
        if (!enabled_ || frames == 0) return;
        channels = std::min(channels, kChannels);
        valid = std::min(valid, frames);
        // A plan can change the routing exactly at the cut. The held sample
        // belongs to the previous plan, so its monitored paths stay excluded
        // too. Otherwise disconnecting a monitor could replay its input.
        const bool continuing = fading() || (sounding_ && (cutPending_ || valid == 0));
        exclude_ = continuing ? exclude_ | exclude : exclude;
        if (cutPending_) {
            cutPending_ = false;
            if (sounding_) begin(channels, rate);
        }
        if (valid > 0) {
            shape(out, channels, offset, valid, true);
            sounding_ = true;
            keep(out, channels, offset + valid - 1);
        }
        if (valid < frames) {
            if (sounding_) begin(channels, rate);  // the program stops here
            shape(out, channels, offset + valid, frames - valid, false);
            keep(out, channels, offset + frames - 1);
        }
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

    // The program stopped after the last frame kept: hold that, decay it, and
    // let the next program audio rise.
    void begin(std::uint32_t channels, double rate) noexcept SUPPLE_RT {
        setLength(rate);
        for (std::uint32_t c = 0; c < channels; ++c)
            held_[c] = nonFinite(last_[c]) ? 0.0f : last_[c];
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

    void keep(float* const* out, std::uint32_t channels, std::uint32_t at) noexcept SUPPLE_RT {
        for (std::uint32_t c = 0; c < channels; ++c) last_[c] = out[c][at];
    }

    // out = held × decay + out × rise, `valid`: whether the rise applies.
    void shape(float* const* out, std::uint32_t channels, std::uint32_t offset, std::uint32_t n,
               bool valid) noexcept SUPPLE_RT {
        const bool rise = valid && rising_;
        if (!decaying_ && !rise) return;
        std::array<float, kBlock> down{}, up{};
        for (std::uint32_t done = 0; done < n;) {
            const std::uint32_t m = std::min(n - done, kBlock);
            for (std::uint32_t i = 0; i < m; ++i) {
                const std::uint32_t d = downAt_ + i, u = upAt_ + i;
                down[i] = decaying_ && d < length_ ? gain(length_ - 1 - d) : 0.0f;
                up[i] = rise && u < length_ ? gain(u + 1) : 1.0f;
            }
            for (std::uint32_t c = 0; c < channels; ++c) {
                if ((exclude_ >> c) & 1u) continue;
                float* x = out[c] + offset + done;
                const float h = held_[c];
                for (std::uint32_t i = 0; i < m; ++i) x[i] = h * down[i] + x[i] * up[i];
            }
            if (decaying_) {
                downAt_ = std::min(downAt_ + m, length_);
                decaying_ = downAt_ < length_;
            }
            if (rise) {
                upAt_ = std::min(upAt_ + m, length_);
                rising_ = upAt_ < length_;
            }
            done += m;
            if (!decaying_ && !(rise && rising_)) break;  // the rest passes as it is
        }
    }

    std::array<float, kSegments + 1> curve_{};
    std::array<float, kChannels> held_{}, last_{};
    std::uint64_t exclude_ = 0;  // the channels left alone (a fade's union)
    std::uint32_t length_ = 1, downAt_ = 0, upAt_ = 0;
    float scale_ = static_cast<float>(kSegments);
    bool enabled_ = false;
    bool cutPending_ = false;
    bool sounding_ = false;  // the last frame shaped or kept was program audio
    bool decaying_ = false;  // held_ decays (downAt_ of length_ frames done)
    bool rising_ = false;    // the next program audio rises (upAt_ of length_ done)
};

}  // namespace supple::engine::detail
