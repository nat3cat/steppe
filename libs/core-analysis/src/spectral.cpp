// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include "measure.h"

namespace supple::analysis {

namespace {
double db(double power) { return 10.0 * std::log10(std::max(power, 1e-12)); }
}  // namespace

std::string_view bandName(int band) {
    static constexpr std::string_view names[kBandCount] = {"sub",      "low",      "low_mid", "mid",
                                                           "high_mid", "presence", "air"};
    return names[band];
}

double thirdOctaveCentre(int band) { return 1000.0 * std::pow(2.0, (band - 17) / 3.0); }

SpectralReport spectralOf(Stft& st, Samples& x, std::span<double> midPower) {
    SpectralReport r;
    std::vector<double> centroid, rolloff, flatness, flux;
    std::vector<double> ltas(st.power.size()), mag(st.power.size()), prevNorm(st.power.size());
    std::size_t active = 0;
    for (std::int64_t t = 0; t < st.count(x.size()); ++t) {
        const auto p = st.frame(x, t);
        if (p.empty()) return r;
        // Stereo width includes quiet frames, even though the spectral
        // descriptors below are gated.
        for (std::size_t k = 0; k < midPower.size(); ++k) midPower[k] += p[k];
        double norm2 = 0.0;
        for (std::size_t k = 1; k < p.size(); ++k) {
            mag[k] = std::sqrt(p[k]);
            norm2 += p[k];
        }
        const double inv = norm2 > 0.0 ? 1.0 / std::sqrt(norm2) : 0.0;
        double fl = 0.0;
        for (std::size_t k = 1; k < p.size(); ++k) {
            const double unit = mag[k] * inv;
            const double d = std::max(0.0, unit - prevNorm[k]);
            fl += d * d;
            prevNorm[k] = unit;
        }
        const auto [start, there] = st.place(x.size(), t);
        if (rms(x.at(start, there), there) < kSilence) continue;
        ++active;
        double sm = 0.0, sfm = 0.0, total = 0.0;
        for (std::size_t k = 1; k < p.size(); ++k) {
            sm += mag[k];
            sfm += st.freq(k) * mag[k];
            total += p[k];
            ltas[k] += p[k];
        }
        if (sm > 0.0) centroid.push_back(sfm / sm);
        double cum = 0.0;
        for (std::size_t k = 1; k < p.size(); ++k) {
            cum += p[k];
            if (cum >= 0.85 * total) {
                rolloff.push_back(st.freq(k));
                break;
            }
        }
        double logSum = 0.0, sum = 0.0;
        std::size_t count = 0;
        for (std::size_t k = 1; k < p.size(); ++k) {
            const double f = st.freq(k);
            if (f < 30.0 || f > 16000.0) continue;
            const double v = std::max(p[k], 1e-20);
            logSum += std::log(v);
            sum += v;
            ++count;
        }
        if (count)
            flatness.push_back(std::exp(logSum / static_cast<double>(count)) /
                               (sum / static_cast<double>(count)));
        if (t > 0) flux.push_back(std::sqrt(fl));
    }
    r.centroidHz = stats(centroid);
    r.rolloffHz = stats(rolloff);
    r.flatness = stats(flatness);
    r.flux = stats(flux);
    r.centroidTrack = decimate(centroid, 200);
    if (active)
        for (double& v : ltas) v /= static_cast<double>(active);
    const double total = st.bandPower(ltas, 20.0, std::min(20000.0, st.fs / 2));
    for (int b = 0; b < kBandCount; ++b) {
        Band& band = r.bands[static_cast<std::size_t>(b)];
        band.lowHz = kBandEdges[static_cast<std::size_t>(b)];
        band.highHz = std::min(kBandEdges[static_cast<std::size_t>(b) + 1], st.fs / 2);
        const double p =
            band.highHz > band.lowHz ? st.bandPower(ltas, band.lowHz, band.highHz) : 0.0;
        band.levelDb = total > 0.0 ? db(p / total) : -120.0;
        band.sharePct = total > 0.0 ? 100.0 * p / total : 0.0;
    }
    // 1/3-octave LTAS (full-scale sine = 0 dB: its mean power is 1/2) and tilt.
    std::vector<double> xs, ys;
    for (int i = 0; i < kThirdOctaves; ++i) {
        const double fc = thirdOctaveCentre(i);
        const double lo = fc * std::pow(2.0, -1.0 / 6.0),
                     hi = std::min(fc * std::pow(2.0, 1.0 / 6.0), st.fs / 2);
        const double p = hi > lo ? st.bandPower(ltas, lo, hi) : 0.0;
        r.ltasDb[static_cast<std::size_t>(i)] = db(p / 0.5);
        if (fc >= 100.0 && fc <= 10000.0 && p > 0.0) {
            xs.push_back(std::log2(fc));
            ys.push_back(r.ltasDb[static_cast<std::size_t>(i)]);
        }
    }
    r.tiltDbPerOct = fit(xs, ys).slope;
    return r;
}

}  // namespace supple::analysis
