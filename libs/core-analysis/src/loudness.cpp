// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include "supple/analysis/loudness.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

#include "measure.h"

namespace supple::analysis {
namespace {
constexpr double negInf = -std::numeric_limits<double>::infinity();
constexpr double offset = -0.691;
// How many loudness windows begin in so long.
std::size_t windows(double seconds) {
    return static_cast<std::size_t>(std::ceil(seconds * 10)) + 40;
}
}  // namespace

std::size_t channelsOf(Layout layout) {
    switch (layout) {
        case Layout::Mono:
            return 1;
        case Layout::Stereo:
            return 2;
        case Layout::Surround50:
            return 5;
        case Layout::Surround51:
            return 6;
    }
    return 0;
}
std::optional<Layout> layoutOf(std::size_t channels) {
    for (const Layout layout :
         {Layout::Mono, Layout::Stereo, Layout::Surround50, Layout::Surround51})
        if (channelsOf(layout) == channels) return layout;
    return std::nullopt;
}

double LoudnessMeter::loudness(double energy) {
    return energy > 0 ? offset + 10 * std::log10(energy) : negInf;
}
int LoudnessMeter::bin(double lu) {
    return static_cast<int>(
        std::clamp(std::floor((lu + 120) * 100 + 0.5), 0.0, static_cast<double>(kBins - 1)));
}
void LoudnessMeter::prepare(double sampleRate, Layout layout, Mode mode, double maxSeconds) {
    channels_ = static_cast<int>(channelsOf(layout));
    hop_ = static_cast<int>(std::llround(sampleRate * 0.1));
    window400_ = hop_ * 4;
    window3_ = hop_ * 30;
    factor_ = sampleRate <= 48000 ? 4 : (sampleRate <= 96000 ? 2 : 1);
    ring_.resize(static_cast<std::size_t>(window3_));
    const auto capacity =
        mode == Mode::Histogram ? kBins : windows(maxSeconds > 0 ? maxSeconds : 600);
    for (Series* series : {&blocks_, &shortTerms_}) {
        if (mode != mode_) *series = Series{};
        series->energies.resize(capacity);
        if (mode == Mode::Histogram) series->counts.resize(kBins);
    }
    mode_ = mode;
    weights_ = {1, 1, 1, 1.41, 1.41, 0};
    if (layout == Layout::Surround51) weights_ = {1, 1, 1, 0, 1.41, 1.41};
    if (layout == Layout::Mono || layout == Layout::Stereo) weights_ = {1, 1, 0, 0, 0, 0};
    for (int c = 0; c < channels_; ++c) {
        shelf_[static_cast<std::size_t>(c)].set(dsp::kShelf(sampleRate));
        highpass_[static_cast<std::size_t>(c)].set(dsp::kHighpass(sampleRate));
        oversamplers_[static_cast<std::size_t>(c)].prepare(factor_);
    }
    reset();
}
void LoudnessMeter::reserve(double maxSeconds) {
    if (mode_ != Mode::Exact) return;
    for (Series* series : {&blocks_, &shortTerms_})
        series->energies.resize(std::max(series->energies.size(), windows(maxSeconds)));
}
void LoudnessMeter::reset() SUPPLE_RT {
    for (auto& f : shelf_) f.reset();
    for (auto& f : highpass_) f.reset();
    for (auto& f : oversamplers_) f.reset();
    std::fill(ring_.begin(), ring_.end(), 0);
    for (Series* series : {&blocks_, &shortTerms_}) {
        if (mode_ == Mode::Histogram) {
            std::fill(series->energies.begin(), series->energies.end(), 0.0);
            std::fill(series->counts.begin(), series->counts.end(), 0u);
        }
        series->size = 0;
    }
    samples_ = 0;
    sum400_ = sum3_ = peak_ = samplePeak_ = 0;
    momentary_ = shortTerm_ = negInf;
    maxMomentaryEnergy_ = maxShortEnergy_ = 0;
}
void LoudnessMeter::process(std::span<const float* const> input, int frames) SUPPLE_RT {
    if (ring_.empty() || input.size() < static_cast<std::size_t>(channels_) || frames <= 0) return;
    dsp::DenormalGuard guard;
    std::array<double, 4> phases{};
    for (int i = 0; i < frames; ++i) {
        double energy = 0;
        for (int c = 0; c < channels_; ++c) {
            const float x = input[static_cast<std::size_t>(c)][i];
            samplePeak_ = std::max(samplePeak_, std::abs(static_cast<double>(x)));
            peak_ = std::max(peak_, std::abs(static_cast<double>(x)));
            if (factor_ > 1) {
                oversamplers_[static_cast<std::size_t>(c)].process(
                    x, std::span<double>(phases).first(static_cast<std::size_t>(factor_)));
                for (int p = 0; p < factor_; ++p)
                    peak_ = std::max(peak_, std::abs(phases[static_cast<std::size_t>(p)]));
            }
            if (weights_[static_cast<std::size_t>(c)] != 0) {
                const double y = highpass_[static_cast<std::size_t>(c)].process(
                    shelf_[static_cast<std::size_t>(c)].process(static_cast<double>(x)));
                energy += weights_[static_cast<std::size_t>(c)] * y * y;
            }
        }
        const std::size_t pos = static_cast<std::size_t>(samples_ % ring_.size());
        sum400_ += energy;
        if (samples_ >= static_cast<std::uint64_t>(window400_)) {
            const auto old = (samples_ - static_cast<std::uint64_t>(window400_)) % ring_.size();
            sum400_ -= ring_[static_cast<std::size_t>(old)];
        }
        sum3_ += energy;
        if (samples_ >= static_cast<std::uint64_t>(window3_)) sum3_ -= ring_[pos];
        ring_[pos] = energy;
        ++samples_;
        if (samples_ >= static_cast<std::uint64_t>(window400_))
            maxMomentaryEnergy_ = std::max(maxMomentaryEnergy_, sum400_ / window400_);
        if (samples_ >= static_cast<std::uint64_t>(window3_))
            maxShortEnergy_ = std::max(maxShortEnergy_, sum3_ / window3_);
        if (samples_ % static_cast<std::uint64_t>(hop_) != 0) continue;
        if (samples_ >= static_cast<std::uint64_t>(window400_)) {
            const double e = std::max(0.0, sum400_) / window400_;
            momentary_ = loudness(e);
            add(blocks_, e, momentary_);
        }
        if (samples_ >= static_cast<std::uint64_t>(window3_)) {
            const double e = std::max(0.0, sum3_) / window3_;
            shortTerm_ = loudness(e);
            add(shortTerms_, e, shortTerm_);
        }
    }
}
void LoudnessMeter::add(Series& series, double energy, double lu) SUPPLE_RT {
    if (mode_ == Mode::Exact) {
        if (series.size < series.energies.size()) series.energies[series.size++] = energy;
        return;
    }
    if (lu >= -70) {
        const auto b = static_cast<std::size_t>(bin(lu));
        ++series.counts[b];
        series.energies[b] += energy;
    }
    ++series.size;
}
// Energy sum and count of the entries that pass the -70 LUFS absolute gate and
// `gate`. Histogram bins hold only absolute-gated entries and are gated by their
// mean energy, so `gate = -inf` sums every bin.
LoudnessMeter::Gated LoudnessMeter::gated(const Series& series, double gate) const {
    Gated result;
    if (mode_ == Mode::Exact) {
        for (std::size_t i = 0; i < series.size; ++i) {
            const double lu = loudness(series.energies[i]);
            if (lu >= -70 && lu >= gate) {
                result.energy += series.energies[i];
                ++result.count;
            }
        }
    } else {
        for (std::size_t b = 0; b < series.counts.size(); ++b)
            if (series.counts[b] &&
                (gate == negInf || loudness(series.energies[b] / series.counts[b]) >= gate)) {
                result.energy += series.energies[b];
                result.count += series.counts[b];
            }
    }
    return result;
}
double LoudnessMeter::integrated() const {
    const Gated absolute = gated(blocks_, negInf);
    if (!absolute.count) return negInf;
    const Gated relative = gated(blocks_, loudness(absolute.energy / absolute.count) - 10);
    return relative.count ? loudness(relative.energy / relative.count) : negInf;
}
double LoudnessMeter::loudnessRange() const {
    const Gated absolute = gated(shortTerms_, negInf);
    if (!absolute.count) return negInf;
    const double gate = loudness(absolute.energy / absolute.count) - 20;
    if (mode_ == Mode::Exact) {
        std::vector<double> values;
        values.reserve(shortTerms_.size);
        for (std::size_t i = 0; i < shortTerms_.size; ++i) {
            const double lu = loudness(shortTerms_.energies[i]);
            if (lu >= -70 && lu >= gate) values.push_back(lu);
        }
        if (values.empty()) return negInf;
        std::sort(values.begin(), values.end());
        auto percentile = [&](double p) {
            return values[static_cast<std::size_t>(std::llround((values.size() - 1) * p))];
        };
        return percentile(0.95) - percentile(0.10);
    }
    // Bin levels rise with the index, so the bins at or above the gate are a suffix.
    const auto& counts = shortTerms_.counts;
    const auto level = [](std::size_t b) { return -120.0 + static_cast<double>(b) * 0.01; };
    std::size_t first = 0;
    while (first < counts.size() && level(first) < gate - 0.005) ++first;
    std::size_t total = 0;
    for (std::size_t b = first; b < counts.size(); ++b) total += counts[b];
    if (!total) return negInf;
    auto percentile = [&](double p) {
        const auto target = static_cast<std::size_t>(std::llround((total - 1) * p));
        std::size_t cumulative = 0;
        for (std::size_t b = first; b < counts.size(); ++b) {
            cumulative += counts[b];
            if (cumulative > target) return level(b);
        }
        return 30.0;
    };
    return percentile(0.95) - percentile(0.10);
}
double LoudnessMeter::maxMomentary() const { return loudness(maxMomentaryEnergy_); }
double LoudnessMeter::maxShortTerm() const { return loudness(maxShortEnergy_); }
double LoudnessMeter::truePeak() const { return peak_ > 0 ? 20 * std::log10(peak_) : negInf; }
double LoudnessMeter::samplePeak() const {
    return samplePeak_ > 0 ? 20 * std::log10(samplePeak_) : negInf;
}

Status LoudnessSink::begin(double sampleRate, std::size_t channels, std::int64_t atMost) {
    if (!layout_) layout_ = layoutOf(channels);
    if (auto shape = validate(sampleRate, channels, layout_); !shape) return shape;
    report_ = {};
    channels_ = channels;
    sampleRate_ = sampleRate;
    hop_ = std::llround(sampleRate * 0.1);
    frames_ = 0;
    room_ = std::max<std::int64_t>(atMost, 600 * std::llround(sampleRate));
    meter_.prepare(sampleRate, *layout_, LoudnessMeter::Mode::Exact,
                   static_cast<double>(room_) / sampleRate + 1.0);
    return {};
}

Status LoudnessSink::write(const float* const* in, std::size_t count) {
    if (auto numbers = finite(in, channels_, count); !numbers) return numbers;
    const std::int64_t end = frames_ + static_cast<std::int64_t>(count);
    if (end > room_) {
        room_ = std::max(end, 2 * room_);
        meter_.reserve(static_cast<double>(room_) / sampleRate_ + 1.0);
    }
    std::vector<const float*> at(in, in + channels_);
    while (frames_ < end) {
        const std::int64_t run = std::min(hop_ - frames_ % hop_, end - frames_);
        meter_.process(at, static_cast<int>(run));
        for (const float*& channel : at) channel += run;
        frames_ += run;
        if (frames_ % hop_ == 0) {
            report_.momentary.push_back(meter_.momentary());
            report_.shortTerm.push_back(meter_.shortTerm());
        }
    }
    return {};
}

LoudnessReport LoudnessSink::report() {
    LoudnessReport r = std::move(report_);
    if (hop_ && frames_ % hop_) {
        r.momentary.push_back(meter_.momentary());
        r.shortTerm.push_back(meter_.shortTerm());
    }
    r.integrated = meter_.integrated();
    r.lra = meter_.loudnessRange();
    r.maxMomentary = meter_.maxMomentary();
    r.maxShortTerm = meter_.maxShortTerm();
    // Drain the 32-tap true-peak interpolator after capturing loudness, so
    // the final samples' peaks are included without extending the program.
    const std::array<float, 32> silence{};
    const std::vector<const float*> tail(channels_, silence.data());
    meter_.process(tail, static_cast<int>(silence.size()));
    r.truePeak = meter_.truePeak();
    r.samplePeak = meter_.samplePeak();
    r.plr = r.truePeak - r.integrated;
    return r;
}

Result<LoudnessReport> loudnessOf(FrameSource& s, Layout layout) {
    LoudnessSink meter(layout);
    if (auto heard = copyFrames(s, meter); !heard) return std::move(heard).error();
    return meter.report();
}

}  // namespace supple::analysis
