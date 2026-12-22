// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// Before the search, the bands' amounts and decays and the modes' amounts are
// set from the recordings directly. Each band's level over time, in the mean
// of a layer's recordings, is matched by the band's own two decaying parts
// through its swell: a small search of its own, with the engine's envelope
// worked out in closed form and its level calibrated against a real render,
// which also holds everything that is not being seeded (the background).
#pragma once

#include "evaluate.h"

namespace {

constexpr int kSeedSize = 1024, kSeedHop = 96, kSeedPre = 1920, kSeedTick = 16;

// Nelder and Mead's simplex search from x, its first steps `step`.
std::vector<double> nelderMead(const std::function<double(const std::vector<double>&)>& f,
                               std::vector<double> x, double step, int iterations) {
    const int n = static_cast<int>(x.size());
    std::vector<std::vector<double>> p(n + 1, x);
    std::vector<double> v(n + 1);
    for (int i = 0; i < n; ++i) p[i + 1][i] += step;
    for (int i = 0; i <= n; ++i) v[i] = f(p[i]);
    for (int it = 0; it < iterations; ++it) {
        int lo = 0, hi = 0, next = 0;
        for (int i = 0; i <= n; ++i) {
            if (v[i] < v[lo]) lo = i;
            if (v[i] > v[hi]) hi = i;
        }
        next = lo;
        for (int i = 0; i <= n; ++i)
            if (i != hi && v[i] > v[next]) next = i;
        if (std::abs(v[hi] - v[lo]) < 1e-9 * (std::abs(v[lo]) + 1e-9)) break;
        std::vector<double> mid(n, 0.0);
        for (int i = 0; i <= n; ++i)
            if (i != hi)
                for (int k = 0; k < n; ++k) mid[k] += p[i][k] / n;
        const auto along = [&](double t) {
            std::vector<double> q(n);
            for (int k = 0; k < n; ++k) q[k] = mid[k] + t * (p[hi][k] - mid[k]);
            return q;
        };
        auto q = along(-1.0);
        double fq = f(q);
        if (fq < v[lo]) {
            auto q2 = along(-2.0);
            const double f2 = f(q2);
            if (f2 < fq) {
                q = q2;
                fq = f2;
            }
        } else if (fq >= v[next]) {
            auto q2 = along(fq < v[hi] ? -0.5 : 0.5);
            const double f2 = f(q2);
            if (f2 < std::min(fq, v[hi])) {
                q = q2;
                fq = f2;
            } else {
                for (int i = 0; i <= n; ++i) {
                    if (i == lo) continue;
                    for (int k = 0; k < n; ++k) p[i][k] = p[lo][k] + 0.5 * (p[i][k] - p[lo][k]);
                    v[i] = f(p[i]);
                }
                continue;
            }
        }
        p[hi] = q;
        v[hi] = fq;
    }
    int lo = 0;
    for (int i = 0; i <= n; ++i)
        if (v[i] < v[lo]) lo = i;
    return p[lo];
}

// The power of mono x in each of the grid's slots, frame by frame from
// kSeedPre before `hit`: frames x slots.
std::vector<double> gridPower(const std::vector<double>& x, int hit, int frames,
                              const std::vector<int>& lo, const std::vector<int>& hi,
                              int size = kSeedSize, int hop = kSeedHop) {
    const int slots = static_cast<int>(lo.size());
    std::vector<double> out(static_cast<size_t>(frames) * slots), buf(size);
    Spectrum spec;
    for (int f = 0; f < frames; ++f) {
        const int start = hit - kSeedPre + f * hop - size / 2;
        for (int i = 0; i < size; ++i)
            buf[i] = at(x, start + i) * (0.5 - 0.5 * std::cos(2.0 * kPi * (i + 0.5) / size));
        fft(buf, spec);
        for (int s = 0; s < slots; ++s) {
            double e = 0.0;
            for (int j = lo[s]; j < hi[s]; ++j) e += std::norm(spec[j]);
            out[static_cast<size_t>(f) * slots + s] = e;
        }
    }
    return out;
}

// The mean of a set's recordings' grid powers: the frames at least half of
// them reach.
std::vector<double> meanPower(const Set& set, const std::vector<int>& lo,
                              const std::vector<int>& hi, int& frames, int size = kSeedSize,
                              int hop = kSeedHop, double longest = 6.0) {
    const int slots = static_cast<int>(lo.size());
    std::vector<int> each;
    for (const Reference& r : set.refs)
        each.push_back(std::min((static_cast<int>(r.mono.size()) - r.at + kSeedPre) / hop,
                                static_cast<int>(longest * kRate) / hop));
    std::vector<int> sorted = each;
    std::sort(sorted.begin(), sorted.end());
    frames = sorted[sorted.size() / 2];
    std::vector<double> sum(static_cast<size_t>(frames) * slots, 0.0);
    std::vector<int> count(frames, 0);
    for (size_t h = 0; h < set.refs.size(); ++h) {
        const int n = std::min(frames, each[h]);
        const auto p = gridPower(set.refs[h].mono, set.refs[h].at, n, lo, hi, size, hop);
        for (int f = 0; f < n; ++f) {
            ++count[f];
            for (int s = 0; s < slots; ++s)
                sum[static_cast<size_t>(f) * slots + s] += p[static_cast<size_t>(f) * slots + s];
        }
    }
    for (int f = 0; f < frames; ++f)
        for (int s = 0; s < slots; ++s)
            sum[static_cast<size_t>(f) * slots + s] /= std::max(1, count[f]);
    return sum;
}

// A band's part as the engine plays one unit of it: its level at each
// tick's end, for its decay (ms) and its swell (ticks).
std::vector<double> unitPart(double ms, int swell, int ticks) {
    std::vector<double> u(ticks);
    const double keep = std::exp(-(kSeedTick / kRate) * 1000.0 / std::max(ms, 0.05));
    double state = 0.0;
    for (int n = 0; n < ticks; ++n) {
        state = (state + E::swellAt(n + 1, swell) - E::swellAt(n, swell)) * keep;
        u[n] = state;
    }
    return u;
}

// One layer's band in the seeding.
struct SeedBand {
    std::vector<double> ref, background;  // power, by frame
    std::vector<double> weight;           // by frame; 0 where the recording says nothing
    std::vector<char> quiet;              // the recording is under its noise there
    double floor = 0.0, gain = 1.0;
    double least = 0.0;  // 60 dB under the whole sound's loudest frame
    int swellFast = 0, swellSlow = 0;
    double fastMost = 40.0, slowMost = 40.0;  // dB: the most each part may be
    std::vector<double> a, b, c;  // the two parts' squares and product through the frames' windows
};

// a, b and c for a band's decays: the sums over each frame's window of the
// fast part squared, the two parts' product, and the slow part squared.
void throughWindows(SeedBand& s, double fastMs, double slowMs, int frames, int renderHit) {
    const int ticks = (frames * kSeedHop + kSeedSize) / kSeedTick + 4;
    const auto uf = unitPart(fastMs, s.swellFast, ticks), us = unitPart(slowMs, s.swellSlow, ticks);
    std::vector<double> ff(ticks), fs(ticks), ss(ticks);
    for (int n = 0; n < ticks; ++n) {
        const double f0 = n > 0 ? uf[n - 1] : 0.0, f1 = uf[n], s0 = n > 0 ? us[n - 1] : 0.0,
                     s1 = us[n];
        ff[n] = (f0 * f0 + f0 * f1 + f1 * f1) / 3.0;
        ss[n] = (s0 * s0 + s0 * s1 + s1 * s1) / 3.0;
        fs[n] = (f0 * s0 + f1 * s1) / 3.0 + (f0 * s1 + f1 * s0) / 6.0;
    }
    static const std::vector<double> window = [] {
        std::vector<double> w(kSeedSize / kSeedTick);
        for (size_t i = 0; i < w.size(); ++i) {
            const double h = 0.5 - 0.5 * std::cos(2.0 * kPi * (i * kSeedTick + 8.5) / kSeedSize);
            w[i] = h * h;
        }
        return w;
    }();
    s.a.assign(frames, 0.0);
    s.b.assign(frames, 0.0);
    s.c.assign(frames, 0.0);
    for (int k = 0; k < frames; ++k) {
        if (s.weight[k] <= 0.0 && !s.quiet[k]) continue;
        const int first = floorDiv(renderHit - kSeedPre + k * kSeedHop - kSeedSize / 2, kSeedTick);
        for (int i = 0; i < static_cast<int>(window.size()); ++i) {
            const int n = first + i;
            if (n < 0 || n >= ticks) continue;
            s.a[k] += window[i] * ff[n];
            s.b[k] += window[i] * fs[n];
            s.c[k] += window[i] * ss[n];
        }
    }
}

// How far the band lies from the recordings with amounts f and s (gains).
double seedCost(const SeedBand& sb, double f, double s) {
    double sum = 0.0;
    for (size_t k = 0; k < sb.ref.size(); ++k) {
        if (sb.weight[k] <= 0.0 && !sb.quiet[k]) continue;
        const double sim = sb.gain * (f * f * sb.a[k] + 2.0 * f * s * sb.b[k] + s * s * sb.c[k]) +
                           sb.background[k];
        if (sb.quiet[k]) {
            // Under the recording's noise: only ringing on past it counts.
            const double d =
                10.0 * std::log10((sim + 1e-30) / (std::max(4.0 * sb.floor, sb.least) + 1e-30));
            if (d > 0.0) sum += 0.3 * d * d / (1.0 + k * kSeedHop / kRate / 0.3);
            continue;
        }
        // As the score has it: what lies 60 dB under the sound's loudest does not count.
        const double d = 10.0 * std::log10((std::max(sim, sb.least) + 1e-30) /
                                           (std::max(sb.ref[k], sb.least) + 1e-30));
        sum += sb.weight[k] * d * d;
    }
    return sum;
}

// The best amounts (dB) for the band as it stands, from (f, s), and their cost.
double seedAmounts(const SeedBand& sb, double& fdb, double& sdb) {
    const auto cost = [&](const std::vector<double>& x) {
        const double f = std::clamp(x[0], -110.0, std::max(sb.fastMost, -109.0));
        const double s = std::clamp(x[1], -110.0, std::max(sb.slowMost, -109.0));
        return seedCost(sb, std::pow(10.0, f / 20.0), std::pow(10.0, s / 20.0));
    };
    double best = 1e300;
    std::vector<double> bestX{fdb, sdb};
    for (const double start : {0.0, 12.0, -12.0}) {
        const auto x = nelderMead(cost,
                                  {std::clamp(fdb + start, -100.0, sb.fastMost - 1.0),
                                   std::clamp(sdb - start, -100.0, sb.slowMost - 1.0)},
                                  4.0, 80);
        const double v = cost(x);
        if (v < best) {
            best = v;
            bestX = x;
        }
    }
    fdb = std::clamp(bestX[0], -110.0, std::max(sb.fastMost, -109.0));
    sdb = std::clamp(bestX[1], -110.0, std::max(sb.slowMost, -109.0));
    return best;
}

struct SeedOptions {
    int rounds = 4, modeRounds = 3, threads = 8;
    double step = 0.6;
    bool taus = true, modes = true, blooms = true, verbose = false;
    std::string parts = "012";
};

void parallel(int count, int threads, const std::function<void(int, int)>& work) {
    std::atomic<int> next{0};
    std::vector<std::thread> pool;
    for (int t = 0; t < threads; ++t)
        pool.emplace_back([&, t] {
            for (int k; (k = next++) < count;) work(k, t);
        });
    for (auto& th : pool) th.join();
}

void seed(Spec& spec, const Problem& p, const SeedOptions& opt) {
    E::Kit& kit = spec.kit;
    const int o = kit.recipe[spec.targets[0].recipe].object;
    for (const Target& t : spec.targets)
        if (kit.recipe[t.recipe].object != o) {
            std::fprintf(stderr, "seed: the targets must all be one piece's\n");
            std::exit(1);
        }
    E::Model& m = kit.model[o];
    const int targets = static_cast<int>(spec.targets.size());
    // The bands seeded: those of the parts asked for that sound in a target,
    // in order of frequency, each with the bins up to half way to the next.
    std::vector<int> slotBand;
    for (int b = 0; b < m.bands; ++b) {
        if (opt.parts.find(static_cast<char>('0' + m.part[b])) == std::string::npos) continue;
        bool used = false;
        for (const Target& t : spec.targets) {
            const E::Layer& l = kit.recipe[t.recipe].layer[t.layer];
            if (l.fast[b] >= kSilent || l.slow[b] >= kSilent) used = true;
        }
        if (used) slotBand.push_back(b);
    }
    std::sort(slotBand.begin(), slotBand.end(),
              [&](int a, int b) { return m.bandHz[a] < m.bandHz[b]; });
    const int slots = static_cast<int>(slotBand.size());
    std::vector<int> lo(slots), hi(slots);
    std::vector<char> mute(E::kBands, 0);
    const double binHz = kRate / kSeedSize;
    for (int s = 0; s < slots; ++s) {
        const double hz = m.bandHz[slotBand[s]];
        const double below = s > 0
                                 ? std::sqrt(hz * m.bandHz[slotBand[s - 1]])
                                 : hz / std::sqrt(s + 1 < slots ? m.bandHz[slotBand[1]] / hz : 1.3);
        const double above = s + 1 < slots
                                 ? std::sqrt(hz * m.bandHz[slotBand[s + 1]])
                                 : hz * std::sqrt(s > 0 ? hz / m.bandHz[slotBand[s - 1]] : 1.3);
        lo[s] = std::max(1, static_cast<int>(std::lround(below / binHz)));
        hi[s] = std::min(kSeedSize / 2,
                         std::max(lo[s] + 1, static_cast<int>(std::lround(above / binHz))));
        if (s > 0 && lo[s] < hi[s - 1]) lo[s] = hi[s - 1];
        if (hi[s] <= lo[s]) hi[s] = lo[s] + 1;
        mute[slotBand[s]] = 1;
    }
    // The recordings: each target's mean power in the grid, and in the modes.
    std::vector<int> frames(targets);
    std::vector<std::vector<double>> refPower(targets);
    std::vector<std::vector<SeedBand>> band(targets, std::vector<SeedBand>(slots));
    for (int t = 0; t < targets; ++t) {
        refPower[t] = meanPower(p.sets[t], lo, hi, frames[t]);
        int wholeFrames = 0;
        const auto whole = meanPower(p.sets[t], {1}, {kSeedSize / 2}, wholeFrames);
        const double least = 1e-6 * *std::max_element(whole.begin(), whole.end());
        for (int s = 0; s < slots; ++s) {
            SeedBand& sb = band[t][s];
            sb.ref.resize(frames[t]);
            for (int k = 0; k < frames[t]; ++k)
                sb.ref[k] = refPower[t][static_cast<size_t>(k) * slots + s];
            // The recording's noise: its quietest stretch of ten frames.
            double peak = 0.0, quietest = 1e300;
            for (int k = 0; k < frames[t]; ++k) peak = std::max(peak, sb.ref[k]);
            for (int k = 0; k + 10 <= frames[t]; k += 5) {
                double mean = 0.0;
                for (int i = 0; i < 10; ++i) mean += sb.ref[k + i] / 10.0;
                quietest = std::min(quietest, mean);
            }
            sb.floor = std::max(quietest, peak * 1e-7);
            sb.least = least;
            sb.weight.assign(frames[t], 0.0);
            sb.quiet.assign(frames[t], 0);
            const int first = (kSeedPre - 288) / kSeedHop;
            for (int k = first; k < frames[t]; ++k) {
                const double sec = (k * kSeedHop - kSeedPre) / kRate;
                if (sb.ref[k] > 4.0 * sb.floor && sb.ref[k] > peak * 1e-6)
                    sb.weight[k] = 1.0 / (1.0 + std::max(sec, 0.0) / 0.3);
                else
                    sb.quiet[k] = 1;
            }
        }
    }
    // The modes' own narrow slots: 11.7 Hz bins, 10 ms apart.
    const int modeSize = 8192, modeHop = 480;
    std::vector<int> mlo(m.modes), mhi(m.modes);
    {
        const double bin = kRate / modeSize;
        double bendTop = 0.0;
        for (const Target& t : spec.targets)
            bendTop = std::max(bendTop, kit.recipe[t.recipe].layer[t.layer].bend);
        for (int j = 0; j < m.modes; ++j) {
            const double up = m.hz[j] * std::pow(2.0, 0.6 * bendTop * m.glide[j] / 12.0);
            mlo[j] = std::max(1, static_cast<int>(std::floor(m.hz[j] / bin - 1.2)));
            mhi[j] = static_cast<int>(std::ceil(up / bin + 1.2)) + 1;
        }
        for (int j = 0; j < m.modes; ++j)
            for (int i = 0; i < m.modes; ++i) {
                if (i == j || m.hz[i] <= m.hz[j]) continue;
                const int midBin = static_cast<int>(0.5 * (m.hz[i] + m.hz[j]) / bin);
                if (mhi[j] > midBin + 1 && mlo[i] <= mhi[j])
                    mhi[j] = std::max(mlo[j] + 1, midBin + 1);
            }
    }
    std::vector<double> firstMs(E::kModes);
    for (int j = 0; j < E::kModes; ++j) firstMs[j] = m.ms[j];
    std::vector<int> modeFrames(targets);
    std::vector<std::vector<double>> refModes(targets);
    if (opt.modes && m.modes > 0)
        for (int t = 0; t < targets; ++t)
            refModes[t] = meanPower(p.sets[t], mlo, mhi, modeFrames[t], modeSize, modeHop, 3.0);

    std::vector<Context> contexts(std::max(opt.threads, 1));
    std::vector<int> renderHit(targets, 0);
    const auto decayOf = [&](const Target& t, int b, bool slow) -> double& {
        if (o != E::kHat) return slow ? m.slowMs[b] : m.fastMs[b];
        const int step =
            std::clamp(static_cast<int>(std::lround(t.open * (E::kSteps - 1))), 0, E::kSteps - 1);
        return slow ? kit.hatSlow[step * E::kBands + b] : kit.hatFast[step * E::kBands + b];
    };
    const double tickMs = 1000.0 * kSeedTick / kRate;
    for (int round = 0; round < opt.modeRounds + opt.rounds; ++round) {
        // The modes first, by themselves: a drum's low end is theirs, and
        // a band set to stand in for them would leak into every other.
        const bool bandsNow = round >= opt.modeRounds && slots > 0;
        // The kit as it stands, rendered whole and without the seeded bands.
        // The kit as it stands, rendered whole; then, for each seeded band,
        // without it (its background: the modes, the other bands and what
        // they leak into its slot) and it alone (the level a unit plays at).
        std::vector<std::vector<double>> fullModes(targets);
        parallel(targets, opt.threads, [&](int t, int thread) {
            const Target& tg = spec.targets[t];
            E::Kit copy = kit;
            const int length = frames[t] * kSeedHop + kSeedSize + 4096;
            const auto mono =
                monoOf(render(contexts[thread], copy, tg.recipe, tg.layer, tg.open, length));
            renderHit[t] = hitAt(mono);
            if (opt.modes && m.modes > 0)
                fullModes[t] =
                    gridPower(mono, renderHit[t], modeFrames[t], mlo, mhi, modeSize, modeHop);
        });
        double worst = 0.0, total = 0.0;
        if (bandsNow) {
            parallel(targets * slots, opt.threads, [&](int job, int thread) {
                const int t = job / slots, sl = job % slots, b = slotBand[sl];
                const Target& tg = spec.targets[t];
                E::Kit copy = kit;
                const E::Layer& l = kit.recipe[tg.recipe].layer[tg.layer];
                const int length = frames[t] * kSeedHop + kSeedSize + 4096;
                std::vector<char> one(E::kBands, 0);
                one[b] = 1;
                const std::vector<int> slo{lo[sl]}, shi{hi[sl]};
                SeedBand& sb = band[t][sl];
                sb.background = gridPower(monoOf(render(contexts[thread], copy, tg.recipe, tg.layer,
                                                        tg.open, length, &one)),
                                          renderHit[t], frames[t], slo, shi);
                const auto own = gridPower(monoOf(render(contexts[thread], copy, tg.recipe,
                                                         tg.layer, tg.open, length, &one, true)),
                                           renderHit[t], frames[t], slo, shi);
                sb.swellFast = static_cast<int>(std::lround(l.bloomFast[m.part[b]] / tickMs));
                sb.swellSlow = static_cast<int>(std::lround(l.bloomSlow[m.part[b]] / tickMs));
                throughWindows(sb, decayOf(tg, b, false), decayOf(tg, b, true), frames[t],
                               renderHit[t]);
                const double f = std::pow(10.0, l.fast[b] / 20.0),
                             sw = std::pow(10.0, l.slow[b] / 20.0);
                double num = 0.0, den = 0.0;
                for (int k = 0; k < frames[t]; ++k) {
                    if (sb.weight[k] <= 0.0) continue;
                    num += sb.weight[k] * own[k];
                    den += sb.weight[k] *
                           (f * f * sb.a[k] + 2.0 * f * sw * sb.b[k] + sw * sw * sb.c[k]);
                }
                if (den > 1e-30 && num > 0.0) sb.gain = num / den;
                // No part may play louder by itself than four times the recordings' loudest.
                double peak = 0.0, topA = 1e-30, topC = 1e-30;
                for (int k = 0; k < frames[t]; ++k) {
                    peak = std::max(peak, sb.ref[k]);
                    topA = std::max(topA, sb.a[k]);
                    topC = std::max(topC, sb.c[k]);
                }
                sb.fastMost = 10.0 * std::log10(4.0 * peak / (sb.gain * topA) + 1e-30);
                sb.slowMost = 10.0 * std::log10(4.0 * peak / (sb.gain * topC) + 1e-30);
            });
            // The swells: each layer's and part's from a grid, the part's
            // bands' amounts refitted for each.
            if (opt.blooms && round < opt.modeRounds + 2) {
                const double grid[] = {0.0,  1.0,  2.0,   4.0,   8.0,  15.0,
                                       30.0, 60.0, 120.0, 220.0, 400.0};
                struct Job {
                    int t, part;
                };
                std::vector<Job> jobs;
                for (int t = 0; t < targets; ++t)
                    for (int g = 0; g < E::kParts; ++g) jobs.push_back({t, g});
                parallel(static_cast<int>(jobs.size()), opt.threads, [&](int job, int) {
                    const int t = jobs[job].t, g = jobs[job].part;
                    E::Layer& l = kit.recipe[spec.targets[t].recipe].layer[spec.targets[t].layer];
                    std::vector<int> mine;
                    for (int s = 0; s < slots; ++s)
                        if (m.part[slotBand[s]] == g) mine.push_back(s);
                    if (mine.empty()) return;
                    double best = 1e300, bestFast = l.bloomFast[g], bestSlow = l.bloomSlow[g];
                    for (const double fast : grid)
                        for (const double slow : grid) {
                            if (slow < fast) continue;
                            double sum = 0.0;
                            for (int s : mine) {
                                SeedBand sb = band[t][s];
                                const int b = slotBand[s];
                                sb.swellFast = static_cast<int>(std::lround(fast / tickMs));
                                sb.swellSlow = static_cast<int>(std::lround(slow / tickMs));
                                throughWindows(sb, decayOf(spec.targets[t], b, false),
                                               decayOf(spec.targets[t], b, true), frames[t],
                                               renderHit[t]);
                                double fdb = l.fast[b], sdb = l.slow[b];
                                sum += seedAmounts(sb, fdb, sdb);
                            }
                            if (sum < best * 0.98) {
                                best = sum;
                                bestFast = fast;
                                bestSlow = slow;
                            }
                        }
                    l.bloomFast[g] = bestFast;
                    l.bloomSlow[g] = bestSlow;
                    for (int s : mine) {
                        band[t][s].swellFast = static_cast<int>(std::lround(bestFast / tickMs));
                        band[t][s].swellSlow = static_cast<int>(std::lround(bestSlow / tickMs));
                    }
                });
            }
            // Each band: its decays (for all the layers that share them) and
            // each layer's amounts.
            std::vector<double> costs(slots, 0.0);
            parallel(slots, opt.threads, [&](int s, int) {
                const int b = slotBand[s];
                // The targets by the decays they share: the hi-hat's steps each have their own.
                std::map<int, std::vector<int>> groups;
                for (int t = 0; t < targets; ++t)
                    groups[o == E::kHat ? static_cast<int>(
                                              std::lround(spec.targets[t].open * (E::kSteps - 1)))
                                        : 0]
                        .push_back(t);
                for (auto& [step, members] : groups) {
                    (void)step;
                    double& fastMs = decayOf(spec.targets[members[0]], b, false);
                    double& slowMs = decayOf(spec.targets[members[0]], b, true);
                    const auto fitAll = [&](double fms, double sms, bool keep) {
                        double sum = 0.0;
                        for (int t : members) {
                            SeedBand sb = band[t][s];
                            throughWindows(sb, fms, sms, frames[t], renderHit[t]);
                            E::Layer& l =
                                kit.recipe[spec.targets[t].recipe].layer[spec.targets[t].layer];
                            if (l.fast[b] < kSilent && l.slow[b] < kSilent) continue;
                            double fdb = l.fast[b], sdb = l.slow[b];
                            sum += spec.targets[t].weight * seedAmounts(sb, fdb, sdb);
                            if (keep) {
                                // Part of the way: the bands leak into each other, and
                                // all move at once.
                                l.fast[b] += opt.step * (fdb - l.fast[b]);
                                l.slow[b] += opt.step * (sdb - l.slow[b]);
                            }
                        }
                        return sum;
                    };
                    if (opt.taus) {
                        const auto cost = [&](const std::vector<double>& x) {
                            const double sms = std::clamp(std::exp(x[1]), 3.0, 9000.0);
                            const double fms = std::clamp(std::exp(x[0]), 0.4, 0.7 * sms);
                            return fitAll(fms, sms, false);
                        };
                        const auto x =
                            nelderMead(cost, {std::log(fastMs), std::log(slowMs)}, 0.5, 60);
                        const double sms = std::clamp(std::exp(x[1]), 3.0, 9000.0);
                        const double fms = std::clamp(std::exp(x[0]), 0.4, 0.7 * sms);
                        slowMs *= std::pow(sms / slowMs, opt.step);
                        fastMs *= std::pow(fms / fastMs, opt.step);
                    }
                    costs[s] += fitAll(fastMs, slowMs, true);
                }
            });
            for (int s = 0; s < slots; ++s) {
                total += costs[s];
                worst = std::max(worst, costs[s]);
            }
        }
        // The modes: each one's amount from its level through its ring, and
        // its ring from its level's slope there.
        if (opt.modes && m.modes > 0) {
            for (int j = 0; j < m.modes; ++j) {
                double slopeSum = 0.0, slopeWeight = 0.0;
                for (int t = 0; t < targets; ++t) {
                    E::Layer& l = kit.recipe[spec.targets[t].recipe].layer[spec.targets[t].layer];
                    if (l.mode[j] < kSilent) continue;
                    const int first = (kSeedPre + 960) / modeHop;
                    const int last = std::min(
                        modeFrames[t], first + std::max(6, static_cast<int>(3.0 * m.ms[j] * 0.001 *
                                                                            kRate / modeHop)));
                    double peak = 0.0;
                    for (int k = first; k < last; ++k)
                        peak = std::max(peak, refModes[t][static_cast<size_t>(k) * m.modes + j]);
                    double diff = 0.0, norm = 0.0, sx = 0.0, sy = 0.0, sz = 0.0, sxx = 0.0,
                           sxy = 0.0, sxz = 0.0;
                    int n = 0;
                    for (int k = first; k < last; ++k) {
                        const double a = refModes[t][static_cast<size_t>(k) * m.modes + j];
                        const double b = fullModes[t][static_cast<size_t>(k) * m.modes + j];
                        if (a < peak * 3e-4) break;
                        const double da = 10.0 * std::log10(a + 1e-30),
                                     db = 10.0 * std::log10(b + 1e-30);
                        diff += da - db;
                        norm += 1.0;
                        const double x = k * modeHop / kRate;
                        sx += x;
                        sy += da;
                        sz += db;
                        sxx += x * x;
                        sxy += x * da;
                        sxz += x * db;
                        ++n;
                    }
                    if (n < 3) continue;
                    l.mode[j] = std::clamp(l.mode[j] + 0.8 * diff / norm, -110.0, 40.0);
                    const double den = n * sxx - sx * sx;
                    const double slopeRef = (n * sxy - sx * sy) / den,
                                 slopeRen = (n * sxz - sx * sz) / den;
                    if (n >= 6 && slopeRef < -1.0 && slopeRen < -1.0) {
                        slopeSum += spec.targets[t].weight *
                                    std::log(std::clamp(slopeRen / slopeRef, 0.5, 2.0));
                        slopeWeight += spec.targets[t].weight;
                    }
                }
                // A ring stays within an octave of where it started: a mode
                // shortened to follow a slot's noise would be a click.
                if (opt.taus && slopeWeight > 0.0)
                    m.ms[j] = std::clamp(m.ms[j] * std::exp(0.7 * slopeSum / slopeWeight),
                                         std::max(0.5 * firstMs[j], 20.0), 2.0 * firstMs[j]);
            }
        }
        std::fprintf(stderr, "seed round %d: %d bands, cost %.2f (worst band %.2f)\n", round + 1,
                     slots, total, worst);
        if (opt.verbose && round + 1 == opt.modeRounds + opt.rounds) {
            for (int t = 0; t < targets; ++t) {
                const E::Layer& l = kit.recipe[spec.targets[t].recipe].layer[spec.targets[t].layer];
                std::fprintf(stderr, "target %d: hit %d  blooms", t, renderHit[t]);
                for (int g = 0; g < E::kParts; ++g)
                    std::fprintf(stderr, " %.0f/%.0f", l.bloomFast[g], l.bloomSlow[g]);
                std::fprintf(stderr, "\n");
                for (int s = 0; s < slots; ++s) {
                    const int b = slotBand[s];
                    std::fprintf(stderr,
                                 "  band %2d %7.0f Hz bins %d-%d fast %6.1f dB %7.1f ms  slow "
                                 "%6.1f dB %7.1f ms  gain %.3g floor %.3g\n",
                                 b, m.bandHz[b], lo[s], hi[s], l.fast[b],
                                 decayOf(spec.targets[t], b, false), l.slow[b],
                                 decayOf(spec.targets[t], b, true), band[t][s].gain,
                                 band[t][s].floor);
                }
                for (int j = 0; j < m.modes; ++j)
                    std::fprintf(stderr, "  mode %2d %7.1f Hz bins %d-%d  %6.1f dB %7.1f ms\n", j,
                                 m.hz[j], mlo[j], mhi[j], l.mode[j], m.ms[j]);
            }
        }
    }
}

}  // namespace
