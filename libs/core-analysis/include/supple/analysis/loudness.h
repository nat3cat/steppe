// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "supple/base/rt.h"
#include "supple/dsp/dsp.h"

namespace supple::analysis {
enum class Layout : std::uint8_t { Mono, Stereo, Surround50, Surround51 };
struct Signal {
    std::span<const float* const> channels;
    std::int64_t frames = 0;
    double sampleRate = 48000.0;
    Layout layout = Layout::Stereo;
};

// The layout audio of so many channels is taken to have (WAV order), if any.
std::optional<Layout> layoutOf(std::size_t channels);

class LoudnessMeter {
  public:
    enum class Mode { Exact, Histogram };
    void prepare(double sampleRate, Layout layout, Mode mode, double maxSeconds = 0);
    // Exact keeps every window of so many seconds (from prepare's reset); what it
    // has measured stays. Allocates.
    void reserve(double maxSeconds);
    void reset() SUPPLE_RT;
    void process(std::span<const float* const> channels, int frames) SUPPLE_RT;
    double momentary() const { return momentary_; }
    double shortTerm() const { return shortTerm_; }
    double integrated() const;
    double loudnessRange() const;
    double maxMomentary() const;
    double maxShortTerm() const;
    double truePeak() const;
    double samplePeak() const;
    std::size_t blockCount() const { return blocks_.size; }

  private:
    static constexpr int kBins = 15001;  // 0.01-LU bins from -120 to +30 LUFS
    // Exact stores one energy per window. Histogram sums them per bin,
    // with a matching count. Both are sized in prepare().
    struct Series {
        std::vector<double> energies;
        std::vector<std::uint32_t> counts;
        std::size_t size = 0;
    };
    struct Gated {
        double energy = 0;
        std::size_t count = 0;
    };
    static double loudness(double energy);
    static int bin(double loudness);
    void add(Series& series, double energy, double lu) SUPPLE_RT;
    Gated gated(const Series& series, double gate) const;
    int channels_ = 0, factor_ = 1;
    int hop_ = 0, window400_ = 0, window3_ = 0;
    Mode mode_ = Mode::Histogram;
    std::array<double, 6> weights_{};
    std::array<dsp::BiquadFilter, 6> shelf_, highpass_;
    std::array<dsp::PolyphaseUpsampler, 6> oversamplers_;
    std::vector<double> ring_;
    Series blocks_, shortTerms_;
    std::uint64_t samples_ = 0;
    double sum400_ = 0, sum3_ = 0;
    double momentary_ = -__builtin_huge_val(), shortTerm_ = -__builtin_huge_val();
    double maxMomentaryEnergy_ = 0, maxShortEnergy_ = 0;
    double peak_ = 0, samplePeak_ = 0;
};
}  // namespace supple::analysis
