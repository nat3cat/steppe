// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// A cymbal stroke's fit, and the whole set's.
#pragma once

#include "cymbal_time.h"

namespace {

// How alike a stroke's two channels are in each group of bands: their
// spectra's correlation over the stroke (its decay time, 100 ms at the
// least and 600 at the most), at no lag.
void measureCommon(CymFit& f, const std::array<int, E::kBands>& part) {
    const Sound& ref = f.ref;
    const int n =
        std::min(ref.size(), static_cast<int>(std::clamp(0.001 * f.decayMs, 0.1, 0.6) * kRate));
    if (n < 256) return;
    std::vector<double> bl(n), br(n);
    for (int i = 0; i < n; ++i) {
        // Whole at the stroke, closed over its last third.
        const double u = static_cast<double>(i) / n;
        const double w = u < 2.0 / 3.0 ? 1.0 : 0.5 * (1.0 + std::cos(kPi * (u - 2.0 / 3.0) * 3.0));
        bl[i] = ref.l[i] * w;
        br[i] = ref.r[i] * w;
    }
    Spectrum fl, fr;
    fft(bl, fl);
    fft(br, fr);
    std::array<double, E::kParts> both{}, left{}, right{};
    for (size_t kb = 1; kb < fl.size(); ++kb) {
        const double hz = kb * kRate / n;
        if (hz < cymEdge(0) || hz >= cymEdge(E::kBands)) continue;
        const int g = std::clamp(part[cymBandOf(hz)], 0, E::kParts - 1);
        both[g] += (fl[kb] * std::conj(fr[kb])).real();
        left[g] += std::norm(fl[kb]);
        right[g] += std::norm(fr[kb]);
    }
    for (int g = 0; g < E::kParts; ++g)
        f.common[g] = std::clamp(both[g] / std::sqrt(left[g] * right[g] + 1e-30), 0.0, 0.95);
}

CymFit fitStroke(const CymTarget& t, const Sound& take, const std::array<int, E::kBands>& part) {
    CymFit f;
    f.ref = alignedOf(take);
    const Sound& ref = f.ref;
    const int n = ref.size();
    double peak = 0.0;
    for (int i = 0; i < n; ++i)
        peak = std::max(peak, std::max(std::abs(ref.l[i]), std::abs(ref.r[i])));
    f.peak = 20.0 * std::log10(peak + 1e-12);
    const bool c = t.law == 'c';
    const bool brief = t.brief;
    const std::vector<Window> wins = cymWindows(t);
    const int nw = static_cast<int>(wins.size());
    std::vector<double> tc(nw);
    for (int w = 0; w < nw; ++w) tc[w] = 0.5 * (wins[w][0] + wins[w][1]);

    // What its decay time makes of it: the share of it its sheet rings.
    f.decayMs = decayTimeMs(take);
    f.mix = sheetMixOf(f.decayMs);

    // 1. The body's modes, no band giving them more than 0.72 of what it
    // holds in any of four spans of windows. (Steps 1 to 3 are `measure`:
    // a stroke that is not all sheet is measured twice, below.)
    f.modes = bodyModes(ref, t.modes, t.modesTo, brief);
    f.own = static_cast<int>(f.modes.size());
    const std::vector<CymMode> own = f.modes;
    const BandPowers pRef = bandPowers(ref, wins, c);
    const auto measure = [&]() {
        BandPowers pBody;
        pBody.l.assign(nw, std::array<double, E::kBands>{});
        pBody.r.assign(nw, std::array<double, E::kBands>{});
        unsigned seed = 20261u + 7919u * static_cast<unsigned>(t.recipe * 4 + t.layer);
        if (!f.modes.empty()) {
            const BandPowers first = bandPowers(playModes(f.modes, n, seed), wins, c);
            std::array<double, E::kBands> scale;
            scale.fill(1.0);
            // (A stroke with lines also in its first window and its first two:
            // a line's level there is run back from where it was measured.)
            const int early = f.modes.size() > static_cast<size_t>(f.own) ? 2 : 0;
            const int spans[6][2] = {{1, 4},
                                     {3, 6},
                                     {4, std::min(8, nw)},
                                     {1, std::min(7, nw)},
                                     {0, early > 0 ? 1 : 0},
                                     {0, early}};
            for (int b = 0; b < E::kBands; ++b) {
                double top = 0.0;
                for (int w = 0; w < nw; ++w)
                    top = std::max(top, 0.5 * (pRef.l[w][b] + pRef.r[w][b]));
                for (const auto& s : spans) {
                    if (s[1] <= s[0]) continue;
                    double has = 0.0, body = 0.0;
                    for (int w = s[0]; w < std::min(s[1], nw); ++w) {
                        has += 0.5 * (pRef.l[w][b] + pRef.r[w][b]);
                        body += 0.5 * (first.l[w][b] + first.r[w][b]);
                    }
                    if (has > 1e-4 * top && body > 0.72 * has && body > 1e-20)
                        scale[b] = std::min(scale[b], std::sqrt(0.72 * has / body));
                }
            }
            for (CymMode& m : f.modes) {
                const double s = scale[cymBandOf(m.hz)];
                m.aL *= s;
                m.aR *= s;
            }
            pBody = bandPowers(playModes(f.modes, n, seed), wins, c);
        }
        Powers pl(nw), pr(nw), tot(nw);
        double peakGlobal = 0.0;
        for (int w = 0; w < nw; ++w)
            for (int b = 0; b < E::kBands; ++b) {
                pl[w][b] = std::max(pRef.l[w][b] - 0.90 * pBody.l[w][b], 0.05 * pRef.l[w][b]);
                pr[w][b] = std::max(pRef.r[w][b] - 0.90 * pBody.r[w][b], 0.05 * pRef.r[w][b]);
                tot[w][b] = 0.5 * (pl[w][b] + pr[w][b]);
                peakGlobal = std::max(peakGlobal, 0.5 * (pRef.l[w][b] + pRef.r[w][b]));
            }

        // 2. How peaky the spectrum is, early and later: what share of a band
        // is the continuum's, and how long the continuum rings against the
        // partials.
        const auto spectrumDb = [&](double from, double to, double& step) {
            const int ia = static_cast<int>(from * kRate);
            const int ib = std::min(n, static_cast<int>(to * kRate));
            std::vector<double> out;
            step = 0.0;
            if (ib - ia < 2) return out;
            const std::vector<double> w = hann(ib - ia);
            std::vector<double> mono(ib - ia);
            for (int i = 0; i < ib - ia; ++i)
                mono[i] = 0.5 * (ref.l[ia + i] + ref.r[ia + i]) * w[i];
            Spectrum s;
            fft(mono, s);
            out.resize(s.size());
            for (size_t k = 0; k < s.size(); ++k)
                out[k] = 10.0 * std::log10(std::norm(s[k]) + 1e-30);
            step = kRate / (ib - ia);
            return out;
        };
        double stepE = 0.0, stepM = 0.0;
        const std::vector<double> early =
            brief ? spectrumDb(0.015, 0.14, stepE) : spectrumDb(0.06, 0.42, stepE);
        const std::vector<double> later =
            brief ? spectrumDb(0.08, 0.30, stepM) : spectrumDb(0.42, 1.30, stepM);
        const auto contrast = [](const std::vector<double>& db, double step, double lo, double hi,
                                 double fallback) {
            std::vector<double> v;
            for (size_t k = 0; k < db.size(); ++k)
                if (k * step >= lo && k * step < hi) v.push_back(db[k]);
            if (v.size() <= 20) return fallback;
            std::sort(v.begin(), v.end());
            return shareOf(v, 0.95) - shareOf(v, 0.50);
        };
        for (int b = 0; b < E::kBands; ++b) {
            const double lo = cymEdge(b), hi = cymEdge(b + 1), mid = cymCentre(b);
            const double wlo = std::max(140.0, std::min(lo, mid - 250.0));
            const double whi = std::min(20000.0, std::max(hi, mid + 250.0));
            const double ce = contrast(early, stepE, wlo, whi, 18.0);
            const double cm = contrast(later, stepM, wlo, whi, 22.0);
            double share = std::clamp((23.0 - ce) / (c ? 21.0 : 21.5), 0.03, c ? 0.78 : 0.72);
            if (mid > 5000.0 && ce < 21.0) share = std::clamp(share + 0.05, 0.03, c ? 0.82 : 0.76);
            f.share[b] = share;
            const double apart = 0.03 * std::max(0.0, cm - ce);
            if (c)
                f.ratio[b] = cm < 15.5 && ce < 14.0 ? std::clamp(0.88 - apart, 0.65, 0.92)
                                                    : std::clamp(0.56 - apart, 0.30, 0.70);
            else
                f.ratio[b] = std::clamp(0.55 - apart, 0.30, 0.65);
        }

        // 3. Each band: its partials and its continuum together, then its fast
        // attack and its two channels.
        const double tauLeast = c ? 0.010 : 0.012;
        for (int b = 0; b < E::kBands; ++b) {
            std::vector<double> raw(nw), sig(nw), a(nw);
            double rawMost = 0.0;
            for (int w = 0; w < nw; ++w) {
                raw[w] = tot[w][b];
                rawMost = std::max(rawMost, raw[w]);
            }
            // The recording's own floor, where a top band's tail has flattened out.
            double floor = 0.0;
            if (cymCentre(b) > 10000.0 && nw >= 3 && raw[nw - 1] > raw[nw - 2] * 0.55 &&
                raw[nw - 1] < rawMost * 0.05)
                floor = std::min(raw[nw - 1], raw[nw - 2]);
            double sigMost = 0.0;
            for (int w = 0; w < nw; ++w) {
                sig[w] = std::max(0.0, raw[w] - 0.85 * floor);
                a[w] = std::sqrt(sig[w] + 1e-24);
                sigMost = std::max(sigMost, sig[w]);
            }
            const double least = std::max({sigMost * 1.5e-4, peakGlobal * 2.5e-7, floor * 0.40});
            int pk = 1;
            for (int w = 2; w < std::min(6, nw); ++w)
                if (a[w] > a[pk]) pk = w;
            std::vector<int> valid;
            for (int w = pk; w < nw && sig[w] > least; ++w) valid.push_back(w);

            double ts = 0.0;
            if (valid.size() >= 2) {
                double sw = 0, sx = 0, sy = 0;
                for (int w : valid) {
                    const double wt = std::exp(-0.35 * (tc[w] - tc[pk]));
                    sw += wt;
                    sx += wt * (tc[w] - tc[pk]);
                    sy += wt * std::log(a[w]);
                }
                const double xm = sx / sw, ym = sy / sw;
                double num = 0, den = 0;
                for (int w : valid) {
                    const double wt = std::exp(-0.35 * (tc[w] - tc[pk]));
                    const double x = tc[w] - tc[pk] - xm;
                    num += wt * x * (std::log(a[w]) - ym);
                    den += wt * x * x;
                }
                const double slope = num / (den + 1e-12);
                ts = std::clamp(-1.0 / std::min(slope, -0.18), c && brief ? 0.012 : 0.025, 4.0);
            } else if (a[0] > a[1] * 1.15) {
                const double slope =
                    std::log(std::max(a[1], 1e-12) / std::max(a[0], 1e-12)) / (tc[1] - tc[0]);
                ts = std::clamp(-1.0 / std::min(slope, -1.0), c ? 0.010 : 0.015, 0.30);
            } else {
                ts = c && brief ? 0.04 : 0.08;
            }
            // The air takes the very top: no ring above 15 kHz longer than this.
            double cap = 4.0;
            if (cymCentre(b) > 15000.0)
                cap = std::min(cap, 0.28 * std::pow(15000.0 / cymCentre(b), 1.6));
            ts = std::min(ts, cap);

            double tb = c ? 0.003 : 0.004, beta = 0.0;
            if (!(c && brief) && pk >= 2 && a[pk] > a[0] * 1.12) {
                tb = std::clamp(tc[pk] * 0.42, 0.008, 0.16);
                beta = 0.90;
            }
            const double share = f.share[b], ratio = f.ratio[b];
            const double kBase =
                share > 1e-4 ? std::sqrt(share / std::max(1.0 - share, 1e-4)) : 0.0;
            std::vector<int> fit = valid;
            if (fit.size() < 2) fit.assign(1, pk);
            std::vector<double> wFit, lp;
            double wSum = 0.0;
            for (int w : fit) {
                wFit.push_back(std::exp(-0.25 * (tc[w] - tc[fit[0]])));
                lp.push_back(std::log(sig[w] + 1e-24));
                wSum += wFit.back();
            }
            const double g0 = std::max(c ? 0.010 : 0.015, ts * (c ? 0.50 : 0.55));
            const double g1 = std::min(cap, std::max(c ? 0.04 : 0.05, ts * 2.5));
            double bestErr = 1e30;
            double saM = a[pk], tauM = ts, saT = 0.0, tauT = std::max(tauLeast, ts * ratio);
            for (int g = 0; g < 28; ++g) {
                const double tm = g == 27 ? g1 : g0 * std::pow(g1 / g0, g / 27.0);
                const double tt = std::max(tauLeast, tm * ratio);
                // Where the continuum's share is counted: early, but never
                // before the band's peak nor after its last window.
                double te =
                    std::min(std::max(std::min(c ? 0.11 : 0.14, (c ? 0.55 : 0.65) * tt), tc[pk]),
                             c ? 0.14 : 0.18);
                if (valid.size() >= 2) te = std::min(te, tc[valid.back()]);
                const double gmE = envShape(te, tm, tb, beta), gtE = envShape(te, tt, tb, beta);
                const double k = kBase > 0.0 && gtE > 1e-5 ? std::clamp(kBase * (gmE / gtE), 0.0,
                                                                        kBase * (c ? 1.30 : 1.45))
                                                           : 0.0;
                std::vector<double> lh(fit.size());
                double mean = 0.0;
                for (size_t i = 0; i < fit.size(); ++i) {
                    const double gm = envShape(tc[fit[i]], tm, tb, beta);
                    const double gt = envShape(tc[fit[i]], tt, tb, beta);
                    lh[i] = std::log(gm * gm + (k * gt) * (k * gt) + 1e-30);
                    mean += wFit[i] * (lp[i] - lh[i]);
                }
                mean /= wSum;
                double err = 0.0;
                for (size_t i = 0; i < fit.size(); ++i) {
                    const double d = mean + lh[i] - lp[i];
                    err += wFit[i] * d * d;
                }
                if (err < bestErr) {
                    bestErr = err;
                    saM = std::exp(0.5 * mean);
                    saT = saM * k;
                    tauM = tm;
                    tauT = tt;
                }
            }
            const auto total = [&](double at) {
                const double gm = saM * envShape(at, tauM, tb, beta);
                const double gt = saT * envShape(at, tauT, tb, beta);
                return gm * gm + gt * gt;
            };
            // A band with one window above its floor has nothing to tell the
            // rings apart by, and its level run back to the stroke from that
            // one window can come out as anything: such a band keeps its
            // first estimate of the ring and stays under what was measured.
            if (valid.size() < 2) {
                const double k = saM > 0.0 ? saT / saM : 0.0;
                tauM = ts;
                tauT = std::max(tauLeast, ts * ratio);
                const double gm = envShape(tc[pk], tauM, tb, beta);
                const double gt = envShape(tc[pk], tauT, tb, beta);
                saM = a[pk] / std::sqrt(gm * gm + k * k * gt * gt + 1e-30);
                saT = saM * k;
                double over = 1.0;
                for (int w = 0; w < nw; ++w)
                    over = std::max(over, total(tc[w]) / std::max(sig[w], least + 1e-24));
                saM /= std::sqrt(over);
                saT /= std::sqrt(over);
            }
            const double rem0 = std::max(0.0, sig[0] - total(tc[0]));
            const double rem1 = std::max(0.0, sig[1] - total(tc[1]));
            double fa = 0.0, tf = c ? 0.010 : 0.012;
            if (rem0 > 1e-18) {
                if (rem1 > 1e-18 && rem1 < rem0 * 0.85)
                    tf = std::clamp(-(tc[1] - tc[0]) / (0.5 * std::log(rem1 / rem0)),
                                    c ? 0.003 : 0.004, 0.045);
                else
                    tf = c ? (brief ? 0.010 : 0.012) : 0.014;
                const double len = wins[0][1] - wins[0][0];
                const double avg = (tf / (2.0 * len)) * (1.0 - std::exp(-2.0 * len / tf));
                fa = std::sqrt(rem0 / std::max(avg, c ? 0.04 : 0.05));
            }
            f.fast[b] = fa;
            f.fastTau[b] = tf;
            f.modal[b] = saM;
            f.modalTau[b] = tauM;
            f.turb[b] = saT;
            f.turbTau[b] = tauT;
            f.bloom[b] = tb;
            f.beta[b] = beta;
            double sl = 0.0, sr = 0.0;
            for (int w = 1; w < std::min(7, nw); ++w) {
                sl += pl[w][b];
                sr += pr[w][b];
            }
            f.ild[b] = std::clamp(std::sqrt(sr / (sl + 1e-24)), std::pow(10.0, -3.5 / 20.0),
                                  std::pow(10.0, 3.5 / 20.0));
        }
    };
    measure();
    for (const CymMode& m : f.modes) f.ownAmp.push_back(std::hypot(m.aL, m.aR));
    f.lawFast = f.fastTau;
    f.lawSlow = f.modalTau;
    f.lawTurb = f.turbTau;

    // 4. A stroke that is not all sheet: its lines beside its body's modes
    // and its bands measured again with them (the rings above, which the
    // hi-hat's pedal law is made of, are the measure without them, so the
    // law is what it was), then its bands again in time.
    if (f.mix < 1.0) {
        f.onsetMs = onsetTimes(ref, part);
        const std::vector<CymMode> lines =
            grainModes(ref, own, f.decayMs, f.mix, E::kBody - f.own, f.onsetMs, part);
        if (!lines.empty()) {
            f.modes = own;
            f.modes.insert(f.modes.end(), lines.begin(), lines.end());
            measure();
        }
        refineInTime(t, f, part);
        measureCommon(f, part);
    }
    return f;
}

// A list made to rise: the nearest one that never falls (pooling whatever
// falls into its mean).
void rising(std::vector<double>& v) {
    std::vector<double> value, weight;
    for (double x : v) {
        value.push_back(x);
        weight.push_back(1.0);
        while (value.size() > 1 && value[value.size() - 2] > value.back()) {
            const double w = weight[weight.size() - 2] + weight.back();
            const double m = (value[value.size() - 2] * weight[weight.size() - 2] +
                              value.back() * weight.back()) /
                             w;
            value.pop_back();
            weight.pop_back();
            value.back() = m;
            weight.back() = w;
        }
    }
    size_t at = 0;
    for (size_t i = 0; i < value.size(); ++i)
        for (int q = 0; q < static_cast<int>(weight[i] + 0.5); ++q) v[at++] = value[i];
}

// An articulation's layer by itself and dry, `frames` long from the stroke,
// at its recording's level.
Sound renderDry(Context& c, E::Kit& kit, int recipe, int layer, double open, int frames) {
    D::CurrentScope scope(&c.instance);
    const E::Recipe& r = kit.recipe[recipe];
    const int o = r.object;
    const E::Layer& l = r.layer[layer];
    E::Controls ctl;
    ctl.humanize = 0.0;
    ctl.sympathetic = 0.0;
    ctl.dynamics = 0.0;
    E::Engine& e = *c.engine;
    E::prepareEngine(e, kit, ctl, kRate);
    e.obj[o].open = open;
    e.obj[o].openTo = open;
    E::stroke(e, kit, ctl, 0, recipe, -1.0, l.vel, l.vel, 0.0, false);
    Sound y;
    y.l.assign(frames, 0.0);
    y.r.assign(frames, 0.0);
    for (int at = 0; at < frames; at += e.tick) {
        E::tickEngine(e, kit, ctl);
        const int n = std::min(e.tick, frames - at);
        S::Array<E::Frame, E::kMaxTick> dry;
        if (e.obj[o].ringing) {
            E::renderObject(e, kit, o, 0, n);
            for (int i = 0; i < n; ++i) dry[i] = e.out[i];
        }
        for (int s = 0; s < E::kSheetBuses; ++s) E::renderSheetBus(e, s, dry, 0, n);
        for (int i = 0; i < n; ++i) {
            y.l[at + i] = dry[i].l;
            y.r[at + i] = dry[i].r;
        }
    }
    return y;
}

// Where the hi-hat's pedal is for an articulation: its step's, the chick's
// closed, the foot splash's open.
double openOf(int recipe) {
    if (recipe >= E::rHat && recipe < E::rHat + E::kSteps)
        return (recipe - E::rHat) / static_cast<double>(E::kSteps - 1);
    return recipe == E::rHatSplash ? 1.0 : 0.0;
}

int fitCymbals(const std::string& dir, const std::string& renders, bool verbose) {
    auto kit = std::make_unique<E::Kit>();
    E::fittedKit(*kit);
    E::Kit& k = *kit;
    std::vector<CymFit> fits(kCymCount);
    std::vector<char> found(kCymCount, 0);
    parallel(kCymCount, static_cast<int>(std::max(1u, std::thread::hardware_concurrency())),
             [&](int i, int) {
                 const std::string path = dir + "/" + kCymTargets[i].prefix + "_1.wav";
                 if (!std::filesystem::exists(path)) return;
                 const E::Model& m = k.model[k.recipe[kCymTargets[i].recipe].object];
                 std::array<int, E::kBands> part{};
                 for (int b = 0; b < E::kBands; ++b) part[b] = m.part[b];
                 fits[i] = fitStroke(kCymTargets[i], readWav(path), part);
                 found[i] = 1;
             });
    for (int i = 0; i < kCymCount; ++i)
        if (found[i] == 0) {
            std::fprintf(stderr, "fit-cymbals: no %s_1.wav in %s\n", kCymTargets[i].prefix,
                         dir.c_str());
            return 1;
        }
    const E::Controls resting;
    for (int o = E::kHat; o <= E::kBell; ++o) {
        std::vector<int> own;
        for (int i = 0; i < kCymCount; ++i)
            if (k.recipe[kCymTargets[i].recipe].object == o) own.push_back(i);
        if (own.empty()) continue;
        E::Model& m = k.model[o];
        // The piece as the engine needs it: no modes or noise of its own
        // (its strokes bring them), its bands' groups, where it stands and
        // how a hand chokes it as they were.
        m.modes = 0;
        m.bands = E::kBands;
        m.hp = 0.0;
        m.lidHz = 0.0;
        m.offsetMs = 0.0;
        m.offsetSpread = 0.0;
        m.shimmer = 0.0;
        for (int g = 0; g < E::kParts; ++g) m.ildFast[g] = m.ildSlow[g] = m.common[g] = 0.0;
        for (int b = 0; b < E::kBands; ++b) {
            m.bandHz[b] = E::sheetBandHz(b);
            m.bandQ[b] = 4.0;
        }
        // Its draws: each way its strokes' partials are counted and spread.
        m.drawModes.fill(0);
        m.drawSigma.fill(3.8);
        m.sheetModes = 0;
        m.sheetQSpread = 0.26;
        int draws = 0;
        std::vector<int> drawOf(kCymCount, 0);
        for (int i : own) {
            const CymTarget& t = kCymTargets[i];
            int d = 0;
            while (d < draws && !(m.drawModes[d] == t.partials && m.drawSigma[d] == t.sigma)) ++d;
            if (d == draws) {
                if (draws >= E::kDraws) {
                    std::fprintf(stderr, "fit-cymbals: piece %d has more than %d draws\n", o,
                                 E::kDraws);
                    return 1;
                }
                m.drawModes[d] = t.partials;
                m.drawSigma[d] = t.sigma;
                ++draws;
            }
            drawOf[i] = d;
            m.sheetModes = std::max(m.sheetModes, t.partials);
        }
        // A mode that several of the piece's strokes ring is one mode: the
        // strokes' measures of it, a hertz or so apart, take the loudest's.
        // The bodies' own modes first, among themselves; then the short
        // strokes' lines, which take an own mode's frequency where one is as
        // near and otherwise the loudest line's (so no line moves a mode
        // of a stroke that has none).
        struct Seen {
            double hz, amp;
            int stroke, mode;
        };
        const auto apart = [](double hz) { return std::max(1.0, 0.0015 * hz); };
        const auto pool = [&](std::vector<Seen>& seen) {
            std::sort(seen.begin(), seen.end(),
                      [](const Seen& a, const Seen& b) { return a.hz < b.hz; });
            for (size_t a = 0; a < seen.size();) {
                size_t z = a + 1;
                while (z < seen.size() && seen[z].hz - seen[a].hz <= apart(seen[a].hz)) ++z;
                size_t loud = a;
                for (size_t q = a; q < z; ++q)
                    if (seen[q].amp > seen[loud].amp) loud = q;
                for (size_t q = a; q < z; ++q) {
                    seen[q].hz = seen[loud].hz;
                    fits[seen[q].stroke].modes[seen[q].mode].hz = seen[loud].hz;
                }
                a = z;
            }
        };
        std::vector<Seen> seen, lines;
        for (int i : own)
            for (size_t j = 0; j < fits[i].modes.size(); ++j) {
                const CymMode& cm = fits[i].modes[j];
                if (static_cast<int>(j) < fits[i].own)
                    seen.push_back({cm.hz, fits[i].ownAmp[j], i, static_cast<int>(j)});
                else
                    lines.push_back({cm.hz, std::hypot(cm.aL, cm.aR), i, static_cast<int>(j)});
            }
        pool(seen);
        std::vector<Seen> loose;
        for (const Seen& line : lines) {
            const Seen* near = nullptr;
            for (const Seen& mode : seen)
                if (std::abs(mode.hz - line.hz) <= apart(mode.hz) &&
                    (near == nullptr || std::abs(mode.hz - line.hz) < std::abs(near->hz - line.hz)))
                    near = &mode;
            if (near != nullptr)
                fits[line.stroke].modes[line.mode].hz = near->hz;
            else
                loose.push_back(line);
        }
        pool(loose);
        const double place = E::placeOf(k, resting, o);
        const double panL = E::panLeft(place), panR = E::panRight(place);
        for (int i : own) {
            const CymTarget& t = kCymTargets[i];
            const CymFit& f = fits[i];
            E::Layer& l = k.recipe[t.recipe].layer[t.layer];
            l.vel = t.vel;
            l.level = -f.peak;
            l.bend = 0.0;
            l.damp = 0.0;
            l.thump = -120.0;
            l.sheetMix = f.mix;
            l.click = f.mix < 1.0 ? f.click : 0.0;
            for (int g = 0; g < E::kParts; ++g) {
                l.bloomFast[g] = f.swellFast[g];
                l.bloomSlow[g] = f.swellSlow[g];
                l.common[g] = f.mix < 1.0 ? f.common[g] : 0.0;
            }
            l.mode.fill(-120.0);
            const auto db = [&](double amp) {
                return amp > 1e-9 ? std::clamp(20.0 * std::log10(amp) - l.level, -120.0, 60.0)
                                  : -120.0;
            };
            for (int b = 0; b < E::kBands; ++b) {
                l.fast[b] = db(f.fast[b]);
                l.slow[b] = db(f.modal[b]);
                l.turb[b] = db(f.turb[b]);
                l.fastMs[b] = 1000.0 * f.fastTau[b];
                l.slowMs[b] = 1000.0 * f.modalTau[b];
                l.turbMs[b] = 1000.0 * f.turbTau[b];
                l.bloomMs[b] = 1000.0 * f.bloom[b];
                l.beta[b] = f.beta[b];
                // The band's two channels, past where the piece stands.
                l.ild[b] = 20.0 * std::log10(f.ild[b] * panL / panR);
            }
            E::Body& body = k.body[i];
            body.modes = static_cast<int>(std::min<size_t>(f.modes.size(), E::kBody));
            for (int j = 0; j < body.modes; ++j) {
                const CymMode& cm = f.modes[j];
                body.hz[j] = cm.hz;
                body.ms[j] = 1000.0 * cm.tau;
                body.riseMs[j] = 1000.0 * cm.rise;
                // Its two channels past where the piece stands: how much
                // there is of it, and where between them.
                const double al = cm.aL / panL, ar = cm.aR / panR;
                body.level[j] = db(std::hypot(al, ar));
                body.side[j] = std::atan2(ar, al);
                body.turn[j] = cm.lead;
            }
            l.body = i;
            l.draw = drawOf[i];
        }
    }
    // The hi-hat's pedal: each step's hard stroke's rings, made to grow from
    // closed to open. They are a law only (a stroke rings as its own
    // recording does): what a band's ring is times when the pedal moves
    // from one place to another under it. The rings are the windows' own:
    // a short stroke fitted again in time gives its low, late tail a ring
    // of its own, which is no measure of how fast the plates close.
    for (int b = 0; b < E::kBands; ++b)
        for (int which = 0; which < 3; ++which) {
            std::vector<double> v(E::kSteps);
            for (int s = 0; s < E::kSteps; ++s) {
                const E::Recipe& r = k.recipe[E::rHat + s];
                const int layer = std::min(1, r.layers - 1);
                const E::Layer& l = r.layer[layer];
                double ms = which == 0 ? l.fastMs[b] : which == 1 ? l.slowMs[b] : l.turbMs[b];
                for (int i = 0; i < kCymCount; ++i)
                    if (kCymTargets[i].recipe == E::rHat + s && kCymTargets[i].layer == layer)
                        ms = 1000.0 * (which == 0   ? fits[i].lawFast[b]
                                       : which == 1 ? fits[i].lawSlow[b]
                                                    : fits[i].lawTurb[b]);
                v[s] = std::log(std::max(ms, 1.0));
            }
            rising(v);
            for (int s = 0; s < E::kSteps; ++s)
                (which == 0 ? k.hatFast : (which == 1 ? k.hatSlow : k.hatTurb))[s * E::kBands + b] =
                    std::exp(v[s]);
        }
    {
        std::vector<double> v(E::kSteps);
        for (int s = 0; s < E::kSteps; ++s) {
            const E::Recipe& r = k.recipe[E::rHat + s];
            const E::Layer& l = r.layer[std::min(1, r.layers - 1)];
            // (Its body's own modes: a short stroke's lines ring as the
            // stroke does, and are no measure of the plates.)
            std::vector<double> rings;
            if (l.body >= 0)
                for (int j = 0; j < std::min(k.body[l.body].modes, fits[l.body].own); ++j)
                    rings.push_back(k.body[l.body].ms[j]);
            if (rings.empty())
                for (int b = 0; b < 8; ++b) rings.push_back(l.slowMs[b]);
            v[s] = std::log(std::max(medianOf(rings), 1.0));
        }
        rising(v);
        for (int s = 0; s < E::kSteps; ++s) k.hatModeMs[s] = std::exp(v[s]);
    }
    for (int b = 0; b < E::kBands; ++b) {
        k.model[E::kHat].fastMs[b] = k.hatFast[(E::kSteps - 1) * E::kBands + b];
        k.model[E::kHat].slowMs[b] = k.hatSlow[(E::kSteps - 1) * E::kBands + b];
    }

    // Each stroke as the engine plays it, dry, against its recording: the
    // bands' levels in the fit's own windows (those within 45 dB of the
    // recording's loudest), and their mean difference in three ranges.
    Context c;
    for (int i = 0; i < kCymCount; ++i) {
        const CymTarget& t = kCymTargets[i];
        const CymFit& f = fits[i];
        Sound y = renderDry(c, k, t.recipe, t.layer, openOf(t.recipe), f.ref.size());
        // Its level: the stroke as played is as loud as its recording over
        // their first second and a half. (The fit matches each band's
        // power window by window, and what it leaves over, most of all in
        // the first milliseconds of a short hard stroke, would otherwise
        // set one stroke louder against the rest than it was recorded.)
        {
            const int span = std::min(f.ref.size(), static_cast<int>(1.5 * kRate));
            double want = 0.0, got = 0.0;
            for (int q = 0; q < span; ++q) {
                want += f.ref.l[q] * f.ref.l[q] + f.ref.r[q] * f.ref.r[q];
                got += y.l[q] * y.l[q] + y.r[q] * y.r[q];
            }
            const double trim = want > 0.0 && got > 0.0 ? 10.0 * std::log10(want / got) : 0.0;
            k.recipe[t.recipe].layer[t.layer].level += trim;
            const double g = std::pow(10.0, trim / 20.0);
            for (int q = 0; q < y.size(); ++q) {
                y.l[q] *= g;
                y.r[q] *= g;
            }
        }
        if (!renders.empty()) {
            writeWav(renders + "/" + t.prefix + "_fit.wav", y);
            writeWav(renders + "/" + t.prefix + "_ref.wav", f.ref);
        }
        const std::vector<Window> wins = cymWindows(t);
        const BandPowers want = bandPowers(f.ref, wins, true), got = bandPowers(y, wins, true);
        double top = 0.0;
        for (size_t w = 0; w < wins.size(); ++w)
            for (int b = 0; b < E::kBands; ++b)
                top = std::max(top, 0.5 * (want.l[w][b] + want.r[w][b]));
        double sum = 0.0, count = 0.0;
        double range[3] = {0, 0, 0}, in[3] = {0, 0, 0};
        for (size_t w = 0; w < wins.size(); ++w)
            for (int b = 0; b < E::kBands; ++b) {
                const double a = 0.5 * (want.l[w][b] + want.r[w][b]);
                if (a < top * 3.2e-5) continue;
                const double d = 10.0 * std::log10(0.5 * (got.l[w][b] + got.r[w][b]) / a + 1e-30);
                sum += d * d;
                count += 1.0;
                const int g = b < 9 ? 0 : (b < 19 ? 1 : 2);
                range[g] += d;
                in[g] += 1.0;
            }
        std::fprintf(stderr,
                     "fit-cymbals: %-22s %2d modes, %2zu lines, bands rms %.2f dB (low %+.1f mid "
                     "%+.1f high %+.1f)\n",
                     t.prefix, f.own, f.modes.size() - f.own, std::sqrt(sum / std::max(count, 1.0)),
                     range[0] / std::max(in[0], 1.0), range[1] / std::max(in[1], 1.0),
                     range[2] / std::max(in[2], 1.0));
        std::fprintf(stderr, "fit-cymbals: %-22s decay %.0f ms, sheetMix %.2f", t.prefix, f.decayMs,
                     f.mix);
        if (f.mix < 1.0)
            std::fprintf(stderr,
                         ", in time rms %.2f dB, first tick %+.1f dB, click %.2f, swells "
                         "%.0f/%.0f %.0f/%.0f %.0f/%.0f ms, onsets %.1f %.1f %.1f ms, common %.2f "
                         "%.2f %.2f",
                         f.fineDb, f.clickDb, f.click, f.swellFast[0], f.swellSlow[0],
                         f.swellFast[1], f.swellSlow[1], f.swellFast[2], f.swellSlow[2],
                         f.onsetMs[0], f.onsetMs[1], f.onsetMs[2], f.common[0], f.common[1],
                         f.common[2]);
        std::fprintf(stderr, "\n");
        if (verbose) {
            for (int b = 0; b < E::kBands; ++b)
                std::fprintf(stderr, "BAND %s %d %.6g %.6g %.6g %.6g %.6g %.6g %.6g %.6g %.6g\n",
                             t.prefix, b, f.fast[b], f.fastTau[b], f.modal[b], f.modalTau[b],
                             f.turb[b], f.turbTau[b], f.bloom[b], f.beta[b], f.ild[b]);
            for (const CymMode& cm : f.modes)
                std::fprintf(stderr, "MODE %s %.4f %.6g %.6g %.6g %.6g %.6g\n", t.prefix, cm.hz,
                             cm.tau, cm.rise, cm.aL, cm.aR, cm.lead);
        }
    }
    emit(k);
    return 0;
}

}  // namespace
