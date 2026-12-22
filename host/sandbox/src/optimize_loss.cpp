// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The number an optimization makes small (docs/specs/optimizer.md#loss).
#include "optimize_loss.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <span>
#include <utility>
#include <vector>

namespace supple::sandbox::detail {
namespace {
// |log2((c + 10 ms) / (r + 10 ms))|: envelope times are heard as ratios, so
// the distance is logarithmic. The 10 ms offset keeps a 0 ms value inside the
// domain and bounds the term for tiny references, which a ratio to the reference
// would not. Non-finite when a side is at or below −10 ms; term() drops it.
double logTimeDistance(double c, double r) {
    const double a = c + 10.0, b = r + 10.0;
    if (a <= 0.0 || b <= 0.0) return std::numeric_limits<double>::quiet_NaN();
    return std::fabs(std::log2(a / b));
}

// 0.43 ≈ 0.3 / ln 2: well above 10 ms a term is that of a ratio to the reference at a scale of 0.3.
// A value only one side has counts as a distance of 1.43, a term of about 11.
constexpr double kEnvelopeScale = 0.43;
constexpr double kOneSidedDistance = 1.43;
}  // namespace

void term(Loss& l, const std::string& name, double d, double weight, double scale) {
    if (!std::isfinite(d)) return;
    const double c = weight * (d / scale) * (d / scale);
    l.terms[name] += c;
    l.total += c;
}

Loss referenceLoss(const analysis::Report& ref, const analysis::Report& cand) {
    Loss l;
    l.total = 0.0;
    if (ref.spectral && cand.spectral) {
        term(l, "ltas", analysis::compare(ref, cand).ltasRmsDb, 1.0, 3.0);
        double sq = 0.0;
        for (std::size_t b = 0; b < ref.spectral->bands.size(); ++b) {
            const double d = cand.spectral->bands[b].levelDb - ref.spectral->bands[b].levelDb;
            sq += d * d;
        }
        term(l, "bands", std::sqrt(sq / static_cast<double>(ref.spectral->bands.size())), 0.5, 2.0);
        const double c = cand.spectral->centroidHz.median, cr = ref.spectral->centroidHz.median;
        if (c > 0.0 && cr > 0.0) term(l, "centroid", std::fabs(std::log2(c / cr)), 0.5, 0.25);
        term(l, "flatness",
             std::fabs(cand.spectral->flatness.median - ref.spectral->flatness.median), 0.3, 0.05);
        // Brightness over time (filter envelopes): the centroid tracks compared
        // point by point (both renders play the same phrase).
        const auto& rt = ref.spectral->centroidTrack;
        const auto& ct = cand.spectral->centroidTrack;
        if (rt.size() >= 4 && ct.size() >= 4) {
            const std::size_t n = std::min<std::size_t>(100, std::min(rt.size(), ct.size()));
            double sqT = 0.0;
            for (std::size_t i = 0; i < n; ++i) {
                const double a = rt[i * rt.size() / n], b = ct[i * ct.size() / n];
                if (a > 0.0 && b > 0.0) sqT += std::pow(std::log2(b / a), 2.0);
            }
            term(l, "trajectory", std::sqrt(sqT / static_cast<double>(n)), 1.0, 0.1);
        }
        term(l, "flux", std::fabs(cand.spectral->flux.median - ref.spectral->flux.median), 0.3,
             0.02);
    }
    if (ref.envelope && cand.envelope) {
        term(l, "envelope.attack", logTimeDistance(cand.envelope->attackMs, ref.envelope->attackMs),
             1.0, kEnvelopeScale);
        if (ref.envelope->decay20Ms && cand.envelope->decay20Ms)
            term(l, "envelope.decay20",
                 logTimeDistance(*cand.envelope->decay20Ms, *ref.envelope->decay20Ms), 1.0,
                 kEnvelopeScale);
        else if (ref.envelope->decay20Ms.has_value() != cand.envelope->decay20Ms.has_value())
            term(l, "envelope.decay20", kOneSidedDistance, 1.0, kEnvelopeScale);
        if (ref.envelope->releaseMs && cand.envelope->releaseMs)
            term(l, "envelope.release",
                 logTimeDistance(*cand.envelope->releaseMs, *ref.envelope->releaseMs), 1.0,
                 kEnvelopeScale);
        else if (ref.envelope->releaseMs.has_value() != cand.envelope->releaseMs.has_value())
            term(l, "envelope.release", kOneSidedDistance, 1.0, kEnvelopeScale);
    }
    if (ref.harmonic && cand.harmonic && ref.harmonic->pitched && cand.harmonic->pitched) {
        double sq = 0.0;
        int n = 0;
        for (std::size_t k = 1;
             k < 8 && k < ref.harmonic->harmonicsDb.size() && k < cand.harmonic->harmonicsDb.size();
             ++k) {
            const double d = cand.harmonic->harmonicsDb[k] - ref.harmonic->harmonicsDb[k];
            sq += d * d;
            ++n;
        }
        if (n) term(l, "harmonics", std::sqrt(sq / n), 0.5, 3.0);
        term(l, "inharmonicity",
             std::fabs(cand.harmonic->inharmonicity - ref.harmonic->inharmonicity), 0.3, 0.01);
    }
    if (ref.stereo && cand.stereo)
        term(l, "stereo", std::fabs(cand.stereo->width - ref.stereo->width), 0.2, 0.1);
    return l;
}

// Loudness-matches the candidate to `targetLufs` (a gain on the analysis
// input only) and analyzes it.
Result<analysis::Report> analyzeMatched(const audio::AudioData& a, std::optional<double> targetLufs,
                                        std::optional<double> noteOff) {
    std::vector<const float*> ptr;
    for (const auto& c : a.channels) ptr.push_back(c.data());
    auto signal = [&](const std::vector<const float*>& p) {
        return analysis::Signal{
            std::span<const float* const>(p.data(), std::min<std::size_t>(p.size(), 2)),
            static_cast<std::int64_t>(a.channels.empty() ? 0 : a.channels[0].size()), a.sampleRate,
            p.size() >= 2 ? analysis::Layout::Stereo : analysis::Layout::Mono};
    };
    analysis::Options o;
    o.noteOffSeconds = noteOff;
    o.pitchFrames = 40;  // repeated analysis: a subsampled pitch track is enough
    o.monoLoss = false;
    if (!targetLufs) return analysis::analyze(signal(ptr), o);
    analysis::Options lo;
    lo.spectral = lo.harmonic = lo.envelope = lo.stereo = false;
    auto first = analysis::analyze(signal(ptr), lo);
    if (!first) return std::move(first).error();
    const double lufs =
        first->loudness ? first->loudness->integrated : -std::numeric_limits<double>::infinity();
    if (!std::isfinite(lufs)) return analysis::analyze(signal(ptr), o);
    const auto gain = static_cast<float>(std::pow(10.0, (*targetLufs - lufs) / 20.0));
    std::vector<std::vector<float>> scaled = a.channels;
    for (auto& c : scaled)
        for (float& v : c) v *= gain;
    std::vector<const float*> sp;
    for (const auto& c : scaled) sp.push_back(c.data());
    return analysis::analyze(signal(sp), o);
}

Result<ReferenceScore> referenceScore(const audio::AudioData& reference,
                                      std::optional<double> referenceNoteOff,
                                      const audio::AudioData& test,
                                      std::optional<double> testNoteOff) {
    auto ref = analyzeMatched(reference, std::nullopt, referenceNoteOff);
    if (!ref) return std::move(ref).error();
    std::optional<double> target;
    if (ref->loudness && std::isfinite(ref->loudness->integrated))
        target = ref->loudness->integrated;
    auto cand = analyzeMatched(test, target, testNoteOff);
    if (!cand) return std::move(cand).error();
    ReferenceScore out;
    out.loss = referenceLoss(*ref, *cand);
    out.ltasRmsDb = analysis::compare(*ref, *cand).ltasRmsDb;
    return out;
}

}  // namespace supple::sandbox::detail
