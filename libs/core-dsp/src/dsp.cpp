// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include "supple/dsp/dsp.h"

#include "supple/dsp/kernels.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <tuple>

#if defined(__SSE2__) || defined(_M_X64)
#include <xmmintrin.h>
#endif

// GCC 16 can't prove that the prime factor passed to pocketfft's passg is
// nonzero, so it diagnoses the zero-size array path when inlining the FFT.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wnull-dereference"
#endif
#include <pocketfft_hdronly.h>
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

namespace supple::dsp {
namespace {
constexpr double pi = std::numbers::pi;
}  // namespace

Coefficients kShelf(double fs) {
    constexpr double f = 1681.974450955533, q = 0.7071752369554196;
    constexpr double gain = 3.999843853973347;
    const double vh = std::pow(10.0, gain / 20.0);
    const double vb = std::pow(vh, 0.4996667741545416);
    const double k = std::tan(pi * f / fs), k2 = k * k, d = 1 + k / q + k2;
    return {(vh + vb * k / q + k2) / d, 2 * (k2 - vh) / d, (vh - vb * k / q + k2) / d,
            2 * (k2 - 1) / d, (1 - k / q + k2) / d};
}
Coefficients kHighpass(double fs) {
    constexpr double f = 38.13547087602444, q = 0.5003270373238773;
    const double k = std::tan(pi * f / fs), d = 1 + k / q + k * k;
    // BS.1770 publishes the numerator 1, -2, 1, not divided by d.
    return {1, -2, 1, 2 * (k * k - 1) / d, (1 - k / q + k * k) / d};
}

void PolyphaseUpsampler::prepare(int factor) {
    factor_ = std::max(1, factor);
    const auto phases = static_cast<std::size_t>(factor_);
    coefficients_.resize(phases * delay_.size());
    std::array<double, std::tuple_size_v<decltype(delay_)>> window{}, taps{};
    for (std::size_t tap = 0; tap < window.size(); ++tap)
        window[tap] = kernel::kaiser(tap, window.size(), 8.6);
    for (std::size_t phase = 0; phase < phases; ++phase) {
        kernel::windowedSinc(taps, window, 15.5, static_cast<double>(phase) / factor_, 0.94);
        // Tap-major, so adjacent phases of one tap are contiguous for process().
        for (std::size_t tap = 0; tap < taps.size(); ++tap)
            coefficients_[tap * phases + phase] = taps[tap];
    }
    reset();
}
void PolyphaseUpsampler::reset() SUPPLE_RT {
    delay_.fill(0);
    head_ = 0;
}
void PolyphaseUpsampler::process(float input, std::span<double> output) SUPPLE_RT {
    const auto phases = static_cast<std::size_t>(factor_);
    if (coefficients_.empty() || output.size() < phases) return;
    delay_[head_] = static_cast<double>(input);
    // The 4x and 2x true-peak filters read each sample once. Adjacent
    // phases vectorize together, with the same tap order in every lane.
    std::size_t phase = 0;
    auto interpolate = [&](auto sum) SUPPLE_RT {
        for (std::size_t tap = 0; tap < delay_.size(); ++tap) {
            const double x = delay_[(head_ + delay_.size() - tap) % delay_.size()];
            const double* h = coefficients_.data() + tap * phases + phase;
            for (std::size_t i = 0; i < sum.size(); ++i) sum[i] += h[i] * x;
        }
        std::copy(sum.begin(), sum.end(), output.data() + phase);
        phase += sum.size();
    };
    while (phases - phase >= 4) interpolate(std::array<double, 4>{});
    if (phases - phase >= 2) interpolate(std::array<double, 2>{});
    if (phase < phases) interpolate(std::array<double, 1>{});
    head_ = (head_ + 1) % delay_.size();
}
std::vector<float> resample(std::span<const float> input, double sourceRate, double targetRate) {
    if (!std::isfinite(sourceRate) || !std::isfinite(targetRate) || sourceRate <= 0 ||
        targetRate <= 0 || input.empty())
        return {};
    const double rateRatio = targetRate / sourceRate;
    const double outputCount = input.size() * rateRatio;
    if (!std::isfinite(rateRatio) || rateRatio <= 0 || !std::isfinite(outputCount) ||
        outputCount >= static_cast<double>(std::numeric_limits<std::int64_t>::max()) ||
        outputCount >= static_cast<double>(std::vector<float>().max_size()))
        return {};
    const auto count = static_cast<std::size_t>(std::llround(outputCount));
    if (count == 0) return {};
    constexpr int phases = 2048;
    const double ratio = std::min(1.0, rateRatio);
    const int taps = static_cast<int>(std::min(4096.0, 2 * std::ceil(32 / ratio)));
    const int center = taps / 2 - 1;
    const double cutoff = 0.90 * ratio;
    std::vector<double> window(static_cast<std::size_t>(taps));
    for (int t = 0; t < taps; ++t)
        window[static_cast<std::size_t>(t)] = kernel::kaiser(t, taps, 10.5);
    std::vector<double> table(static_cast<std::size_t>(taps * phases));
    const auto width = static_cast<std::size_t>(taps);
    for (int p = 0; p < phases; ++p)
        kernel::windowedSinc(std::span(table).subspan(static_cast<std::size_t>(p) * width, width),
                             window, center, -(static_cast<double>(p) / phases), cutoff);
    std::vector<float> output(count);
    for (std::size_t i = 0; i < count; ++i) {
        const double position = i / rateRatio;
        const auto base = static_cast<std::int64_t>(std::floor(position));
        const int phase = std::min(phases - 1, static_cast<int>((position - base) * phases));
        double y = 0;
        for (int t = 0; t < taps; ++t) {
            const auto index = base + t - center;
            if (index >= 0 && static_cast<std::size_t>(index) < input.size())
                y += table[static_cast<std::size_t>(phase * taps + t)] *
                     static_cast<double>(input[static_cast<std::size_t>(index)]);
        }
        output[i] = static_cast<float>(y);
    }
    return output;
}
bool RealFft::forward(std::span<const double> input, std::span<std::complex<double>> output) {
    if (input.size() != size_ || output.size() < size_ / 2 + 1 || !size_) return false;
    try {
        pocketfft::r2c<double>({size_}, {sizeof(double)}, {sizeof(std::complex<double>)}, 0, true,
                               input.data(), output.data(), 1.0, 1);
        return true;
    } catch (...) {
        return false;
    }
}
bool RealFft::inverse(std::span<const std::complex<double>> input, std::span<double> output) {
    if (input.size() < size_ / 2 + 1 || output.size() != size_ || !size_) return false;
    try {
        pocketfft::c2r<double>({size_}, {sizeof(std::complex<double>)}, {sizeof(double)}, 0, false,
                               input.data(), output.data(), 1.0 / static_cast<double>(size_), 1);
        return true;
    } catch (...) {
        return false;
    }
}
DenormalGuard::DenormalGuard() SUPPLE_RT {
#if defined(__SSE2__) || defined(_M_X64)
    previous_ = _mm_getcsr();
    _mm_setcsr(static_cast<unsigned>(previous_) | 0x8040u);
#elif defined(__aarch64__)
    asm volatile("mrs %0, fpcr" : "=r"(previous_));
    const std::uint64_t flush = previous_ | (std::uint64_t{1} << 24);
    asm volatile("msr fpcr, %0" : : "r"(flush));
#endif
}
DenormalGuard::~DenormalGuard() SUPPLE_RT {
#if defined(__SSE2__) || defined(_M_X64)
    _mm_setcsr(static_cast<unsigned>(previous_));
#elif defined(__aarch64__)
    asm volatile("msr fpcr, %0" : : "r"(previous_));
#endif
}
}  // namespace supple::dsp
