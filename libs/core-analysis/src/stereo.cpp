// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <limits>
#include <numeric>

#include "measure.h"

namespace supple::analysis {

namespace {

// Pearson's correlation of two channels: both means first, then the products.
struct Pearson {
    double ml = 0.0, mr = 0.0, sxy = 0.0, sxx = 0.0, syy = 0.0;
    void sum(const float* l, const float* r, std::size_t n) {
        for (std::size_t i = 0; i < n; ++i) {
            ml += static_cast<double>(l[i]);
            mr += static_cast<double>(r[i]);
        }
    }
    void mean(double n) {
        ml /= n;
        mr /= n;
    }
    void products(const float* l, const float* r, std::size_t n) {
        for (std::size_t i = 0; i < n; ++i) {
            const double a = static_cast<double>(l[i]) - ml, b = static_cast<double>(r[i]) - mr;
            sxy += a * b;
            sxx += a * a;
            syy += b * b;
        }
    }
    double value() const {
        return sxx > 0.0 && syy > 0.0 ? sxy / std::sqrt(sxx * syy) : (sxx == syy ? 1.0 : 0.0);
    }
};

double pearson(const float* l, const float* r, std::size_t n) {
    Pearson p;
    p.sum(l, r, n);
    p.mean(static_cast<double>(n));
    p.products(l, r, n);
    return p.value();
}

// The downmix of a stereo source on both its channels.
class MonoOnBoth final : public FrameSource {
  public:
    explicit MonoOnBoth(FrameSource& from) : from_(from), mid_(FrameBlock::kRun) {}
    double sampleRate() const override { return from_.sampleRate(); }
    std::size_t channels() const override { return 2; }
    std::int64_t frames() const override { return from_.frames(); }
    Status read(std::int64_t first, std::size_t count, float* const* out) override {
        if (auto got = from_.read(first, count, out); !got) return got;
        mid_.resize(std::max(mid_.size(), count));
        downmix_(out, count, mid_.data());
        std::copy_n(mid_.begin(), count, out[0]);
        std::copy_n(mid_.begin(), count, out[1]);
        return {};
    }

  private:
    FrameSource& from_;
    const Mix downmix_ = downmix(Layout::Stereo);
    std::vector<double> mid_;
};

}  // namespace

Result<StereoReport> stereoOf(FrameSource& s, bool monoLoss, const LoudnessReport* loudness,
                              Stft& st, const std::vector<double>& pm) {
    StereoReport r;
    const auto frames = static_cast<double>(s.frames());
    const auto win = static_cast<std::size_t>(std::lround(0.1 * s.sampleRate()));
    const Mix downmixed = downmix(Layout::Stereo);
    std::vector<double> mid(win), corr;
    Pearson whole;
    auto read = forEachRun(
        s,
        [&](float* const* in, std::size_t n) -> Status {
            whole.sum(in[0], in[1], n);
            downmixed(in, n, mid.data());
            if (n == win && rms(mid.data(), win) >= kSilence)
                corr.push_back(pearson(in[0], in[1], win));
            return {};
        },
        win);
    if (!read) return std::move(read).error();
    whole.mean(frames);
    double em = 0.0, es = 0.0, eL = 0.0, eR = 0.0;
    read = forEachRun(
        s,
        [&](float* const* in, std::size_t n) -> Status {
            whole.products(in[0], in[1], n);
            downmixed(in, n, mid.data());
            for (std::size_t i = 0; i < n; ++i) {
                const auto a = static_cast<double>(in[0][i]), b = static_cast<double>(in[1][i]);
                const double side = 0.5 * (a - b);
                em += mid[i] * mid[i];
                es += side * side;
                eL += a * a;
                eR += b * b;
            }
            return {};
        },
        win);
    if (!read) return std::move(read).error();
    r.correlation = whole.value();
    r.correlationMean = corr.empty() ? r.correlation
                                     : std::accumulate(corr.begin(), corr.end(), 0.0) /
                                           static_cast<double>(corr.size());
    r.correlationP5 = corr.empty() ? r.correlation : percentile(corr, 0.05);
    // Mono loss compares the stereo signal with its downmix on both channels.
    if (monoLoss) {
        std::optional<LoudnessReport> own;
        if (!loudness) {
            auto measured = loudnessOf(s, Layout::Stereo);
            if (!measured) return std::move(measured).error();
            own = std::move(*measured);
        }
        const double stereoIntegrated = (loudness ? *loudness : *own).integrated;
        MonoOnBoth both(s);
        const auto monoL = loudnessOf(both, Layout::Stereo);
        if (!monoL) return monoL.error();
        // Unavailable (NaN, left out of reports) when the stereo loudness is not
        // measurable (under one 400 ms block); a downmix that cancels below the
        // absolute gate is measured against that gate, -70 LUFS.
        r.monoLossLu = !std::isfinite(stereoIntegrated)   ? std::numeric_limits<double>::quiet_NaN()
                       : std::isfinite(monoL->integrated) ? stereoIntegrated - monoL->integrated
                                                          : stereoIntegrated + 70.0;
    }
    r.width = em + es > 0.0 ? es / (em + es) : 0.0;
    r.balanceDb = eL + eR > 0.0 ? 10.0 * std::log10(eR / eL) : 0.0;
    Samples side(s, [](const float* const* in, std::size_t n, double* out) {
        for (std::size_t i = 0; i < n; ++i)
            out[i] = 0.5 * (static_cast<double>(in[0][i]) - static_cast<double>(in[1][i]));
    });
    std::vector<double> ps(pm.size());
    st.accumulate(side, ps);
    if (!side.status()) return side.status().error();
    for (int b = 0; b < kBandCount; ++b) {
        const double lo = kBandEdges[static_cast<std::size_t>(b)];
        const double hi = std::min(kBandEdges[static_cast<std::size_t>(b) + 1], s.sampleRate() / 2);
        const double a = hi > lo ? st.bandPower(pm, lo, hi) : 0.0,
                     c = hi > lo ? st.bandPower(ps, lo, hi) : 0.0;
        r.bandWidth[static_cast<std::size_t>(b)] = a + c > 0.0 ? c / (a + c) : 0.0;
    }
    return r;
}

}  // namespace supple::analysis
