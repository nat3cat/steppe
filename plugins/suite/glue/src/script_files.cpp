// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include "supple/script_files.h"

#include <algorithm>
#include <cmath>
#include <numeric>

#include "dsp/Fir.h"

namespace supple::script::detail {
namespace {
// Match the framework's windowed sinc exactly. Only the window is shared
// across file loads. A conversion owns its bounded set of phase weights.
constexpr int kSteps = 8192;
const auto& kaiserWindow() {
    static const auto table = [] {
        std::vector<double> w(kSteps + 1);
        const double beta = dsp::kaiserBeta(100);
        for (int i = 0; i <= kSteps; ++i)
            w[static_cast<size_t>(i)] = dsp::kaiser(double(i) / kSteps, beta);
        return w;
    }();
    return table;
}
}  // namespace

dsp::AudioData resampleFile(const dsp::AudioData& in, double rate) {
    if (in.sampleRate == rate || !in.frames()) return in;
    const auto integral = [](double r) { return r >= 8000 && r <= 768000 && std::floor(r) == r; };
    if (!integral(rate) || !integral(in.sampleRate)) return dsp::resample(in, rate);

    const double ratio = rate / in.sampleRate;
    const double scale = std::min(1.0, ratio);
    const double bandwidth = 0.95 * scale;
    const double halfWidth = 0.5 * dsp::kaiserTaps(100, 0.05 * scale);
    const auto radius = static_cast<long long>(std::ceil(halfWidth));
    const auto width = static_cast<size_t>(2 * radius + 1);
    const size_t period = static_cast<size_t>(rate) /
                          std::gcd(static_cast<size_t>(in.sampleRate), static_cast<size_t>(rate));
    const auto frames = static_cast<size_t>(std::max(1.0, std::round(double(in.frames()) * ratio)));
    if (frames <= period || period > (4 * 1024 * 1024 / sizeof(double)) / width)
        return dsp::resample(in, rate);

    const auto& window = kaiserWindow();
    std::vector<double> phases(period, -1.0), weights(width * period);
    dsp::AudioData out;
    out.sampleRate = rate;
    out.channel.assign(in.channel.size(), std::vector<float>(frames));
    for (size_t n = 0; n < frames; ++n) {
        const double t = double(n) / ratio;
        const auto center = static_cast<long long>(t);
        const double phase = t - double(center);
        const auto slot = n % period;
        double* taps = weights.data() + slot * width;
        // Division can round successive occurrences of a rational phase
        // differently. A slot is a hint; never snap to the nearest phase.
        if (phases[slot] != phase) {
            phases[slot] = phase;
            for (long long k = -radius; k <= radius; ++k) {
                const double u = phase - double(k);
                const double a = std::abs(u) / halfWidth;
                double value = 0;
                if (a < 1.0) {
                    const double x = a * kSteps;
                    const auto i = static_cast<size_t>(x);
                    const double w = window[i] + (x - double(i)) * (window[i + 1] - window[i]);
                    value = bandwidth * dsp::sinc(bandwidth * u) * w;
                }
                taps[k + radius] = value;
            }
        }
        const auto first = std::max(0LL, static_cast<long long>(std::ceil(t - halfWidth)));
        const auto last = std::min(static_cast<long long>(in.frames()) - 1,
                                   static_cast<long long>(std::floor(t + halfWidth)));
        const double* w = taps + (first - center + radius);
        for (size_t c = 0; c < in.channel.size(); ++c) {
            const float* x = in.channel[c].data() + first;
            double sum = 0;
            for (long long i = 0; i <= last - first; ++i) sum += x[i] * w[i];
            out.channel[c][n] = static_cast<float>(sum);
        }
    }
    return out;
}
}  // namespace supple::script::detail
