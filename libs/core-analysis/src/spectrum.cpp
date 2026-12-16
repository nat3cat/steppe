// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// Per-window measurements used by scores. Keep partials and an interpretation
// of them separate, so a bell can keep its inharmonic overtones.
#include <supple/analysis/analysis.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <complex>
#include <numbers>

namespace supple::analysis {
namespace {
bool louder(Tone a, Tone b) {
    return a.amplitude != b.amplitude ? a.amplitude > b.amplitude : a.hz < b.hz;
}

// A single global noise floor admits almost everything in low-pass
// filtered noise. Check the neighbourhood of each peak too. Sample the
// band at a fixed number of positions so the cost stays independent of
// the FFT size. Keep these peaks in partials() for sound design.
double prominence(const std::vector<double>& power, double bin, double width) {
    const double radius = std::max(12 * width, .32 * bin);
    std::array<double, 65> band{};
    for (std::size_t i = 0; i < band.size(); ++i) {
        const double position = bin + (static_cast<double>(i) / 32 - 1) * radius;
        const double bound = static_cast<double>(power.size() - 1);
        const auto j =
            static_cast<std::size_t>(std::round(position < 0       ? -position
                                                : position > bound ? bound - (position - bound)
                                                                   : position));
        band[i] = power[j];
    }
    const auto median = band.begin() + 32;
    std::nth_element(band.begin(), median, band.end());
    return power[static_cast<std::size_t>(std::round(bin))] / std::max(*median, 1.e-100);
}

// Take only actual peaks as candidate fundamentals. Prefer the lower note
// in a harmonic series, but let an isolated strong octave stand on its own.
// This avoids inventing a common subharmonic under a chord.
std::vector<Tone> fundamentals(const std::vector<Tone>& peaks, double rms, double resolution,
                               const std::vector<double>& power, double step) {
    if (peaks.empty()) return {};
    const double floor = std::max(.12 * rms, .045 * peaks.front().amplitude);
    std::vector<Tone> candidates;
    bool pitched = false;
    for (auto p : peaks) {
        if (p.amplitude < floor || p.hz > 12543.854) continue;
        const double contrast = prominence(power, p.hz / step, resolution / step);
        // Require at least one clear tone. In a dense chord the other notes
        // themselves raise the local floor around a strong peak.
        if (contrast >= 28)
            pitched = true;
        else if (contrast < 8 || p.amplitude < .22 * peaks.front().amplitude)
            continue;
        // Several close sidebands from one vibrating note share a pitch.
        const auto nearby = std::find_if(candidates.begin(), candidates.end(), [&](Tone other) {
            return std::abs(other.hz - p.hz) < std::max(2.6 * resolution, .046 * p.hz);
        });
        if (nearby == candidates.end())
            candidates.push_back(p);
        else if (p.amplitude >= .5 * nearby->amplitude) {
            const double weight = p.amplitude / nearby->amplitude;
            nearby->hz = std::lerp(nearby->hz, p.hz, weight * weight / (1 + weight * weight));
        }
    }
    if (!pitched) return {};
    std::sort(candidates.begin(), candidates.end(), [](Tone a, Tone b) { return a.hz < b.hz; });
    auto matches = [&](Tone p, Tone base, int harmonic) {
        const double width = p.amplitude < base.amplitude * .4 ? 1.8 : .6;
        return std::abs(p.hz - base.hz * harmonic) <= std::max(width * resolution, .009 * p.hz);
    };
    const auto harmonic = [&](Tone p, int order) {
        double level = 0;
        for (const auto& q : peaks)
            if (matches(q, p, order)) level = std::max(level, q.amplitude);
        return level;
    };
    std::vector<Tone> notes;
    for (auto p : candidates) {
        bool overtone = false;
        for (auto base : notes) {
            const int ratio = static_cast<int>(std::round(p.hz / base.hz));
            if (ratio < 2 || ratio > 24 || !matches(p, base, ratio)) continue;
            // A new treble note can coincide with a high harmonic of the
            // bass. Keep it when it is unusually strong for its order and
            // starts a harmonic series of its own.
            if (ratio >= 3 && p.amplitude >= .9 * base.amplitude &&
                (ratio > 3 || harmonic(base, 2) < 1.2 * p.amplitude))
                continue;
            if (ratio == 2 && p.amplitude > base.amplitude && harmonic(p, 3) > .4 * p.amplitude)
                continue;
            if (ratio >= 4 && p.amplitude * ratio > 2.3 * base.amplitude &&
                (harmonic(p, 2) >= .25 * p.amplitude || harmonic(p, 3) >= .24 * p.amplitude))
                continue;
            if (p.amplitude < base.amplitude * .72 ||
                std::any_of(
                    candidates.begin(), candidates.end(),
                    [&](Tone q) {
                        const int other = static_cast<int>(std::round(q.hz / base.hz));
                        return other >= 2 && other <= 12 && other != ratio &&
                               matches(q, base, other) && q.amplitude >= .09 * p.amplitude;
                    })) {
                overtone = true;
                break;
            }
        }
        if (!overtone) notes.push_back(p);
    }
    std::sort(notes.begin(), notes.end(), louder);
    if (notes.size() > 16) notes.resize(16);
    return notes;
}
}  // namespace

Result<WindowSpectrum> windowSpectrum(const Signal& window) {
    if (window.frames < 0 || window.frames > static_cast<std::int64_t>(kSpectrumFrames))
        return Error("analysis.window", "spectrum window is out of range", "/frames",
                     "use a window of 0 to 131072 frames");
    if (!(window.sampleRate >= 8000 && window.sampleRate <= 384000))
        return Error("analysis.sample_rate", "unsupported sample rate", "/sample_rate",
                     "use a sample rate from 8000 to 384000 Hz");
    const auto channels = window.channels.size();
    if (!((channels == 1 && window.layout == Layout::Mono) ||
          (channels == 2 && window.layout == Layout::Stereo)))
        return Error("analysis.layout", "expected mono or stereo", "/channels",
                     "provide one or two channels and the matching layout");
    const auto n = static_cast<std::size_t>(window.frames);
    if (!n) return WindowSpectrum{};
    for (const auto* data : window.channels) {
        if (!data || !std::all_of(data, data + n, [](float x) { return std::isfinite(x); }))
            return Error("analysis.samples", "invalid audio in spectrum window", "/channels",
                         "provide finite samples on every channel");
    }
    if (n < 32) return WindowSpectrum{};
    // A Blackman taper suppresses side lobes that would otherwise masquerade
    // as quiet notes next to the loudest one. Zero padding makes a three-bin
    // interpolation accurate even when a note falls halfway between bins.
    const auto size = std::bit_ceil(2 * n);
    std::vector<double> weight(n), samples(size), power(size / 2 + 1);
    std::vector<std::complex<double>> bins(power.size());
    double area = 0, squares = 0, energy = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const double c = std::cos(2 * std::numbers::pi * i / (n - 1));
        const double w = .34 - .5 * c + .16 * c * c;
        weight[i] = w;
        area += w;
        squares += w * w;
    }
    dsp::RealFft fft;
    fft.prepare(size);
    for (const auto* data : window.channels) {
        double dc = 0;
        for (std::size_t i = 0; i < n; ++i) dc += static_cast<double>(data[i]) * weight[i];
        dc /= area;
        for (std::size_t i = 0; i < n; ++i) {
            const double v = (static_cast<double>(data[i]) - dc) * weight[i];
            samples[i] = v;
            energy += v * v;
        }
        if (!fft.forward(samples, bins))
            return Error("analysis.fft", "could not measure the spectrum", "/frames",
                         "use a shorter window");
        for (std::size_t i = 0; i < power.size(); ++i) power[i] += std::norm(bins[i]);
    }
    const auto rms = std::sqrt(energy / (channels * squares));
    if (rms < 1.e-5) return WindowSpectrum{};
    // Estimate the broadband floor from the median power, independently
    // of the loudest few bins. Aperiodic noise need not suggest a chord.
    auto median = samples.begin() + static_cast<std::ptrdiff_t>(power.size() / 2);
    const auto end = std::copy(power.begin(), power.end(), samples.begin());
    std::nth_element(samples.begin(), median, end);
    const double threshold =
        std::max(25. * *median, .000064 * *std::max_element(power.begin(), power.end()));
    const double resolution = window.sampleRate / n, step = window.sampleRate / size;
    std::vector<Tone> peaks;
    for (std::size_t i = 1; i + 1 < power.size(); ++i) {
        if (power[i] <= threshold || power[i] <= power[i - 1] || power[i] < power[i + 1]) continue;
        const double left = std::log(std::max(1.e-100, power[i - 1]));
        const double mid = std::log(power[i]);
        const double right = std::log(std::max(1.e-100, power[i + 1]));
        const double curvature = 2 * mid - left - right;
        const double offset = curvature > 0 ? .5 * (right - left) / curvature : 0;
        const double hz = (i + offset) * step;
        if (hz < std::max(18., 2 * resolution)) continue;
        const double top = mid + .25 * offset * (right - left);
        peaks.push_back({hz, 2 / area * std::sqrt(std::exp(top) / channels)});
    }
    if (peaks.size() > 64) {
        std::nth_element(peaks.begin(), peaks.begin() + 64, peaks.end(), louder);
        peaks.resize(64);
    }
    std::sort(peaks.begin(), peaks.end(), louder);
    auto notes = fundamentals(peaks, rms, resolution, power, step);
    return WindowSpectrum{std::move(peaks), std::move(notes)};
}

}  // namespace supple::analysis
