// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include "measure.h"

#include <limits>
#include <numeric>

namespace supple::analysis {

double percentile(std::vector<double> v, double p) {
    if (v.empty()) return std::numeric_limits<double>::quiet_NaN();
    std::sort(v.begin(), v.end());
    const double pos = p * static_cast<double>(v.size() - 1);
    const auto i = static_cast<std::size_t>(pos);
    const double frac = pos - static_cast<double>(i);
    return i + 1 < v.size() ? v[i] + (v[i + 1] - v[i]) * frac : v[i];
}

Stats stats(const std::vector<double>& v) {
    constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
    if (v.empty()) return {kNaN, kNaN, kNaN, kNaN};
    Stats s;
    s.mean = std::accumulate(v.begin(), v.end(), 0.0) / static_cast<double>(v.size());
    s.median = percentile(v, 0.5);
    s.p10 = percentile(v, 0.1);
    s.p90 = percentile(v, 0.9);
    return s;
}

Status validate(double sampleRate, std::size_t channels, std::optional<Layout> layout) {
    if (!(sampleRate >= 8000.0 && sampleRate <= 384000.0))
        return Error("analysis.sample_rate", "sample rate must be 8..384 kHz", {},
                     "resample first (audio::resample)");
    if (!layout)
        return Error("analysis.layout",
                     std::to_string(channels) + "-channel audio has no analysis layout", {},
                     "analyze mono, stereo, 5.0 or 5.1 audio (or render a stereo mix)");
    if (channels != channelsOf(*layout))
        return Error("analysis.layout", "channel count does not match layout", "/channels",
                     "supply channels in the declared layout order");
    return {};
}

Status validate(const FrameSource& s, std::optional<Layout> layout) {
    if (s.channels() == 0 || s.frames() <= 0)
        return Error("analysis.empty", "the signal has no audio", {},
                     "render at least a few milliseconds");
    return validate(s.sampleRate(), s.channels(), layout);
}

Status validate(const Signal& s) {
    if (auto shape = validate(SignalSource(s), s.layout); !shape) return shape;
    for (const float* channel : s.channels)
        if (!channel) return Error("analysis.samples", "channel data is null", "/channels");
    return {};
}

Status finite(const float* const* in, std::size_t channels, std::size_t count) {
    for (std::size_t c = 0; c < channels; ++c)
        if (!std::all_of(in[c], in[c] + count, [](float v) { return std::isfinite(v); }))
            return Error("analysis.samples", "audio contains nonfinite samples", "/channels",
                         "supply finite audio samples");
    return {};
}

Status FiniteSource::read(std::int64_t first, std::size_t count, float* const* out) {
    if (auto got = from_.read(first, count, out); !got) return got;
    return finite(out, from_.channels(), count);
}

Mix downmix(Layout layout) {
    if (layout == Layout::Mono)
        return [](const float* const* in, std::size_t n, double* m) { std::copy_n(in[0], n, m); };
    if (layout == Layout::Stereo)
        return [](const float* const* in, std::size_t n, double* m) {
            for (std::size_t i = 0; i < n; ++i)
                m[i] = 0.5 * (static_cast<double>(in[0][i]) + static_cast<double>(in[1][i]));
        };
    return [layout](const float* const* in, std::size_t n, double* m) {
        // BS.1770 weights in layout order. Omit LFE in 5.1.
        constexpr std::array<double, 5> w50 = {1, 1, 1, 1.41, 1.41};
        constexpr std::array<double, 6> w51 = {1, 1, 1, 0, 1.41, 1.41};
        const auto weights = layout == Layout::Surround50 ? std::span<const double>(w50)
                                                          : std::span<const double>(w51);
        std::fill_n(m, n, 0.0);
        double sum = 0.0;
        for (std::size_t c = 0; c < weights.size(); ++c) {
            for (std::size_t i = 0; i < n; ++i) m[i] += weights[c] * static_cast<double>(in[c][i]);
            sum += weights[c];
        }
        for (std::size_t i = 0; i < n; ++i) m[i] /= sum;
    };
}

Samples::Samples(FrameSource& source, Mix mix)
    : source_(source), mix_(std::move(mix)), window_(1) {}

const double* Samples::at(std::int64_t first, std::size_t count) {
    if (!status_) return nullptr;
    const auto wanted = static_cast<std::int64_t>(count);
    if (first >= first_ && first + wanted <= first_ + held_)
        return window_.data() + (first - first_);
    const auto load = static_cast<std::size_t>(std::min(std::max(wanted, kWindow), size() - first));
    if (!block_ || block_->frames() < load) block_.emplace(source_.channels(), load);
    held_ = 0;
    status_ = source_.read(first, load, block_->data());
    if (!status_) return nullptr;
    window_.resize(std::max<std::size_t>(load, 1));
    mix_(block_->data(), load, window_.data());
    first_ = first;
    held_ = static_cast<std::int64_t>(load);
    return window_.data();
}

double rms(const double* x, std::size_t n) {
    double e = 0.0;
    for (std::size_t i = 0; i < n; ++i) e += x[i] * x[i];
    return n ? std::sqrt(e / static_cast<double>(n)) : 0.0;
}

std::vector<double> decimate(const std::vector<double>& v, std::size_t maxPoints) {
    if (v.size() <= maxPoints) return v;
    std::vector<double> out;
    for (std::size_t i = 0; i < maxPoints; ++i) out.push_back(v[i * v.size() / maxPoints]);
    return out;
}

Line fit(const std::vector<double>& xs, const std::vector<double>& ys) {
    if (xs.empty()) return {};
    const auto n = static_cast<double>(xs.size());
    Line line;
    line.meanX = std::accumulate(xs.begin(), xs.end(), 0.0) / n;
    line.meanY = std::accumulate(ys.begin(), ys.end(), 0.0) / n;
    double sxy = 0.0, sxx = 0.0;
    for (std::size_t i = 0; i < xs.size(); ++i) {
        sxy += (xs[i] - line.meanX) * (ys[i] - line.meanY);
        sxx += (xs[i] - line.meanX) * (xs[i] - line.meanX);
    }
    line.slope = sxx > 0.0 ? sxy / sxx : 0.0;
    return line;
}

}  // namespace supple::analysis
