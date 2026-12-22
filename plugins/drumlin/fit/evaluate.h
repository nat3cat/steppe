// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// A kit's score over a whole spec.
#pragma once

#include "measure.h"

namespace {

struct Problem {
    const Spec* spec = nullptr;
    std::vector<Set> sets;
};

struct Result {
    std::vector<Score> each;  // by target: its recordings' mean
    std::vector<std::array<double, 4>> tone;
    double velocity = 0.0;  // how far the layers' differences lie from the recordings'
    double ownTone = 0.0;   // how far each layer's own tone lies from its recordings'
    double cost = 0.0;      // what the search minimizes
    Score mean;
};

Result evaluate(const Problem& p, E::Kit& kit, Context& c) {
    const Spec& spec = *p.spec;
    Result out;
    double wsum = 0.0;
    for (size_t i = 0; i < spec.targets.size(); ++i) {
        const Target& t = spec.targets[i];
        const Set& set = p.sets[i];
        const Sound y = render(c, kit, t.recipe, t.layer, t.open, set.length);
        const Rendered m = measureRender(set, y);
        Score s;
        for (const Reference& ref : set.refs)
            s.add(scoreAgainst(set, ref, m), 1.0 / set.refs.size());
        out.each.push_back(s);
        out.tone.push_back({m.tone[0], m.tone[1], m.tone[2], m.tone[3]});
        out.mean.add(s, t.weight);
        const double parts = spec.wHit + spec.wBody + spec.wLevel + spec.wFine + spec.wCrest +
                             spec.wStereo + spec.wTexture + spec.wTail + spec.wAttack + spec.wWash +
                             spec.wFlutter;
        out.cost +=
            t.weight * ((spec.wHit * s.hit + spec.wBody * s.body + spec.wLevel * s.level +
                         spec.wFine * s.fine + spec.wCrest * s.crest + spec.wStereo * s.stereo +
                         spec.wTexture * s.texture + spec.wTail * s.tail + spec.wAttack * s.attack +
                         spec.wWash * s.wash + spec.wFlutter * s.flutter) /
                            std::max(parts, 1e-9) +
                        spec.wRing * s.ring + spec.wWave * s.wave);
        wsum += t.weight;
    }
    // The velocity curves: each layer's tone against its articulation's
    // hardest layer's, the render's differences beside the recordings'.
    double sum = 0.0;
    int n = 0;
    for (size_t i = 0; i < spec.targets.size(); ++i) {
        size_t top = i;
        for (size_t j = 0; j < spec.targets.size(); ++j)
            if (spec.targets[j].recipe == spec.targets[i].recipe &&
                spec.targets[j].layer > spec.targets[top].layer)
                top = j;
        if (top == i) continue;
        for (int k = 0; k < 4; ++k) {
            const double d =
                (out.tone[i][k] - out.tone[top][k]) - (p.sets[i].tone[k] - p.sets[top].tone[k]);
            sum += d * d;
            ++n;
        }
    }
    out.velocity = n > 0 ? std::sqrt(sum / n) : 0.0;
    // The same measures, each layer's own against its recordings': what a
    // fit of one layer alone still holds to.
    double own = 0.0;
    for (size_t i = 0; i < spec.targets.size(); ++i)
        for (int k = 0; k < 4; ++k) {
            const double d = out.tone[i][k] - p.sets[i].tone[k];
            own += d * d;
        }
    out.ownTone = spec.targets.empty() ? 0.0 : std::sqrt(own / (4.0 * spec.targets.size()));
    Score mean;
    mean.add(out.mean, 1.0 / std::max(wsum, 1e-9));
    out.mean = mean;
    out.cost =
        out.cost / std::max(wsum, 1e-9) + spec.wVelocity * out.velocity + spec.wTone * out.ownTone;
    if (!std::isfinite(out.cost)) out.cost = 1e9;
    return out;
}

void report(const Problem& p, E::Kit& kit, Context& c) {
    const Result r = evaluate(p, kit, c);
    std::printf(
        "cost %.4f  total %.3f  (hit %.2f, body %.2f, level %.2f, wave %.2f, fine %.2f, "
        "crest %.2f, stereo %.2f, ring %.2f; velocity %.2f, tone %.2f; texture %.2f, tail %.2f, "
        "ring by bins %.2f; attack %.2f, wash %.2f, flutter %.2f)\n",
        r.cost, r.mean.total, r.mean.hit, r.mean.body, r.mean.level, r.mean.wave, r.mean.fine,
        r.mean.crest, r.mean.stereo, r.mean.ring, r.velocity, r.ownTone, r.mean.texture,
        r.mean.tail, r.mean.ringBin, r.mean.attack, r.mean.wash, r.mean.flutter);
    for (size_t i = 0; i < r.each.size(); ++i) {
        const Target& t = p.spec->targets[i];
        const Score& s = r.each[i];
        std::printf(
            "ROW r%d l%d hits %zu total %.3f hit %.2f body %.2f level %.2f wave %.2f fine "
            "%.2f crest %.2f stereo %.2f ring %.2f texture %.2f tail %.2f ringbin %.2f attack "
            "%.2f wash %.2f flutter %.2f\n",
            t.recipe, t.layer, t.hits.size(), s.total, s.hit, s.body, s.level, s.wave, s.fine,
            s.crest, s.stereo, s.ring, s.texture, s.tail, s.ringBin, s.attack, s.wash, s.flutter);
    }
    // A partial the contact's pulse hardly reaches. The pulse is a raised
    // cosine; past its main lobe (2 / its length) it has nulls, and a partial
    // fitted through one carries an amount tens of dB too large, which any
    // other pulse length (the stick, another rate) lets loose.
    for (size_t i = 0; i < r.each.size(); ++i) {
        const Target& t = p.spec->targets[i];
        const E::Model& m = kit.model[kit.recipe[t.recipe].object];
        const E::Layer& l = kit.recipe[t.recipe].layer[t.layer];
        const int length = std::max(1, static_cast<int>(std::lround(l.contact * 0.001 * kRate)));
        for (int j = 0; j < m.modes; ++j) {
            if (l.mode[j] <= -119.0) continue;
            std::complex<double> sum = 0.0;
            for (int n = 0; n < length; ++n)
                sum += (1.0 - std::cos(2.0 * kPi * (n + 0.5) / length)) / length *
                       std::polar(1.0, -2.0 * kPi * m.hz[j] * n / kRate);
            const double db = 20.0 * std::log10(std::abs(sum) + 1e-12);
            if (db < -12.0)
                std::printf(
                    "NULL r%d l%d mode %d (%.0f Hz, %.1f dB): the %.3f ms contact leaves it "
                    "%.0f dB down; no longer than %.3f ms\n",
                    t.recipe, t.layer, j, m.hz[j], l.mode[j], l.contact, -db, 1000.0 / m.hz[j]);
        }
    }
    // What the velocity term compares: the hit's and the body's tilt, the
    // crest and the centroid (six times its octaves), render beside recordings.
    for (size_t i = 0; i < r.each.size(); ++i) {
        const Target& t = p.spec->targets[i];
        std::printf("TONE r%d l%d render %.2f %.2f %.2f %.2f recordings %.2f %.2f %.2f %.2f\n",
                    t.recipe, t.layer, r.tone[i][0], r.tone[i][1], r.tone[i][2], r.tone[i][3],
                    p.sets[i].tone[0], p.sets[i].tone[1], p.sets[i].tone[2], p.sets[i].tone[3]);
    }
}

}  // namespace
