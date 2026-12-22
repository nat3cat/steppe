// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "measure.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>

namespace supple::dsp_commands::test {

double toDb(double amplitude) { return amplitude > 1e-10 ? 20.0 * std::log10(amplitude) : -200.0; }
double rounded(double v, int decimals) {
    const double scale = std::pow(10.0, decimals);
    return std::round(v * scale) / scale;
}

double maxStep(const audio::AudioData& audio) {
    double step = 0.0;
    for (const auto& ch : audio.channels)
        for (std::size_t i = 1; i < ch.size(); ++i)
            step = std::max(step,
                            std::abs(static_cast<double>(ch[i]) - static_cast<double>(ch[i - 1])));
    return step;
}

double windowRmsDb(const audio::AudioData& audio, std::size_t begin, std::size_t end) {
    double squares = 0.0;
    for (const auto& ch : audio.channels)
        for (std::size_t i = begin; i < std::min(end, ch.size()); ++i)
            squares += static_cast<double>(ch[i]) * static_cast<double>(ch[i]);
    const auto count = (end - begin) * audio.channels.size();
    return toDb(count ? std::sqrt(squares / static_cast<double>(count)) : 0.0);
}

std::optional<std::pair<double, double>> pitchOf(const std::vector<float>& x, std::size_t begin,
                                                 double rate) {
    constexpr std::size_t kWindow = 4096;
    const auto minLag = static_cast<std::size_t>(rate / 2000.0);
    const auto maxLag = static_cast<std::size_t>(rate / 40.0);
    if (begin + kWindow + maxLag + 2 > x.size()) return std::nullopt;
    std::vector<double> d(maxLag + 2, 0.0);
    double running = 0.0;
    d[0] = 1.0;
    for (std::size_t tau = 1; tau <= maxLag + 1; ++tau) {
        double sum = 0.0;
        for (std::size_t i = begin; i < begin + kWindow; ++i) {
            const double diff = static_cast<double>(x[i]) - static_cast<double>(x[i + tau]);
            sum += diff * diff;
        }
        running += sum;
        d[tau] = running > 0.0 ? sum * static_cast<double>(tau) / running : 1.0;
    }
    for (std::size_t tau = std::max<std::size_t>(minLag, 2); tau <= maxLag; ++tau) {
        if (d[tau] > 0.15) continue;
        while (tau + 1 <= maxLag && d[tau + 1] < d[tau]) ++tau;  // to the dip's bottom
        const double a = d[tau - 1], b = d[tau], c = d[tau + 1];
        const double denom = a - 2.0 * b + c;
        const double shift = denom > 0.0 ? 0.5 * (a - c) / denom : 0.0;
        return std::make_pair(rate / (static_cast<double>(tau) + shift), 1.0 - b);
    }
    return std::nullopt;
}

double toneAmplitude(const std::vector<float>& x, std::size_t begin, std::size_t end, double hz,
                     double rate) {
    if (end <= begin + 1) return 0.0;
    const double n = static_cast<double>(end - begin);
    std::complex<double> acc = 0.0;
    double weights = 0.0;
    for (std::size_t i = begin; i < end; ++i) {
        const double t = static_cast<double>(i - begin);
        const double w = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * t / (n - 1.0));
        acc += w * static_cast<double>(x[i]) *
               std::polar(1.0, -2.0 * std::numbers::pi * hz * static_cast<double>(i) / rate);
        weights += w;
    }
    return 2.0 * std::abs(acc) / weights;
}

}  // namespace supple::dsp_commands::test
