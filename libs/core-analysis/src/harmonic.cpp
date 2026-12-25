// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Pitch and harmonics. The pitch is YIN's (de Cheveigné and Kawahara, 2002):
// the lag at which a frame differs least from itself, its cost over that of
// the shorter lags, and a confidence of one minus that.
#include <bit>

#include "measure.h"

namespace supple::analysis {

namespace {

std::string noteName(double hz) {
    static constexpr const char* names[] = {"C",  "C#", "D",  "D#", "E",  "F",
                                            "F#", "G",  "G#", "A",  "A#", "B"};
    const double midi = 69.0 + 12.0 * std::log2(hz / 440.0);
    const auto n = static_cast<int>(std::lround(midi));
    const auto cents = static_cast<int>(std::lround((midi - n) * 100.0));
    std::string s = std::string(names[((n % 12) + 12) % 12]) + std::to_string(n / 12 - 1);
    if (cents != 0) s += (cents > 0 ? "+" : "") + std::to_string(cents) + "c";
    return s;
}

// How far from the middle of three points their parabola turns, in steps.
double vertex(double y0, double y1, double y2) {
    const double den = y0 - 2.0 * y1 + y2;
    return std::fabs(den) > 1e-12 ? 0.5 * (y0 - y2) / den : 0.0;
}

// The period of one frame of `window` samples.
class PitchFinder {
  public:
    struct Pitch {
        double period = 0.0, confidence = 0.0, hnrDb = 0.0;
    };

    PitchFinder(double fs, std::pair<double, double> range)
        : window(static_cast<std::size_t>(std::lround(4096.0 * fs / 48000.0))),
          shortest_(static_cast<std::size_t>(std::max(2.0, std::floor(fs / range.second)))),
          longest_(std::min(static_cast<std::size_t>(std::ceil(fs / range.first)), window / 2)),
          span_(window - longest_),
          energy_(longest_ + 1),
          cost_(longest_ + 1) {
        // At lags up to `longest_`, the first `span_` samples read no further
        // than the window's last. A circular correlation cannot wrap in that
        // range, so the window need only be rounded up to a radix-2 length.
        fft_.prepare(std::bit_ceil(window));
        frame_.resize(fft_.size());
        correlation_.resize(fft_.size());
        part_.resize(fft_.size() / 2 + 1);
        whole_.resize(part_.size());
    }

    Pitch find(const double* x) {
        const double e0 = measure(x);
        const std::size_t lag = bestLag();
        double period = static_cast<double>(lag);
        if (lag > 1 && lag < longest_) period += vertex(cost_[lag - 1], cost_[lag], cost_[lag + 1]);
        const double rr = std::clamp(
            correlation_[lag] / std::sqrt(std::max(1e-30, e0 * energy_[lag])), 1e-6, 1.0 - 1e-6);
        return {period, 1.0 - cost_[lag], 10.0 * std::log10(rr / (1.0 - rr))};
    }

    const std::size_t window;

  private:
    // Fills cost_: at each lag, the normalised difference of the frame from
    // itself. Returns the energy of the part it compares.
    double measure(const double* x) {
        std::copy_n(x, window, frame_.begin());
        fft_.forward(frame_, whole_);
        std::fill_n(frame_.data() + span_, longest_, 0.0);
        fft_.forward(frame_, part_);
        for (std::size_t k = 0; k < part_.size(); ++k) part_[k] = std::conj(part_[k]) * whole_[k];
        fft_.inverse(part_, correlation_);
        double e0 = 0.0;
        for (std::size_t i = 0; i < span_; ++i) e0 += x[i] * x[i];
        energy_[0] = e0;
        // The energy window slides along with the lag.
        double sum = 0.0;
        for (std::size_t t = 1; t <= longest_; ++t) {
            const double in = x[t + span_ - 1], out = x[t - 1];
            energy_[t] = energy_[t - 1] + (in * in - out * out);
            const double difference = std::max(0.0, e0 + energy_[t] - 2.0 * correlation_[t]);
            sum += difference;
            cost_[t] = sum > 0.0 ? difference * static_cast<double>(t) / sum : 1.0;
        }
        return e0;
    }

    // The bottom of the first trough that is deep enough, else the deepest.
    std::size_t bestLag() const {
        for (std::size_t t = shortest_; t <= longest_; ++t)
            if (cost_[t] < 0.10) {
                while (t + 1 <= longest_ && cost_[t + 1] < cost_[t]) ++t;
                return t;
            }
        std::size_t best = shortest_;
        for (std::size_t t = shortest_; t <= longest_; ++t)
            if (cost_[t] < cost_[best]) best = t;
        return best;
    }

    const std::size_t shortest_, longest_, span_;
    dsp::RealFft fft_;
    std::vector<double> frame_, correlation_, energy_, cost_;
    std::vector<std::complex<double>> part_, whole_;
};

// Whether there is anything but a constant: a DC frame's roundoff would read
// as a confident trough.
bool varies(const double* x, std::size_t n, double level) {
    double mean = 0.0;
    for (std::size_t i = 0; i < n; ++i) mean += x[i];
    mean /= static_cast<double>(n);
    double sum = 0.0;
    for (std::size_t i = 0; i < n; ++i) sum += (x[i] - mean) * (x[i] - mean);
    return std::sqrt(sum / static_cast<double>(n)) >= std::max(kSilence, 1e-4 * level);
}

inline constexpr int kHarmonics = 16;

// Amplitudes and frequencies of a tone's harmonics.
class HarmonicProbe {
  public:
    struct Tone {
        std::array<double, kHarmonics> amplitude{}, hz{};  // 0 past Nyquist
    };

    // Reads `length` samples at x, windowed, for a fundamental of f0.
    Tone measure(const double* x, std::size_t length, double f0, double fs) {
        const std::size_t n = std::bit_ceil(length * 2);
        if (fft_.size() != n) {
            fft_.prepare(n);
            frame_.resize(n);
            spectrum_.resize(n / 2 + 1);
        }
        if (window_.size() != length) {
            window_.resize(length);
            for (std::size_t i = 0; i < length; ++i) window_[i] = dsp::kernel::hann(i, length);
        }
        for (std::size_t i = 0; i < length; ++i) frame_[i] = x[i] * window_[i];
        std::fill_n(frame_.data() + length, n - length, 0.0);
        fft_.forward(frame_, spectrum_);
        const double df = fs / static_cast<double>(n);
        Tone tone;
        for (std::size_t k = 0; k < kHarmonics; ++k) {
            const double target = static_cast<double>(k + 1) * f0;
            if (target * 1.03 >= fs / 2) continue;
            // The strongest bin within 3 %, and the peak between it and its
            // neighbours.
            const auto lo = static_cast<std::size_t>(std::max(1.0, std::floor(target * 0.97 / df)));
            const auto hi =
                std::min(n / 2 - 1, static_cast<std::size_t>(std::ceil(target * 1.03 / df)));
            std::size_t best = lo;
            for (std::size_t i = lo; i <= hi; ++i)
                if (std::abs(spectrum_[i]) > std::abs(spectrum_[best])) best = i;
            const auto level = [&](std::size_t bin) {
                return std::log(std::max(std::abs(spectrum_[bin]), 1e-30));
            };
            const double l0 = level(best - 1), l1 = level(best), l2 = level(best + 1);
            const double shift = vertex(l0, l1, l2);
            tone.hz[k] = (static_cast<double>(best) + shift) * df;
            tone.amplitude[k] = std::exp(l1 - 0.25 * (l0 - l2) * shift);
        }
        return tone;
    }

  private:
    dsp::RealFft fft_;
    std::vector<double> window_, frame_;
    std::vector<std::complex<double>> spectrum_;
};

struct Voiced {
    std::int64_t start = 0;
    double f0 = 0.0, period = 0.0;
};

// The levels of the harmonics over the fundamental, and how far they stand
// from its multiples, over at most 64 evenly spaced frames.
void measureHarmonics(HarmonicReport& r, Samples& x, double fs, const std::vector<Voiced>& voiced) {
    std::array<std::vector<double>, kHarmonics> levels;
    std::vector<double> inharmonic;
    HarmonicProbe probe;
    const auto count = std::min<std::size_t>(64, voiced.size());
    for (std::size_t slot = 0; slot < count; ++slot) {
        const Voiced& at = voiced[count == 1 ? 0 : slot * (voiced.size() - 1) / (count - 1)];
        const auto length = std::max<std::size_t>(2048, static_cast<std::size_t>(4.0 * at.period));
        if (at.start + static_cast<std::int64_t>(length) > x.size()) continue;
        const double* samples = x.at(at.start, length);
        if (!samples) return;
        const auto tone = probe.measure(samples, length, at.f0, fs);
        if (tone.amplitude[0] <= 0.0) continue;
        double weights = 0.0, sum = 0.0;
        for (std::size_t k = 0; k < kHarmonics; ++k) {
            const double relative = tone.amplitude[k] / tone.amplitude[0];
            levels[k].push_back(20.0 * std::log10(std::max(relative, 1e-6)));
            if (k == 0 || relative < 1e-3) continue;
            const double multiple = static_cast<double>(k + 1) * at.f0;
            weights += relative;
            sum += relative * std::fabs(tone.hz[k] - multiple) / multiple;
        }
        if (weights > 0.0) inharmonic.push_back(sum / weights);
    }
    for (const auto& level : levels)
        r.harmonicsDb.push_back(level.empty() ? -120.0 : percentile(level, 0.5));
    r.inharmonicity = inharmonic.empty() ? 0.0 : percentile(inharmonic, 0.5);
}

}  // namespace

HarmonicReport harmonicOf(Samples& x, double fs, std::pair<double, double> range, int maxFrames) {
    HarmonicReport r;
    PitchFinder finder(fs, range);
    const auto window = static_cast<std::int64_t>(finder.window);
    const std::int64_t hop = std::lround(0.01 * fs);
    // A budget subsamples whole hops on the same 10 ms grid.
    std::int64_t stride = hop;
    if (maxFrames > 0 && x.size() > window) {
        const std::int64_t frames = (x.size() - window) / hop + 1;
        stride = hop * std::max<std::int64_t>(1, (frames + maxFrames - 1) / maxFrames);
    }
    std::vector<Voiced> voiced;
    std::vector<double> f0s, hnr;
    std::size_t sounding = 0;
    for (std::int64_t start = 0; start + window <= x.size(); start += stride) {
        const double* frame = x.at(start, finder.window);
        if (!frame) return r;
        r.f0Track.push_back(0.0);
        const double level = rms(frame, finder.window);
        if (level < kSilence) continue;
        ++sounding;
        if (!varies(frame, finder.window, level)) continue;
        const auto pitch = finder.find(frame);
        if (pitch.confidence < 0.85) continue;
        voiced.push_back({start, fs / pitch.period, pitch.period});
        f0s.push_back(voiced.back().f0);
        hnr.push_back(pitch.hnrDb);
        r.f0Track.back() = voiced.back().f0;
    }
    r.voicedPct =
        sounding ? 100.0 * static_cast<double>(voiced.size()) / static_cast<double>(sounding) : 0.0;
    r.pitched = sounding > 0 && r.voicedPct >= 50.0;
    if (!r.pitched) {
        r.f0Track.clear();
        return r;
    }
    r.f0Hz = percentile(f0s, 0.5);
    r.note = noteName(r.f0Hz);
    double squares = 0.0;
    for (double f0 : f0s) {
        const double cents = 1200.0 * std::log2(f0 / r.f0Hz);
        squares += cents * cents;
    }
    r.stabilityCents = std::sqrt(squares / static_cast<double>(f0s.size()));
    r.hnrDb = percentile(hnr, 0.5);
    measureHarmonics(r, x, fs, voiced);
    return r;
}

}  // namespace supple::analysis
