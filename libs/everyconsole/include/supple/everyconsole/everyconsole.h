// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstdint>
#include "supple/base/rt.h"

// Selectable Airwindows console summing curves (ADR-0106): the six encode and
// decode algorithms of EveryConsole other than Console 9, which stays in
// libs/console9. Stateless curves apart from the dither streams: no filters,
// no sample rate, no allocation.
namespace supple::everyconsole {
enum class Algorithm : uint8_t {
    Original,    // EveryConsole 0/1: original ConsoleChannel / ConsoleBuss ("Retro")
    SinAsin,     // EveryConsole 2/3: sin() / asin() (Console 8, PurestConsole 1/2 core)
    Console6,    // Console6Channel / Console6Buss (the "Herbie" reformulation)
    Console7,    // EveryConsole 6/7: Spiral 80/20 and asin Spiral
    BShifty,     // EveryConsole 8/9 = PurestConsole3Channel / PurestConsole3Buss
    ConsoleZero  // EveryConsole 10/11: ConsoleZeroChannel / ConsoleZeroBuss
};
inline constexpr unsigned kAlgorithms = 6;

// Native is Airwindows' own curve and scaling, for the reference null tests.
// Unity is the host's: every encode and every decode has a small-signal slope
// of exactly one, so any encode → decode pair (matched, mismatched, or with
// Console 9 Unity or no console on the other side) is level-matched, and each
// stage's input clamp keeps hot sums bounded. See ADR-0106 for the curves.
enum class Staging : uint8_t { Native, Unity };

struct Seeds {
    uint32_t left = 16386, right = 16387;
    bool operator==(const Seeds&) const = default;
};
// Caller supplies a stable salt identifying strip/stage/send, independent of
// scheduling. Same derivation as console9::seedsFor.
Seeds seedsFor(uint64_t projectSeed, uint64_t salt) SUPPLE_RT;

// The bare curves for one finite sample: clamps, pre/post scales and the
// curve only (no gain, nonfinite policy, denormal guard or dither).
double encodeCurve(Algorithm algorithm, Staging staging, double x) SUPPLE_RT;
double decodeCurve(Algorithm algorithm, Staging staging, double x) SUPPLE_RT;

namespace detail {
template <bool Encode>
class Stage {
  public:
    // Algorithm and staging take effect at the next sample; neither touches
    // the dither streams. Defaults: Original, Native.
    void setAlgorithm(Algorithm algorithm) SUPPLE_RT;
    void setStaging(Staging staging) SUPPLE_RT;
    Algorithm algorithm() const SUPPLE_RT { return algorithm_; }
    Staging staging() const SUPPLE_RT { return staging_; }
    // Restart the dither streams; seed words below 16386 are clamped.
    void reset(Seeds seeds) SUPPLE_RT;
    // Continue `old`'s dither streams (a rebuilt or re-selected stage picks up
    // where the stage it replaces left off). Keeps this stage's algorithm and
    // staging.
    void carry(const Stage& old) SUPPLE_RT { streams_ = old.streams_; }
    // The current stream words (what carry() copies).
    Seeds streams() const SUPPLE_RT { return streams_; }

    // One stereo sample. `gain` is clamped to [0,4] (NaN is 0). An encode
    // multiplies it before its curve, as console9::Channel's Unity staging
    // does (a fader feeding the encode); a decode multiplies it after its
    // curve, so the default 1.0 is the neutral decode. Inputs are read before
    // outputs are written; in place is fine. Nonfinite input is treated as 0.
    void sample(float inL, float inR, float& outL, float& outR, double gain = 1.0) SUPPLE_RT;
    void sample(double inL, double inR, double& outL, double& outR, double gain = 1.0) SUPPLE_RT;
    // Stereo blocks with a constant gain; same per-sample result as sample(),
    // so partitioning never changes output. Mono: pass one pointer twice.
    void process(const float* const* in, float* const* out, uint32_t frames,
                 double gain = 1.0) SUPPLE_RT;
    void process(const double* const* in, double* const* out, uint32_t frames,
                 double gain = 1.0) SUPPLE_RT;

  private:
    template <class T>
    void dispatch(const T* inL, const T* inR, T* outL, T* outR, uint32_t frames, double gain);
    template <class T, Algorithm A, Staging S>
    void render(const T* inL, const T* inR, T* outL, T* outR, uint32_t frames, double gain);
    Seeds streams_{};
    Algorithm algorithm_ = Algorithm::Original;
    Staging staging_ = Staging::Native;
};
}  // namespace detail

using Encode = detail::Stage<true>;
using Decode = detail::Stage<false>;
}  // namespace supple::everyconsole
