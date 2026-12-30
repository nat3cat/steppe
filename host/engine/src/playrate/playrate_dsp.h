// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "supple/base/rt.h"

namespace supple::engine::detail {

inline constexpr int kRateQuantum = 64;
// How far from the place it plays a TapeReader hears its source, in frames of it.
inline constexpr int kTapeReach = 128;
// Rounding allowed past [.25, 4] on each frame's source increment: 1/16 of a
// tape coefficient phase. A clock step rounds by half an ulp of the timeline,
// and a source position taken from an absolute project position (minus a clip
// start, plus an integer offset) by about two more. That stays within it below
// 2^35 frames (two days at 192 kHz). 64 frames of it, 2^-8, still read at most
// 257 source frames per quantum.
inline constexpr double kRateSlack = 1. / 16384;

// Fractional timeline samples, distinct from device/stream frames. Advance
// once per device sample, regardless of how callers partition their buffers.
// An authored envelope replaces the scalar (and never acquires its ramp).
//
// A scalar ramps linearly from `from` to `target`. With smoothing (live knob
// moves), the scalar instead follows that ramp through a one-pole low-pass
// of `smoothing` frames: a continuous chain of ramps comes out with a
// continuous slope too, so a knob's steps leave no corners in the pitch.
class PlayrateClock {
  public:
    struct State {
        double timeline = 0, scalar = 1, from = 1, target = 1;
        std::uint32_t rampFrames = 0, rampAt = 0, waitFrames = 0, smoothing = 0;
    };
    State state() const SUPPLE_RT {
        return {timeline_, scalar_, from_, target_, rampFrames_, rampAt_, waitFrames_, smoothing_};
    }
    void restore(State state) SUPPLE_RT {
        timeline_ = state.timeline;
        scalar_ = state.scalar;
        from_ = state.from;
        target_ = state.target;
        rampFrames_ = state.rampFrames;
        rampAt_ = state.rampAt;
        waitFrames_ = state.waitFrames;
        smoothing_ = state.smoothing;
    }
    using Envelope = double (*)(const void*, double) noexcept;
    void reset(double timeline, double rate) SUPPLE_RT;
    // `smoothing` 0: the scalar is the ramp itself.
    void setRate(double rate, std::uint32_t rampFrames, std::uint32_t smoothing = 0) SUPPLE_RT;
    // Holds `from` for `waitFrames`, then ramps to `rate` (smoothed as setRate).
    void transition(double rate, double from, std::uint32_t rampFrames, std::uint32_t waitFrames,
                    std::uint32_t smoothing = 0) SUPPLE_RT;
    void setEnvelope(Envelope envelope, const void* context) SUPPLE_RT;
    double timeline() const SUPPLE_RT { return timeline_; }
    double rate() const SUPPLE_RT;
    // Writes the boundary BEFORE each frame, then the final boundary.
    void advance(std::span<double> boundaries) SUPPLE_RT;
    // First device boundary reaching a timeline point; size() means beyond it.
    static std::size_t crossing(std::span<const double> boundaries, double timeline) SUPPLE_RT;

  private:
    double ramped() const SUPPLE_RT;  // the linear ramp's value now
    double timeline_ = 0, scalar_ = 1, from_ = 1, target_ = 1;
    std::uint32_t rampFrames_ = 0, rampAt_ = 0, waitFrames_ = 0, smoothing_ = 0;
    Envelope envelope_ = nullptr;
    const void* context_ = nullptr;
};

// A reader supplies decoded source frames (zero outside the file, wrapping
// inside the reader when the take loops). Neither reader nor converter owns
// files or touches the media cache. Stereo phase/consumption is always linked.
struct RateSource {
    // Return a stable contiguous span when available, otherwise fill scratch
    // (padding/wrapping at file boundaries). One indirect call per channel
    // per quantum, never per tap or source frame.
    using Fetch = const float* (*)(const void*, std::size_t channel, std::int64_t first,
                                   std::span<float> scratch) noexcept;
    const void* context = nullptr;
    Fetch fetch = nullptr;
    std::size_t channels = 0;
};

// Any channel count; one shared phase and cutoff trajectory. Scratch is sized
// before publication. positions contains 65 monotonically increasing source
// boundaries, each increment in [.25,4] give or take kRateSlack. Output is 64
// frames per channel.
class TapeReader {
  public:
    explicit TapeReader(std::size_t channels);
    bool process(RateSource source, std::span<const double, kRateQuantum + 1> positions,
                 std::span<float* const> output) SUPPLE_RT;

  private:
    const float* coefficients_;  // immutable table shared by all readers, built before publication
    std::size_t channels_;
    std::vector<float> scratch_;
};

// Signalsmith wrapper with fixed 64-output-frame calls and explicit reseeding.
// Construction/configuration is control-thread only. Seek/priming/processing
// reuse all storage. Priming is cooperative: each prime() discards at most
// `quanta` canonical blocks, allowing a callback-owned source to spread work.
// Each hop's FFT work is spread over its first 10 ms of whole calls, included in
// lookahead(); after one computed hop over exact-zero input, the following
// such hops skip their FFTs with an identical result.
// The owner chooses the transition boundary AFTER ready(), and crossfades
// there. It must not publish incomplete output as stretched audio.
class StretchReader {
  public:
    explicit StretchReader(double sampleRate, std::size_t channels = 2);
    ~StretchReader();
    StretchReader(StretchReader&&) noexcept;
    StretchReader& operator=(StretchReader&&) noexcept;
    StretchReader(const StretchReader&) = delete;
    StretchReader& operator=(const StretchReader&) = delete;

    void seek(RateSource source, double position, double rate) SUPPLE_RT;
    void prime(RateSource source, std::uint32_t quanta) SUPPLE_RT;
    bool primeTo(RateSource source, double end) SUPPLE_RT;
    bool ready() const SUPPLE_RT;
    int analysisLookahead() const SUPPLE_RT;  // source frames
    int lookahead() const SUPPLE_RT;          // device frames
    double inputPosition() const SUPPLE_RT;
    // The source it goes on with counts its frames from `by` further back.
    void moveInput(std::int64_t by) SUPPLE_RT;
    // end is timeline(quantum end + lookahead()) + analysisLookahead(), in
    // source frames. It must advance by 16..256 source frames, give or take
    // kRateQuantum * kRateSlack (likewise primeTo's).
    // Returns false (without advancing state) if the trajectory violates that
    // bound, e.g. a loop discontinuity requiring seek(). Output is always 64.
    bool process(RateSource source, double end, std::span<float* const> output) SUPPLE_RT;

  private:
    struct State;
    std::unique_ptr<State> state_;
};

}  // namespace supple::engine::detail
