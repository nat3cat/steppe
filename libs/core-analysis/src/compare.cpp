// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <algorithm>
#include <cmath>
#include <functional>
#include <sstream>

#include "descriptors.h"
#include "ltas.h"
#include "report_json.h"

namespace supple::analysis {

double ltasRms(const std::array<double, kThirdOctaves>& a,
               const std::array<double, kThirdOctaves>& b,
               std::array<double, kThirdOctaves>* deltas) {
    double sum = 0.0;
    int n = 0, shared = 0;
    std::array<double, kThirdOctaves> d{};
    std::array<bool, kThirdOctaves> use{};
    for (int i = 0; i < kThirdOctaves; ++i) {
        const auto u = static_cast<std::size_t>(i);
        d[u] = std::max(b[u], -100.0) - std::max(a[u], -100.0);
        use[u] = a[u] > -100.0 || b[u] > -100.0;
        if (use[u]) ++n;
        if (a[u] > -100.0 && b[u] > -100.0) {
            sum += d[u];
            ++shared;
        }
    }
    if (deltas) *deltas = d;
    if (n == 0) return 0.0;
    const double mean = shared ? sum / shared : 0.0;
    double sq = 0.0;
    for (int i = 0; i < kThirdOctaves; ++i)
        if (use[static_cast<std::size_t>(i)])
            sq += (d[static_cast<std::size_t>(i)] - mean) * (d[static_cast<std::size_t>(i)] - mean);
    return std::sqrt(sq / n);
}

Comparison compare(const Report& reference, const Report& test) {
    struct Scored {
        DescriptorDelta delta;
        double score;
    };
    std::vector<Scored> all;
    for (const Descriptor& d : descriptors()) {
        const double a = d.value(reference), b = d.value(test);
        if (!std::isfinite(a) || !std::isfinite(b)) continue;
        const double score = d.score(a, b);
        all.push_back({{d.key, a, b, b - a, std::string(d.unit), score >= 1.0}, score});
    }
    // Notable first, largest relative to its threshold first.
    std::ranges::stable_sort(all, std::greater<>(), &Scored::score);
    Comparison c;
    for (Scored& s : all) c.deltas.push_back(std::move(s.delta));
    if (reference.spectral && test.spectral)
        c.ltasRmsDb = ltasRms(reference.spectral->ltasDb, test.spectral->ltasDb, &c.ltasDeltaDb);
    return c;
}

json::Value toJson(const Comparison& c) {
    auto out = json::Value::object({{"schema", "supple.analysis-comparison/1.0"}});
    json::Value deltas = json::Value::array();
    for (const auto& d : c.deltas) {
        if (!d.notable) continue;
        auto v = json::Value::object({{"key", d.key},
                                      {"reference", rounded(d.reference, 3)},
                                      {"test", rounded(d.test, 3)},
                                      {"delta", rounded(d.delta, 3)}});
        if (!d.unit.empty()) v["unit"] = d.unit;
        deltas.push_back(std::move(v));
    }
    out["notable"] = std::move(deltas);
    out["ltas_rms_db"] = rounded(c.ltasRmsDb, 1);
    json::Value ltas = json::Value::array();
    for (double d : c.ltasDeltaDb) ltas.push_back(rounded(d, 1));
    out["ltas_delta_db"] = std::move(ltas);
    out["summary"] = summarize(c);
    return out;
}

std::string summarize(const Comparison& c) {
    std::ostringstream o;
    o.setf(std::ios::fixed);
    o.precision(1);
    int shown = 0;
    for (const auto& d : c.deltas) {
        if (!d.notable || shown == 5) continue;
        if (shown) o << "; ";
        o << d.key << " " << (d.delta >= 0 ? "+" : "") << d.delta;
        if (!d.unit.empty()) o << " " << d.unit;
        ++shown;
    }
    if (!shown) o << "No notable descriptor changes";
    o << ". Timbre difference " << c.ltasRmsDb << " dB (LTAS RMS, level removed).";
    return o.str();
}

}  // namespace supple::analysis
