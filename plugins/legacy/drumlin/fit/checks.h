// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// What is checked and timed of the engine itself.
#pragma once

#include "emit.h"

namespace {

// The sheet, checked. First its pipeline alone: one partial that does not
// decay, through its kernel, the inverse FFT, the window and the overlap,
// against the sine it should be (least squares fits its amplitude and phase;
// what is left over must be 70 dB under it). Then every cymbal's hardest
// stroke at five rates: nothing in it grows once its blooms are over, and
// it comes to rest.
int sheetCheck(const E::Kit& fitted) {
    bool ok = true;
    for (const double rate : {44100.0, 48000.0, 96000.0}) {
        auto kit = std::make_unique<E::Kit>(fitted);
        kit->model[E::kRide1].sheetModes = 1;
        D::Instance instance;
        instance.sampleRate = rate;
        instance.maxBlockSize = 4096;
        D::CurrentScope scope(&instance);
        auto engine = std::make_unique<E::Engine>();
        E::Engine& e = *engine;
        E::Controls ctl;
        E::sizeSheets(e, *kit, rate, false);
        E::prepareEngine(e, *kit, ctl, rate);
        E::Sheet& sh = e.sheet[E::sheetOf(E::kRide1)];
        E::SheetBus& bus = e.bus[0];
        double worst = -1e9;
        for (const double hz : {997.3, 4321.7, 11025.5}) {
            sh.count = 1;
            sh.hz[0] = static_cast<float>(hz);
            sh.band[0] = 0;
            sh.cls[0] = 0;
            // The left channel as it is, the right at half and turned by 0.3.
            sh.gl[0] = 1.0f;
            sh.rr[0] = static_cast<float>(0.5 * std::cos(0.3));
            sh.ri[0] = static_cast<float>(0.5 * std::sin(0.3));
            sh.phi[0] = 0.125;
            E::placeSheet(e, sh, 1.0);
            sh.kS.fill(1.0);
            sh.kTr.fill(0.0);
            sh.kY.fill(1.0);
            sh.sRe[0] = 0.6;
            sh.sIm[0] = 0.8;
            sh.yRe[0] = sh.yIm[0] = 0.0;
            sh.ready = 0;
            sh.heard = true;
            sh.bandL.fill(0.5);
            sh.bandR.fill(0.5);
            bus.re.fill(0.0f);
            bus.im.fill(0.0f);
            bus.olaL.fill(0.0f);
            bus.olaR.fill(0.0f);
            e.writeAt = e.hop;
            std::vector<double> left, right;
            const int hops = 24;
            for (int h = 0; h < hops; ++h) {
                // The frame made in hop h plays from hop h + 1, as in the engine.
                E::runSheetModes(e, sh, bus, 0, 1);
                E::sheetOrder(e, bus, 0, e.size);
                for (int p = 0; p < E::sheetPasses(e); ++p) E::sheetPass(e, bus, p);
                E::sheetOverlap(e, bus, 0, e.size);
                const int from = (h * e.hop) & e.mask;
                for (int i = 0; i < e.hop; ++i) {
                    const int at = (from + i) & e.mask;
                    left.push_back(bus.olaL[at]);
                    right.push_back(bus.olaR[at]);
                    bus.olaL[at] = 0.0f;
                    bus.olaR[at] = 0.0f;
                }
                e.writeAt = (e.writeAt + e.hop) & e.mask;
            }
            // From hop 6 on every sample has all four of its frames.
            for (int ch = 0; ch < 2; ++ch) {
                const std::vector<double>& x = ch == 0 ? left : right;
                const int a = 6 * e.hop, b = static_cast<int>(x.size());
                double scc = 0, sss = 0, scs = 0, sxc = 0, sxs = 0, sxx = 0;
                for (int n = a; n < b; ++n) {
                    const double w = 2.0 * kPi * hz * n / rate;
                    const double cn = std::cos(w), sn = std::sin(w);
                    scc += cn * cn;
                    sss += sn * sn;
                    scs += cn * sn;
                    sxc += x[n] * cn;
                    sxs += x[n] * sn;
                    sxx += x[n] * x[n];
                }
                const double det = scc * sss - scs * scs;
                const double ca = (sxc * sss - sxs * scs) / det;
                const double sa = (sxs * scc - sxc * scs) / det;
                double res = 0.0;
                for (int n = a; n < b; ++n) {
                    const double w = 2.0 * kPi * hz * n / rate;
                    const double d = x[n] - ca * std::cos(w) - sa * std::sin(w);
                    res += d * d;
                }
                const double amp = std::hypot(ca, sa);
                const double want = ch == 0 ? 1.0 * 0.5 * 2.0 : 0.5 * 0.5 * 2.0;  // |s| g gain 2
                const double null = 10.0 * std::log10(res / std::max(sxx, 1e-300) + 1e-300);
                worst = std::max(worst, null);
                std::printf(
                    "SHEET %6.0f Hz partial %8.1f Hz %s: amplitude %.4f (want %.4f), "
                    "null %.1f dB\n",
                    rate, hz, ch == 0 ? "L" : "R", amp, want, null);
                ok = ok && null < -70.0 && std::abs(20.0 * std::log10(amp / want)) < 0.05;
            }
        }
        std::printf("SHEET %6.0f Hz: worst null %.1f dB: %s\n", rate, worst,
                    worst < -70.0 ? "ok" : "FAILED");
    }
    for (const double rate : {44100.0, 48000.0, 88200.0, 96000.0, 192000.0}) {
        for (int o = E::kHat; o <= E::kBell; ++o) {
            std::vector<int> recipes;
            for (int i = 0; i < E::kRecipes; ++i)
                if (fitted.recipe[i].layers > 0 && fitted.recipe[i].object == o)
                    recipes.push_back(i);
            if (recipes.empty() || fitted.model[o].sheetModes <= 0) continue;
            auto kit = std::make_unique<E::Kit>(fitted);
            D::Instance instance;
            instance.sampleRate = rate;
            instance.maxBlockSize = 4096;
            D::CurrentScope scope(&instance);
            auto engine = std::make_unique<E::Engine>();
            E::Engine& e = *engine;
            E::Controls ctl;
            E::sizeSheets(e, *kit, rate, false);
            E::prepareEngine(e, *kit, ctl, rate);
            if (o == E::kHat) {
                e.obj[o].open = e.obj[o].openTo = 1.0;
            }
            E::Sheet& sh = e.sheet[E::sheetOf(o)];
            // The longest it may ring: every stroke's bands' slowest class,
            // its continuum, its body's modes and its blooms, to 110 dB under
            // a full-scale stroke, and a second.
            double longest = 0.0;
            double bloom = 0.0;
            for (int i : recipes)
                for (int n = 0; n < kit->recipe[i].layers; ++n) {
                    const E::Layer& l = kit->recipe[i].layer[n];
                    for (int b = 0; b < E::kBands; ++b) {
                        longest = std::max(longest,
                                           std::min(5.0, 0.001 * l.slowMs[b] *
                                                             std::exp(kit->model[o].sheetQSpread)));
                        longest = std::max(longest, 0.001 * l.turbMs[b]);
                        bloom = std::max(bloom, 0.001 * l.bloomMs[b]);
                    }
                    if (l.body < 0) continue;
                    const E::Body& body = kit->body[l.body];
                    for (int j = 0; j < body.modes; ++j)
                        longest = std::max(longest, 0.001 * body.ms[j]);
                }
            // A bloom slower than the ring is the tail's second slope.
            longest = std::max(longest, std::min(bloom, 5.0));
            const double limit = 110.0 / 8.686 * longest + 1.0;
            const int ticks = static_cast<int>((limit + 1.0) * rate / e.tick);
            // The strokes: each articulation's hardest, 30 ms apart.
            int struck = 0;
            const int gap = std::max(1, static_cast<int>(0.03 * rate / e.tick));
            double peak = 0.0, was = -1.0, grew = 0.0;
            bool finite = true, rested = false;
            double restAt = 0.0;
            const double settled = 0.05 + 0.03 * recipes.size() + 6.0 * bloom + 0.1;
            for (int t = 0; t < ticks; ++t) {
                if (struck < static_cast<int>(recipes.size()) && t % gap == 0) {
                    E::stroke(e, *kit, ctl, struck % E::kHits, recipes[struck], -1.0, 127.0, 127.0,
                              0.0, true);
                    ++struck;
                }
                E::tickEngine(e, *kit, ctl);
                S::Array<E::Frame, E::kMaxTick> dry;
                if (e.obj[o].ringing) {
                    E::renderObject(e, *kit, o, 0, e.tick);
                    for (int i = 0; i < e.tick; ++i) dry.items_[i] = e.out.items_[i];
                }
                for (int s = 0; s < E::kSheetBuses; ++s) E::renderSheetBus(e, s, dry, 0, e.tick);
                for (int i = 0; i < e.tick; ++i) {
                    const E::Frame& f = dry.items_[i];
                    if (!std::isfinite(f.l) || !std::isfinite(f.r)) finite = false;
                    peak = std::max(peak, std::max(std::abs(f.l), std::abs(f.r)));
                }
                // What the sheet holds, once a hop, from when its blooms are over.
                const double now = static_cast<double>(t) * e.tick / rate;
                if (e.slot == 0 && now > settled) {
                    double held = 0.0;
                    for (int i = 0; i < sh.count; ++i)
                        held += sh.sRe[i] * sh.sRe[i] + sh.sIm[i] * sh.sIm[i] +
                                sh.yRe[i] * sh.yRe[i] + sh.yIm[i] * sh.yIm[i];
                    for (int b = 0; b < E::kBands; ++b)
                        held += sh.sTurb[b] * sh.sTurb[b] + sh.yTurb[b] * sh.yTurb[b];
                    if (was > 0.0 && held > was * (1.0 + 1e-9))
                        grew = std::max(grew, 10.0 * std::log10(held / was));
                    was = held;
                }
                bool busy = struck < static_cast<int>(recipes.size());
                for (int v = 0; v < E::kHits; ++v) busy = busy || e.hit[v].active;
                bool live = e.obj[o].ringing || sh.live || sh.kicks > 0;
                for (const E::SheetBus& b : e.bus) live = live || b.live;
                if (!busy && !live) {
                    rested = true;
                    restAt = now;
                    break;
                }
            }
            const bool good = finite && rested && grew == 0.0 && peak > 0.0;
            ok = ok && good;
            std::printf(
                "PASSIVE %6.0f Hz piece %2d: %zu strokes, peak %.1f dBFS, grew %.2g dB, "
                "rest at %.2f s (limit %.2f s): %s\n",
                rate, o, recipes.size(), 20.0 * std::log10(peak + 1e-300), grew, restAt, limit,
                good ? "ok" : "FAILED");
        }
    }
    return ok ? 0 : 1;
}

// A tick cut in two plays the same: the spec's pieces struck through their
// strokes and layers (and one of them eight times at full velocity, 50 ms
// apart, for the heat), rendered a whole tick at a time and again with
// every tick cut at a frame that changes from tick to tick, at three rates.
// The two must be the same sample for sample: it is what lets the plugin
// play the same in any host block.
int cuts(const Spec& spec, double seconds) {
    bool ok = true;
    for (const double rate : {44100.0, 48000.0, 96000.0}) {
        std::vector<double> whole, cut;
        int strokes = 0;
        for (int pass = 0; pass < 2; ++pass) {
            auto kit = std::make_unique<E::Kit>(spec.kit);
            D::Instance instance;
            instance.sampleRate = rate;
            instance.maxBlockSize = 4096;
            D::CurrentScope scope(&instance);
            auto engine = std::make_unique<E::Engine>();
            E::Engine& e = *engine;
            E::Controls ctl;
            E::sizeSheets(e, *kit, rate, false);
            E::prepareEngine(e, *kit, ctl, rate);
            std::vector<double>& out = pass == 0 ? whole : cut;
            const int ticks = static_cast<int>(seconds * rate / e.tick);
            const int gap = std::max(1, static_cast<int>(0.05 * rate / e.tick));
            int next = 0;
            strokes = 0;
            for (int t = 0; t < ticks; ++t) {
                if (t % gap == 0 && t < ticks / 2) {
                    // Every stroke at three velocities in turn, then the last one hard.
                    const int count = static_cast<int>(spec.recipes.size());
                    const bool hard = next >= 3 * count;
                    const int recipe = spec.recipes[hard ? count - 1 : next % count];
                    const double velocity =
                        hard ? 127.0
                             : (next / count == 0 ? 30.0 : (next / count == 1 ? 75.0 : 120.0));
                    E::stroke(e, *kit, ctl, next % E::kHits, recipe, -1.0, velocity, velocity, 0.0,
                              true);
                    ++next;
                    ++strokes;
                }
                E::tickEngine(e, *kit, ctl);
                const int at = pass == 0 ? e.tick : 1 + (t * 7) % (e.tick - 1);
                for (int o : spec.objects) {
                    if (!e.obj[o].ringing) continue;
                    for (int part = 0; part < (at < e.tick ? 2 : 1); ++part) {
                        const int from = part == 0 ? 0 : at, n = part == 0 ? at : e.tick - at;
                        E::renderObject(e, *kit, o, from, n);
                        for (int i = 0; i < n; ++i) {
                            out.push_back(e.out.items_[i].l);
                            out.push_back(e.out.items_[i].r);
                        }
                    }
                }
                // The sheets' rings, read the same two ways.
                for (int s = 0; s < E::kSheetBuses; ++s) {
                    if (!e.bus[s].live) continue;
                    for (int part = 0; part < (at < e.tick ? 2 : 1); ++part) {
                        const int from = part == 0 ? 0 : at, n = part == 0 ? at : e.tick - at;
                        S::Array<E::Frame, E::kMaxTick> ring;
                        E::renderSheetBus(e, s, ring, from, n);
                        for (int i = 0; i < n; ++i) {
                            out.push_back(ring.items_[i].l);
                            out.push_back(ring.items_[i].r);
                        }
                    }
                }
            }
        }
        double peak = 0.0;
        bool finite = true;
        for (double v : whole) {
            peak = std::max(peak, std::abs(v));
            finite = finite && std::isfinite(v);
        }
        const bool same = whole.size() == cut.size() && whole == cut;
        ok = ok && same && finite && peak > 0.0;
        std::printf("CUTS %6.0f Hz: %d strokes, %zu frames, peak %.1f dBFS: %s\n", rate, strokes,
                    whole.size() / 2, 20.0 * std::log10(peak + 1e-300),
                    same && finite ? "the same sample for sample" : "DIFFERENT");
    }
    return ok ? 0 : 1;
}

// What the engine costs: the whole kit played at `rate` in blocks of `block`
// frames, as the plugin's process() plays it (every ringing piece, then the
// room), each block timed. Four scenes: a busy bar of every piece, every
// piece struck at once and left to ring, six pieces struck together twice a
// second, and the rides led: both rides' bow, bell and edge with the kick,
// the snare and the hat, twice a second (two plates ringing).
void bench(E::Kit& kit, double rate, int block, double seconds) {
    D::Instance instance;
    instance.sampleRate = rate;
    instance.maxBlockSize = 4096;
    D::CurrentScope scope(&instance);
    auto engine = std::make_unique<E::Engine>();
    E::Room room;
    E::sizeRoom(room, rate);
    E::Controls ctl;
    E::deriveToms(kit);  // as the plugin's prepare() does
    E::sizeSheets(*engine, kit, rate, false);
    // Every piece's key: the General MIDI ones, then the third crash, the
    // second china and the accent bell.
    static const int kKeys[] = {36, 42, 38, 42, 36, 46, 38, 42, 49, 51, 45, 43, 41, 57, 52,
                                55, 53, 56, 59, 48, 47, 40, 35, 44, 50, 54, 32, 33, 34};
    const int keys = static_cast<int>(sizeof(kKeys) / sizeof(kKeys[0]));
    static const int kSix[] = {36, 38, 46, 49, 51, 41};
    static const int kRides[] = {51, 53, 59, 30, 31, 36, 38, 42};
    for (int scene = 0; scene < 4; ++scene) {
        E::Engine& e = *engine;
        E::prepareEngine(e, kit, ctl, rate);
        clearRoom(room);
        E::setRoom(room, kit, 0, 1.0, rate);
        const int blocks = static_cast<int>(seconds * rate / block);
        const int every =
            std::max(1, static_cast<int>(0.06 * rate / block));  // a stroke each 60 ms
        double worst = 0.0, sum = 0.0, sink = 0.0;
        int slot = 0, next = 0, ringing = 0;
        for (int b = 0; b < blocks; ++b) {
            const auto t0 = std::chrono::steady_clock::now();
            // A stroke each 60 ms; every key at once; six pieces together, twice a second.
            const bool now = scene == 0   ? b % every == 0
                             : scene == 1 ? b == 0
                                          : b % (8 * every) == 0;
            if (now) {
                const int count = scene == 0 ? 1 : (scene == 1 ? keys : (scene == 2 ? 6 : 8));
                for (int k = 0; k < count; ++k) {
                    E::strike(e, kit, ctl, slot,
                              scene == 3   ? kRides[k]
                              : scene == 2 ? kSix[k]
                                           : kKeys[next % keys],
                              0.9);
                    slot = (slot + 1) % E::kHits;
                    ++next;
                }
            }
            int at = 0;
            while (at < block) {
                if (e.phase == 0) E::tickEngine(e, kit, ctl);
                const int n = std::min(block - at, e.tick - e.phase);
                double accL[E::kMaxTick] = {}, accR[E::kMaxTick] = {};
                int count = 0;
                for (int o = 0; o < E::kObjects; ++o) {
                    if (!e.obj[o].ringing) continue;
                    ++count;
                    E::renderObject(e, kit, o, e.phase, n);
                    const E::Frame* out = e.out.begin();
                    for (int i = 0; i < n; ++i) {
                        accL[i] += out[i].l;
                        accR[i] += out[i].r;
                    }
                }
                ringing = std::max(ringing, count);
                S::Array<E::Frame, E::kMaxTick> sheets;
                for (int s = 0; s < E::kSheetBuses; ++s)
                    E::renderSheetBus(e, s, sheets, e.phase, n);
                for (int i = 0; i < n; ++i) {
                    accL[i] += sheets.items_[i].l;
                    accR[i] += sheets.items_[i].r;
                }
                S::Array<E::Frame, E::kMaxTick> wet;
                for (int i = 0; i < n; ++i) wet.items_[i] = {accL[i], accR[i]};
                E::runRoom(room, wet, n);
                for (int i = 0; i < n; ++i)
                    sink += accL[i] + wet.items_[i].l + accR[i] + wet.items_[i].r;
                e.phase += n;
                if (e.phase >= e.tick) e.phase = 0;
                at += n;
            }
            const double ms =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                    .count();
            worst = std::max(worst, ms);
            sum += ms;
        }
        std::printf(
            "BENCH %s rate %.0f block %d: worst block %.3f ms, mean %.3f ms (%.1f%% of a "
            "core), most pieces ringing %d (sum %.17g)\n",
            scene == 0   ? "busy bar"
            : scene == 1 ? "all struck"
            : scene == 2 ? "six struck"
                         : "rides led",
            rate, block, worst, sum / blocks, 100.0 * (sum / blocks) / (1000.0 * block / rate),
            ringing, sink);
    }
}

}  // namespace
