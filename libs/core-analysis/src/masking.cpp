// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// How much of one signal another hides: each frame's power in 24 critical
// bands, the masker's spread over its neighbours.
#include <numeric>

#include "measure.h"
#include "report_json.h"

namespace supple::analysis {

Result<MaskingReport> masking(const Signal& masker, const Signal& maskee) {
    if (auto ok = validate(masker); !ok) return std::move(ok).error();
    if (auto ok = validate(maskee); !ok) return std::move(ok).error();
    SignalSource a(masker), b(maskee);
    return masking(SourceSignal{a, masker.layout}, SourceSignal{b, maskee.layout});
}

Result<MaskingReport> masking(const SourceSignal& masker, const SourceSignal& maskee) {
    if (auto ok = validate(masker.source, masker.layout); !ok) return std::move(ok).error();
    if (auto ok = validate(maskee.source, maskee.layout); !ok) return std::move(ok).error();
    if (masker.source.sampleRate() != maskee.source.sampleRate())
        return Error("analysis.sample_rate", "masker and maskee must share a sample rate", {},
                     "resample one of them");
    FiniteSource maskerSource(masker.source), maskeeSource(maskee.source);
    Samples maskerMono(maskerSource, downmix(*masker.layout)),
        maskeeMono(maskeeSource, downmix(*maskee.layout));
    Stft st(masker.source.sampleRate());
    // Zwicker critical-band edges (Hz): 24 Bark bands.
    constexpr double kBark[25] = {20,   100,  200,  300,  400,  510,   630,  770,  920,
                                  1080, 1270, 1480, 1720, 2000, 2320,  2700, 3150, 3700,
                                  4400, 5300, 6400, 7700, 9500, 12000, 15500};

    // Find the first bin in each critical band just once. Bark uses the
    // full Nyquist bin (unlike one-sided power), as in the original model.
    const double df = st.fs / static_cast<double>(st.n);
    std::array<std::size_t, 25> edge{};
    for (std::size_t i = 0, k = 1; i < edge.size(); ++i) {
        while (k < st.spec.size() && k * df < kBark[i]) ++k;
        edge[i] = k;
    }
    auto bands = [&](Samples& samples, std::int64_t frame) {
        std::array<double, 24> p{};
        if (!st.transform(samples, frame)) return p;
        for (std::size_t j = 0; j < p.size(); ++j)
            for (std::size_t bin = edge[j]; bin < edge[j + 1]; ++bin)
                p[j] += std::norm(st.spec[bin]) * st.norm;
        return p;
    };
    MaskingReport r;
    std::array<double, 24> activeCount{}, maskedCount{}, excess{}, maskedEnergy{};
    double totalEnergy = 0.0, totalMasked = 0.0;
    auto spread = [](double dz) {
        const double t = dz + 0.474;
        return 15.81 + 7.5 * t - 17.5 * std::sqrt(1.0 + t * t);
    };
    for (std::int64_t t = 0; t < st.count(std::max(maskerMono.size(), maskeeMono.size())); ++t) {
        const auto a = bands(maskerMono, t), b = bands(maskeeMono, t);
        for (const Samples* read : {&maskerMono, &maskeeMono})
            if (!read->status()) return read->status().error();
        for (std::size_t j = 0; j < activeCount.size(); ++j) {
            const double pe = b[j];
            const double le = 10.0 * std::log10(std::max(pe / 0.5, 1e-30));
            if (le <= -70.0) continue;
            double thr = 0.0;  // power sum of spread masker contributions
            for (std::size_t i = 0; i < a.size(); ++i) {
                const double pm = a[i];
                if (pm <= 0.0) continue;
                const double lm = 10.0 * std::log10(pm / 0.5);
                thr += std::pow(
                    10.0, (lm + spread(static_cast<double>(j) - static_cast<double>(i))) / 10.0);
            }
            const double thrDb = thr > 0.0 ? 10.0 * std::log10(thr) - 10.0 : -300.0;
            activeCount[j] += 1.0;
            totalEnergy += pe;
            if (le < thrDb) {
                maskedCount[j] += 1.0;
                excess[j] += thrDb - le;
                maskedEnergy[j] += pe;
                totalMasked += pe;
            }
        }
    }
    for (std::size_t j = 0; j < activeCount.size(); ++j) {
        MaskingBand band;
        band.lowHz = kBark[j];
        band.highHz = kBark[j + 1];
        band.maskedPct = activeCount[j] > 0.0 ? 100.0 * maskedCount[j] / activeCount[j] : 0.0;
        band.meanExcessDb = maskedCount[j] > 0.0 ? excess[j] / maskedCount[j] : 0.0;
        r.bands.push_back(band);
    }
    r.maskedEnergyPct = totalEnergy > 0.0 ? 100.0 * totalMasked / totalEnergy : 0.0;
    std::array<std::size_t, 24> order;
    std::iota(order.begin(), order.end(), 0u);
    std::stable_sort(order.begin(), order.end(),
                     [&](auto a, auto b) { return maskedEnergy[a] > maskedEnergy[b]; });
    for (std::size_t k = 0; k < 3 && maskedEnergy[order[k]] > 0.0; ++k)
        r.worst.push_back(static_cast<int>(order[k]));
    return r;
}

json::Value toJson(const MaskingReport& m) {
    auto out = json::Value::object(
        {{"schema", "supple.analysis-masking/1.0"},
         {"note",
          "Estimate for corrective mixing decisions, not a psychoacoustic model of record."},
         {"masked_energy_pct", rounded(m.maskedEnergyPct, 1)}});
    const auto band = [](const MaskingBand& b) {
        return json::Value::object({{"low_hz", b.lowHz},
                                    {"high_hz", b.highHz},
                                    {"masked_pct", rounded(b.maskedPct, 1)},
                                    {"mean_excess_db", rounded(b.meanExcessDb, 1)}});
    };
    json::Value& worst = out["worst"] = json::Value::array();
    for (int w : m.worst) worst.push_back(band(m.bands[static_cast<std::size_t>(w)]));
    json::Value& bands = out["bands"] = json::Value::array();
    for (const MaskingBand& b : m.bands) bands.push_back(band(b));
    return out;
}

}  // namespace supple::analysis
