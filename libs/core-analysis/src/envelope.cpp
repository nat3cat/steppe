// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <numeric>

#include "measure.h"

namespace supple::analysis {

namespace {

// How the level falls after the note-off at `off`, and where it stood between
// the attack's end and there. `env` has a level every `hopMs`.
void measureRelease(EnvelopeReport& r, const std::vector<double>& env, std::size_t off,
                    std::size_t attacked, double hopMs) {
    if (off >= env.size() || env[off] <= 0.0) return;
    const double level = env[off];
    for (std::size_t i = off; i < env.size() && !r.releaseMs; ++i)
        if (env[i] <= level * 1e-3) r.releaseMs = static_cast<double>(i - off) * hopMs;
    if (!r.releaseMs) {
        // It does not get there: the line through -10..-30 dB says when it would.
        std::vector<double> times, levels;
        for (std::size_t i = off; i < env.size(); ++i) {
            const double rel = 20.0 * std::log10(std::max(env[i], 1e-12) / level);
            if (rel > -10.0 || rel < -30.0) continue;
            times.push_back(static_cast<double>(i - off) * hopMs);
            levels.push_back(rel);
        }
        if (const Line line = fit(times, levels); line.slope < 0.0) {
            r.releaseMs = line.meanX + (-60.0 - line.meanY) / line.slope;
            r.releaseExtrapolated = true;
        }
    }
    if (off > attacked) {
        const auto at = [&](std::size_t i) { return env.begin() + static_cast<std::ptrdiff_t>(i); };
        const double held = percentile({at(attacked), at(off)}, 0.5);
        r.sustainDb =
            20.0 * std::log10(std::max(held, 1e-12) / *std::max_element(env.begin(), env.end()));
    }
}

// Where notes start, in seconds: peaks of the positive flux of
// log(1 + 100 M) over frames of about 21 ms.
std::vector<double> onsetsOf(const std::vector<double>& x, double fs) {
    std::vector<double> onsets;
    Stft st(fs, 0.0213);
    const double magNorm = 4.0 / static_cast<double>(st.n);  // full-scale sine peak → 1
    std::vector<double> odf, energy;
    std::vector<double> prev(st.power.size());  // the first frame rises from silence
    for (std::size_t t = 0; t < st.count(x.size()); ++t) {
        const auto p = st.frame(x, t);
        energy.push_back(std::accumulate(p.begin(), p.end(), 0.0));
        double fl = 0.0;
        for (std::size_t k = 1; k < p.size(); ++k) {
            const double level = std::log1p(100.0 * std::sqrt(p[k] / st.norm) * magNorm);
            fl += std::max(0.0, level - prev[k]);
            prev[k] = level;
        }
        odf.push_back(fl);
    }
    const double gmax = odf.empty() ? 0.0 : *std::max_element(odf.begin(), odf.end());
    const double frameS = static_cast<double>(st.hop) / fs;
    double last = -1.0;
    for (std::size_t t = 0; t < odf.size() && gmax > 0.0; ++t) {
        bool localMax = true;
        for (std::size_t j = t >= 3 ? t - 3 : 0; j <= std::min(odf.size() - 1, t + 3); ++j)
            if (odf[j] > odf[t]) localMax = false;
        if (!localMax) continue;
        std::vector<double> around;
        for (std::size_t j = t >= 8 ? t - 8 : 0; j <= std::min(odf.size() - 1, t + 8); ++j)
            around.push_back(odf[j]);
        if (odf[t] <= percentile(around, 0.5) + 0.1 * gmax) continue;
        // A real onset also raises the energy (≥ 6 dB over the frames before);
        // this rejects decays and the beating of detuned partials.
        const double before = (t >= 2 ? energy[t - 2] : 0.0) + (t >= 3 ? energy[t - 3] : 0.0);
        const double after = energy[t] + (t + 1 < energy.size() ? energy[t + 1] : energy[t]);
        if (after < 4.0 * before + 1e-12) continue;
        const double time = static_cast<double>(t) * frameS;
        if (last >= 0.0 && time - last < 0.030) continue;
        onsets.push_back(time);
        last = time;
    }
    return onsets;
}

}  // namespace

EnvelopeReport envelopeOf(const std::vector<double>& x, double fs, std::optional<double> noteOff) {
    EnvelopeReport r;
    const auto win = static_cast<std::size_t>(std::lround(0.005 * fs));
    const auto hop = static_cast<std::size_t>(std::max(1L, std::lround(0.001 * fs)));
    std::vector<double> env;
    for (std::size_t s = 0; s < x.size(); s += hop)
        env.push_back(rms(x.data() + s, std::min(win, x.size() - s)));
    if (env.empty()) return r;
    const double hopMs = 1000.0 * static_cast<double>(hop) / fs;
    const auto maxIt = std::max_element(env.begin(), env.end());
    const double peak = *maxIt;
    const auto peakIdx = static_cast<std::size_t>(maxIt - env.begin());
    std::size_t i10 = 0, i90 = 0;
    while (i10 < env.size() && env[i10] < 0.1 * peak) ++i10;
    i90 = i10;
    while (i90 < env.size() && env[i90] < 0.9 * peak) ++i90;
    r.attackMs = static_cast<double>(i90 - i10) * hopMs;
    for (std::size_t i = peakIdx; i < env.size(); ++i)
        if (env[i] <= 0.1 * peak) {
            r.decay20Ms = static_cast<double>(i - peakIdx) * hopMs;
            break;
        }
    if (noteOff && *noteOff < static_cast<double>(x.size()) / fs)
        measureRelease(r, env, static_cast<std::size_t>(*noteOff * 1000.0 / hopMs), i90, hopMs);
    double samplePeak = 0.0;
    for (double v : x) samplePeak = std::max(samplePeak, std::fabs(v));
    const double total = rms(x.data(), x.size());
    r.crestDb = total > 0.0 ? 20.0 * std::log10(samplePeak / total) : 0.0;
    r.onsetTimes = onsetsOf(x, fs);
    const double seconds = static_cast<double>(x.size()) / fs;
    r.onsetsPerSecond = static_cast<double>(r.onsetTimes.size()) / seconds;
    return r;
}

}  // namespace supple::analysis
