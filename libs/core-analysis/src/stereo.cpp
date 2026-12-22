// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <limits>
#include <numeric>

#include "measure.h"

namespace supple::analysis {

namespace {

double pearson(const float* l, const float* r, std::size_t n) {
    double ml = 0.0, mr = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        ml += static_cast<double>(l[i]);
        mr += static_cast<double>(r[i]);
    }
    ml /= static_cast<double>(n);
    mr /= static_cast<double>(n);
    double sxy = 0.0, sxx = 0.0, syy = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const double a = static_cast<double>(l[i]) - ml, b = static_cast<double>(r[i]) - mr;
        sxy += a * b;
        sxx += a * a;
        syy += b * b;
    }
    return sxx > 0.0 && syy > 0.0 ? sxy / std::sqrt(sxx * syy) : (sxx == syy ? 1.0 : 0.0);
}

}  // namespace

StereoReport stereoOf(const Signal& s, bool monoLoss, const LoudnessReport* loudness, Stft& st,
                      std::vector<double> samples, const std::vector<double>& pm) {
    StereoReport r;
    const float* l = s.channels[0];
    const float* rr = s.channels[1];
    const auto n = static_cast<std::size_t>(s.frames);
    r.correlation = pearson(l, rr, n);
    const auto win = static_cast<std::size_t>(std::lround(0.1 * s.sampleRate));
    std::vector<double> corr;
    for (std::size_t p = 0; p + win <= n; p += win) {
        if (rms(samples.data() + p, win) < kSilence) continue;
        corr.push_back(pearson(l + p, rr + p, win));
    }
    r.correlationMean = corr.empty() ? r.correlation
                                     : std::accumulate(corr.begin(), corr.end(), 0.0) /
                                           static_cast<double>(corr.size());
    r.correlationP5 = corr.empty() ? r.correlation : percentile(corr, 0.05);
    // Mono loss compares the stereo signal with its downmix on both channels.
    if (monoLoss) {
        const double stereoIntegrated = loudness ? loudness->integrated : loudnessOf(s).integrated;
        const std::vector<float> m32(samples.begin(), samples.end());
        const float* both[2] = {m32.data(), m32.data()};
        Signal mono{std::span<const float* const>(both, 2), s.frames, s.sampleRate, Layout::Stereo};
        const LoudnessReport monoL = loudnessOf(mono);
        // Unavailable (NaN, left out of reports) when the stereo loudness is not
        // measurable (under one 400 ms block); a downmix that cancels below the
        // absolute gate is measured against that gate, -70 LUFS.
        r.monoLossLu = !std::isfinite(stereoIntegrated)  ? std::numeric_limits<double>::quiet_NaN()
                       : std::isfinite(monoL.integrated) ? stereoIntegrated - monoL.integrated
                                                         : stereoIntegrated + 70.0;
    }
    double em = 0.0, es = 0.0, eL = 0.0, eR = 0.0;
    // The mid spectrum and loudness are complete. Use the same storage for side.
    for (std::size_t i = 0; i < n; ++i) {
        const auto a = static_cast<double>(l[i]), b = static_cast<double>(rr[i]);
        const double mid = samples[i], side = 0.5 * (a - b);
        em += mid * mid;
        es += side * side;
        samples[i] = side;
        eL += a * a;
        eR += b * b;
    }
    r.width = em + es > 0.0 ? es / (em + es) : 0.0;
    r.balanceDb = eL + eR > 0.0 ? 10.0 * std::log10(eR / eL) : 0.0;
    std::vector<double> ps(pm.size());
    st.accumulate(samples, ps);
    for (int b = 0; b < kBandCount; ++b) {
        const double lo = kBandEdges[static_cast<std::size_t>(b)];
        const double hi = std::min(kBandEdges[static_cast<std::size_t>(b) + 1], s.sampleRate / 2);
        const double a = hi > lo ? st.bandPower(pm, lo, hi) : 0.0,
                     c = hi > lo ? st.bandPower(ps, lo, hi) : 0.0;
        r.bandWidth[static_cast<std::size_t>(b)] = a + c > 0.0 ? c / (a + c) : 0.0;
    }
    return r;
}

}  // namespace supple::analysis
