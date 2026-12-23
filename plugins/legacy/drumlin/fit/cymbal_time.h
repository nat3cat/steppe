// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// A stroke that is not all sheet (`sheetMix` under 1) is heard, in that
// measure, as each band's noise under an envelope the engine makes a control
// tick at a time, and the windows the sheet is measured in (8 ms and more)
// are too long to say what that envelope does in its first milliseconds:
// run back to the stroke from its first window, a closed hi-hat's attack
// comes out 5 dB over the recording's, and a pedalled chick, whose plates
// take 10 ms to meet, starts at once. So such a stroke's bands are measured
// again in time: each band's power under windows as short as its width
// allows (2.7 ms above 6 kHz, 43 ms below 700 Hz), an eighth of a window
// apart, against the engine's own envelope for the band, tick by tick as the
// engine makes it, under the same windows. What is fitted, by the difference
// in dB over the stroke (the earlier the more, down to 40 dB under the
// band's loudest): each band's fast attack (amount and decay) and its
// body's level and ring (the partials' and the continuum's together, as the
// windows shared them), and for each group of bands the two swells (the
// attack's and the body's: raised cosines the stroke's energy arrives
// through, 0 to 40 ms), a swell being kept only where it is worth its
// length.
#pragma once

#include "cymbal_lines.h"

namespace {

constexpr int kFineTick = 16;  // the engine's control tick at the recordings' rate
// An attack's swell is as long as three times its group's onset at the most
// (a raised cosine's power is a quarter given 0.35 of the way along it).
constexpr double kSwellPerOnset = 3.0;
constexpr int kFineSizes[] = {128, 256, 512, 1024, 2048};

// The window a band is measured under: three bins of it in the band, or more.
int fineSize(int b) {
    const double width = cymEdge(b + 1) - cymEdge(b);
    return std::clamp(ceilPow2(static_cast<int>(std::ceil(3.0 * kRate / width))), 128, 2048);
}

// Each band's power (the channels' mean) in its frames: frame j under a Hann
// window centred j eighths of a window from the start, to `span` frames.
using Fine = std::array<std::vector<double>, E::kBands>;
Fine fineBands(const Sound& x, int span) {
    Fine out;
    for (int size : kFineSizes) {
        std::vector<int> mine;
        for (int b = 0; b < E::kBands; ++b)
            if (fineSize(b) == size) mine.push_back(b);
        if (mine.empty()) continue;
        const int hop = size / 8;
        const int frames = span / hop + 1;
        for (int b : mine) out[b].assign(frames, 0.0);
        std::vector<double> w(size);
        double sum = 0.0;
        for (int i = 0; i < size; ++i) {
            w[i] = 0.5 - 0.5 * std::cos(2.0 * kPi * (i + 0.5) / size);
            sum += w[i] * w[i];
        }
        const double scale = 2.0 / (size * sum);
        std::vector<double> bl(size), br(size);
        Spectrum fl, fr;
        for (int j = 0; j < frames; ++j) {
            const int from = j * hop - size / 2;
            for (int i = 0; i < size; ++i) {
                const int at = from + i;
                const bool in = at >= 0 && at < x.size();
                bl[i] = in ? x.l[at] * w[i] : 0.0;
                br[i] = in ? x.r[at] * w[i] : 0.0;
            }
            fft(bl, fl);
            fft(br, fr);
            for (size_t kb = 1; kb < fl.size(); ++kb) {
                const double hz = kb * kRate / size;
                if (hz < cymEdge(0) || hz >= cymEdge(E::kBands)) continue;
                int b = 0;
                while (b + 1 < E::kBands && hz >= cymEdge(b + 1)) ++b;
                if (fineSize(b) != size) continue;
                out[b][j] += 0.5 * (std::norm(fl[kb]) + std::norm(fr[kb])) * scale;
            }
        }
    }
    return out;
}

// The share of a swell of `length` ticks given after t of them (the
// engine's swellAt).
double fineSwell(int t, int length) {
    if (t <= 0) return 0.0;
    if (t >= length) return 1.0;
    const double x = static_cast<double>(t) / length;
    return x - std::sin(2.0 * kPi * x) / (2.0 * kPi);
}

// One part of a band as the engine's ticks make it, for an amount of one:
// its power at each tick's middle. It arrives through a swell of `swell`
// ticks (in power, as the engine delivers it), rings with `tau`, and the
// share `beta` of it goes first into a reservoir that empties over `bloom`.
std::vector<double> finePart(int ticks, int swell, double tau, double bloom, double beta) {
    const double dt = kFineTick / kRate;
    const double inv = 1.0 / tau, invB = 1.0 / std::max(bloom, 1e-4);
    const double kS = std::exp(-dt * inv), kY = std::exp(-dt * invB);
    const double diff = invB - inv;
    const double kTr = std::abs(diff) > 1e-4 ? invB * (kS - kY) / diff : invB * dt * kS;
    std::vector<double> p(ticks);
    double s = 0.0, y = 0.0, given = 0.0, last = 0.0;
    for (int m = 0; m < ticks; ++m) {
        const double total = fineSwell(m + 1, swell);
        const double fresh = total * total - given;
        given = total * total;
        s = std::sqrt(s * s + (1.0 - beta) * (1.0 - beta) * fresh);
        y = std::sqrt(y * y + beta * beta * fresh);
        const double start = m == 0 ? s * s : last;
        s = kS * s + kTr * y;
        y *= kY;
        last = s * s;
        p[m] = 0.5 * (start + last);
    }
    return p;
}

// ... and under a band's windows: what its frames would measure of it.
std::vector<double> fineFrames(const std::vector<double>& ticks, int size, int frames) {
    const int hop = size / 8;
    const int per = size / kFineTick;
    std::vector<double> w(per, 0.0);
    double sum = 0.0;
    for (int i = 0; i < size; ++i) {
        const double v = 0.5 - 0.5 * std::cos(2.0 * kPi * (i + 0.5) / size);
        w[i / kFineTick] += v * v;
        sum += v * v;
    }
    std::vector<double> out(frames, 0.0);
    for (int j = 0; j < frames; ++j) {
        // The stroke starts where the recording's does.
        const int first = j * hop - size / 2 - kCymPre;
        const int from = first >= 0 ? first / kFineTick : -((-first + kFineTick - 1) / kFineTick);
        double acc = 0.0;
        for (int q = 0; q < per; ++q) {
            const int at = from + q;
            if (at >= 0 && at < static_cast<int>(ticks.size())) acc += w[q] * ticks[at];
        }
        out[j] = acc / sum;
    }
    return out;
}

// How far a band's envelope (its noise and its body's modes, `lines`) lies
// from the recording's, dB squared: each frame by its weight, both over the
// band's floor.
double fineCost(const std::vector<double>& want, const std::vector<double>& lines,
                const std::vector<double>& fast, const std::vector<double>& body, double f2,
                double g2, const std::vector<double>& weight, double floor) {
    double sum = 0.0, total = 0.0;
    for (size_t j = 0; j < want.size(); ++j) {
        if (weight[j] <= 0.0) continue;
        const double d =
            10.0 * std::log10((f2 * fast[j] + g2 * body[j] + lines[j] + floor) / (want[j] + floor));
        sum += weight[j] * d * d;
        total += weight[j];
    }
    return sum / std::max(total, 1e-12);
}

// The two amounts (squared) that bring a band's fast and body shapes, beside
// its body's modes (`lines`), nearest the recording: least squares by each frame's share first,
// then (asked to `search`) steps of each amount up and down while the cost in dB falls.
double fineAmounts(const std::vector<double>& want, const std::vector<double>& lines,
                   const std::vector<double>& fast, const std::vector<double>& body,
                   const std::vector<double>& weight, double floor, bool search, double& f2,
                   double& g2) {
    double aff = 0, afg = 0, agg = 0, bf = 0, bg = 0;
    for (size_t j = 0; j < want.size(); ++j) {
        if (weight[j] <= 0.0) continue;
        const double u = weight[j] / ((want[j] + floor) * (want[j] + floor));
        const double rest = std::max(want[j] - lines[j], 0.0);
        aff += u * fast[j] * fast[j];
        afg += u * fast[j] * body[j];
        agg += u * body[j] * body[j];
        bf += u * fast[j] * rest;
        bg += u * body[j] * rest;
    }
    const double det = aff * agg - afg * afg;
    f2 = det > 1e-30 * aff * agg ? (bf * agg - bg * afg) / det : 0.0;
    g2 = det > 1e-30 * aff * agg ? (bg * aff - bf * afg) / det : 0.0;
    if (!(f2 > 0.0) || !(g2 > 0.0)) {
        const double onlyG = agg > 0.0 ? std::max(bg / agg, 0.0) : 0.0;
        const double onlyF = aff > 0.0 ? std::max(bf / aff, 0.0) : 0.0;
        if (fineCost(want, lines, fast, body, 0.0, onlyG, weight, floor) <=
            fineCost(want, lines, fast, body, onlyF, 0.0, weight, floor)) {
            f2 = 0.0;
            g2 = onlyG;
        } else {
            f2 = onlyF;
            g2 = 0.0;
        }
    }
    double best = fineCost(want, lines, fast, body, f2, g2, weight, floor);
    if (!search) return best;
    for (double step : {1.6, 1.25, 1.1, 1.04}) {
        for (int round = 0; round < 6; ++round) {
            bool moved = false;
            for (int which = 0; which < 2; ++which)
                for (double by : {step, 1.0 / step}) {
                    double tf = f2, tg = g2;
                    (which == 0 ? tf : tg) *= by;
                    const double c = fineCost(want, lines, fast, body, tf, tg, weight, floor);
                    if (c < best) {
                        best = c;
                        f2 = tf;
                        g2 = tg;
                        moved = true;
                    }
                }
            if (!moved) break;
        }
    }
    return best;
}

// A stroke's bands fitted again in time (above): its fast attacks, its
// bodies' levels and rings, and each group's swells.
void refineInTime(const CymTarget& t, CymFit& f, const std::array<int, E::kBands>& part) {
    static const double kSwells[] = {0.0, 3.0, 5.0, 8.0, 12.0, 16.0, 22.0, 30.0, 40.0};
    static const double kFastTaus[] = {0.0015, 0.0025, 0.004, 0.006, 0.009, 0.013, 0.019, 0.028};
    static const double kRings[] = {0.5, 0.6, 0.7, 0.8, 0.9, 1.0, 1.12, 1.25,
                                    1.4, 1.6, 1.8, 2.0, 2.5, 3.2, 4.0};
    static const double kApart[] = {1.0, 0.75, 0.55, 0.4, 0.3};
    constexpr int nSwells = 9, nTaus = 8, nRings = 12, nRingsFree = 15, nApart = 5;
    const Sound& ref = f.ref;
    const double seconds = std::clamp(0.0022 * f.decayMs, 0.30, 1.6);
    const int span = std::min(ref.size(), static_cast<int>(seconds * kRate));
    if (span < 4096) return;
    const double dt = kFineTick / kRate;
    const double loose = 1.0 - f.mix;
    const auto ticksOf = [&](double ms) { return static_cast<int>(std::lround(ms * 0.001 / dt)); };
    // What the recording holds, and what of it its body's modes are: the
    // noise is fitted beside them, the two together against the recording.
    const Fine want = fineBands(ref, span);
    Fine lines;
    for (int b = 0; b < E::kBands; ++b) lines[b].assign(want[b].size(), 0.0);
    if (!f.modes.empty()) {
        unsigned seed = 20261u + 7919u * static_cast<unsigned>(t.recipe * 4 + t.layer);
        lines = fineBands(playModes(f.modes, span, seed), span);
    }
    double top = 0.0;
    std::array<double, E::kBands> most{};
    for (int b = 0; b < E::kBands; ++b)
        for (double v : want[b]) {
            most[b] = std::max(most[b], v);
            top = std::max(top, v);
        }
    // A band's frames that count: every one of the stroke's first 30 ms,
    // and later ones ever fewer (one in a twelfth of the time since the
    // stroke): the earlier the more. Its floor is 50 dB under its loudest.
    std::array<std::vector<double>, E::kBands> weight;
    std::array<double, E::kBands> floors{};
    for (int b = 0; b < E::kBands; ++b) {
        const int hop = fineSize(b) / 8;
        const int frames = static_cast<int>(want[b].size());
        floors[b] = std::max(most[b] * 1e-5, top * 1e-7) + 1e-24;
        weight[b].assign(frames, 0.0);
        for (int j = 0; j < frames;) {
            weight[b][j] = 1.0;
            j += std::max(1, static_cast<int>((j * hop - 0.03 * kRate) / (12.0 * hop)) + 1);
        }
    }
    // A band's shapes under its windows: its fast attack's, and one of its
    // body's two rings' (what the sheet rings of the body never swells).
    const auto ticksIn = [&](int b) { return span / kFineTick + fineSize(b) / kFineTick + 2; };
    const auto fastShape = [&](int b, double swell, double tau) {
        return fineFrames(finePart(ticksIn(b), ticksOf(swell), tau, 1e-4, 0.0), fineSize(b),
                          static_cast<int>(want[b].size()));
    };
    const auto ringShape = [&](int b, double swell, double ring) {
        const int frames = static_cast<int>(want[b].size());
        std::vector<double> grain = fineFrames(
            finePart(ticksIn(b), ticksOf(swell), ring, f.bloom[b], f.beta[b]), fineSize(b), frames);
        if (f.mix > 0.0 && swell > 0.0) {
            const std::vector<double> sheet = fineFrames(
                finePart(ticksIn(b), 0, ring, f.bloom[b], f.beta[b]), fineSize(b), frames);
            for (int j = 0; j < frames; ++j) grain[j] = f.mix * sheet[j] + loose * grain[j];
        }
        return grain;
    };
    const auto mixed = [](const std::vector<double>& one, double much,
                          const std::vector<double>& other, double little) {
        std::vector<double> out(one.size());
        const double norm = std::max(much + little, 1e-30);
        for (size_t j = 0; j < one.size(); ++j) out[j] = (much * one[j] + little * other[j]) / norm;
        return out;
    };

    // 1. Each group's swells. For every pair of them, each band at its best
    // (its attack's decay, and its body's rings both longer or shorter by
    // up to twice): the pair the group's bands lie nearest the recording
    // with, the louder bands counting more, and a swell only where it buys
    // more than its length costs (a quarter of the difference for 40 ms).
    std::vector<std::array<double, nSwells * nSwells>> cost(E::kBands);
    for (int b = 0; b < E::kBands; ++b) {
        const double am = f.modal[b] * f.modal[b], at = f.turb[b] * f.turb[b];
        std::vector<std::vector<double>> fast(nSwells * nTaus), body(nSwells * nRings);
        for (int sw = 0; sw < nSwells; ++sw) {
            for (int q = 0; q < nTaus; ++q)
                fast[sw * nTaus + q] = fastShape(b, kSwells[sw], kFastTaus[q]);
            for (int r = 0; r < nRings; ++r)
                body[sw * nRings + r] = mixed(
                    ringShape(b, kSwells[sw], std::clamp(f.modalTau[b] * kRings[r], 0.015, 5.0)),
                    am, ringShape(b, kSwells[sw], std::max(0.012, f.turbTau[b] * kRings[r])), at);
        }
        for (int sf = 0; sf < nSwells; ++sf)
            for (int ss = 0; ss < nSwells; ++ss) {
                double least = 1e30, f2 = 0.0, g2 = 0.0;
                int tau = 0, ring = 0;
                for (int q = 0; q < nTaus; ++q)
                    for (int r = 0; r < nRings; ++r) {
                        const double c =
                            fineAmounts(want[b], lines[b], fast[sf * nTaus + q],
                                        body[ss * nRings + r], weight[b], floors[b], false, f2, g2);
                        if (c < least) {
                            least = c;
                            tau = q;
                            ring = r;
                        }
                    }
                cost[b][sf * nSwells + ss] =
                    fineAmounts(want[b], lines[b], fast[sf * nTaus + tau], body[ss * nRings + ring],
                                weight[b], floors[b], true, f2, g2);
            }
    }
    std::array<double, E::kBands> counts{};
    for (int g = 0; g < E::kParts; ++g) {
        double loudest = 0.0;
        for (int b = 0; b < E::kBands; ++b)
            if (part[b] == g) loudest = std::max(loudest, most[b]);
        for (int b = 0; b < E::kBands; ++b)
            if (part[b] == g)
                counts[b] = std::clamp(
                    1.0 + 10.0 * std::log10((most[b] + 1e-30) / (loudest + 1e-30)) / 30.0, 0.1,
                    1.0);
        int pick = 0;
        double least = 1e30;
        for (int sf = 0; sf < nSwells; ++sf)
            for (int ss = 0; ss < nSwells; ++ss) {
                // An attack swells no longer than its group takes to come
                // up in the recording: not at all under a stick.
                if (kSwells[sf] > kSwellPerOnset * f.onsetMs[g] + 1e-9) continue;
                double sum = 0.0, total = 0.0;
                for (int b = 0; b < E::kBands; ++b) {
                    if (part[b] != g) continue;
                    sum += counts[b] * cost[b][sf * nSwells + ss];
                    total += counts[b];
                }
                if (total <= 0.0) continue;
                const double c =
                    sum / total * (1.0 + (kSwells[sf] + kSwells[ss]) / 150.0) + 1e-9 * (sf + ss);
                if (c < least) {
                    least = c;
                    pick = sf * nSwells + ss;
                }
            }
        f.swellFast[g] = kSwells[pick / nSwells];
        f.swellSlow[g] = kSwells[pick % nSwells];
    }

    // 2. Each band under its group's swells: its attack and its body again.
    // The noise a stroke is heard as has nothing to tell its partials'
    // share from its continuum's but their rings, so in the measure the
    // stroke is noise the fit is loose with them: the partials' share may
    // move against the continuum's (24 dB either way for a stroke that is
    // all noise), the continuum's ring may shorten against the partials'
    // (to 0.3 of what it was), and both may lengthen further (to four times),
    // each only where it buys more than it moves. What the sheet rings keeps
    // the balance its spectrum showed.
    const std::array<double, E::kBands> modal0 = f.modal, turb0 = f.turb, modalTau0 = f.modalTau,
                                        turbTau0 = f.turbTau;
    {
        double errSum = 0.0, errCount = 0.0;
        for (int b = 0; b < E::kBands; ++b) {
            const int g = std::clamp(part[b], 0, E::kParts - 1);
            // A band the recording holds nothing of keeps what it has.
            if (most[b] < top * 1e-7) continue;
            const double am = modal0[b] * modal0[b], at = turb0[b] * turb0[b];
            std::vector<std::vector<double>> fast(nTaus);
            for (int q = 0; q < nTaus; ++q) fast[q] = fastShape(b, f.swellFast[g], kFastTaus[q]);
            const int shifts = at > 0.0 && am > 0.0 ? static_cast<int>(24.0 * loose / 3.0) : 0;
            double least = 1e30, pickF2 = 0.0, pickG2 = 0.0, pickM = am, pickT = at;
            double pickRingM = modalTau0[b], pickRingT = turbTau0[b];
            int pickTau = 0;
            std::vector<double> pickBody;
            for (int r = 0; r < nRingsFree; ++r) {
                if (kRings[r] > 2.0 * std::pow(2.0, loose) + 1e-9) continue;
                const double ringM = std::clamp(modalTau0[b] * kRings[r], 0.015, 5.0);
                const std::vector<double> m = ringShape(b, f.swellSlow[g], ringM);
                for (int a = 0; a < nApart; ++a) {
                    if (kApart[a] < 1.0 - 0.7 * loose - 1e-9) continue;
                    const double ringT = std::max(0.012, turbTau0[b] * kRings[r] * kApart[a]);
                    const std::vector<double> tb = ringShape(b, f.swellSlow[g], ringT);
                    for (int d = -shifts; d <= shifts; ++d) {
                        const double more = am * std::pow(10.0, 0.3 * d);
                        const std::vector<double> body = mixed(m, more, tb, at);
                        const double moved =
                            1.0 + std::abs(3.0 * d) / 240.0 + (1.0 - kApart[a]) / 20.0;
                        for (int q = 0; q < nTaus; ++q) {
                            double f2 = 0.0, g2 = 0.0;
                            const double c =
                                moved * fineAmounts(want[b], lines[b], fast[q], body, weight[b],
                                                    floors[b], false, f2, g2);
                            if (c < least) {
                                least = c;
                                pickTau = q;
                                pickM = more;
                                pickT = at;
                                pickRingM = ringM;
                                pickRingT = ringT;
                                pickBody = body;
                            }
                        }
                    }
                }
            }
            if (pickBody.empty()) continue;
            const double c = fineAmounts(want[b], lines[b], fast[pickTau], pickBody, weight[b],
                                         floors[b], true, pickF2, pickG2);
            const double norm = std::max(pickM + pickT, 1e-30);
            f.fast[b] = std::sqrt(pickF2);
            f.fastTau[b] = kFastTaus[pickTau];
            f.modal[b] = std::sqrt(pickG2 * pickM / norm);
            f.turb[b] = std::sqrt(pickG2 * pickT / norm);
            f.modalTau[b] = pickRingM;
            f.turbTau[b] = pickRingT;
            errSum += counts[b] * c;
            errCount += counts[b];
        }
        f.fineDb = std::sqrt(errSum / std::max(errCount, 1e-12));
    }

    // 3. The click. A band's windows are 2.7 ms and longer, and a stick's
    // own click is a quarter of a millisecond, nearly all of it above
    // 12 kHz: what the recording holds there (the bands from `kClickFrom`
    // up) in the loudest third of a millisecond of its first two (32 frames
    // under a Hann window, 4 frames apart), against the loudest of the
    // first three ticks the fit makes in those bands. Noise alone gives the
    // one 3 dB over the other often enough; past 4 dB it is a click, and
    // what is over 2 dB is its power. The bands' windows held that too, as
    // attack: so those bands' attack gives up the click's energy (each the
    // same share of its own, 0.6 at the most), and the click is as many
    // times the attack that is left as carries its power (a ramp from there
    // down to nothing over the tick holds a third of its square).
    double heard = 0.0;
    {
        constexpr int size = 2 * kFineTick;
        std::vector<double> w(size), bl(size), br(size);
        double sum = 0.0;
        for (int i = 0; i < size; ++i) {
            w[i] = 0.5 - 0.5 * std::cos(2.0 * kPi * (i + 0.5) / size);
            sum += w[i] * w[i];
        }
        Spectrum fl, fr;
        for (int from = 0; from + size <= std::min(ref.size(), kCymPre + 96); from += 4) {
            for (int i = 0; i < size; ++i) {
                bl[i] = ref.l[from + i] * w[i];
                br[i] = ref.r[from + i] * w[i];
            }
            fft(bl, fl);
            fft(br, fr);
            double in = 0.0;
            for (size_t kb = 1; kb < fl.size(); ++kb) {
                const double hz = kb * kRate / size;
                if (hz >= cymEdge(E::kClickFrom) && hz < cymEdge(E::kBands))
                    in += 0.5 * (std::norm(fl[kb]) + std::norm(fr[kb]));
            }
            heard = std::max(heard, in * 2.0 / (size * sum));
        }
    }
    std::array<double, 3> made{};
    double attack = 0.0, energy = 0.0;
    for (int b = E::kClickFrom; b < E::kBands; ++b) {
        const int g = std::clamp(part[b], 0, E::kParts - 1);
        const int swell = ticksOf(f.swellSlow[g]);
        const std::vector<double> pf =
            finePart(3, ticksOf(f.swellFast[g]), f.fastTau[b], 1e-4, 0.0);
        const std::vector<double> pm = finePart(3, swell, f.modalTau[b], f.bloom[b], f.beta[b]);
        const std::vector<double> pt = finePart(3, swell, f.turbTau[b], f.bloom[b], f.beta[b]);
        const std::vector<double> sm = finePart(3, 0, f.modalTau[b], f.bloom[b], f.beta[b]);
        const std::vector<double> st = finePart(3, 0, f.turbTau[b], f.bloom[b], f.beta[b]);
        for (int m = 0; m < 3; ++m)
            made[m] += f.fast[b] * f.fast[b] * pf[m] +
                       f.modal[b] * f.modal[b] * (f.mix * sm[m] + loose * pm[m]) +
                       f.turb[b] * f.turb[b] * (f.mix * st[m] + loose * pt[m]);
        attack += f.fast[b] * f.fast[b];
        energy += f.fast[b] * f.fast[b] * 0.5 * f.fastTau[b];
    }
    const double loudest = std::max({made[0], made[1], made[2]});
    f.clickDb = 10.0 * std::log10((heard + 1e-30) / (loudest + 1e-30));
    f.click = 0.0;
    if (heard > 2.5 * loudest && attack > 0.0) {
        const double power = heard - 1.6 * loudest;
        const double keep = std::sqrt(1.0 - std::min(power * dt / energy, 0.6));
        for (int b = E::kClickFrom; b < E::kBands; ++b) f.fast[b] *= keep;
        f.click = std::min(std::sqrt(3.0 * power / attack) / keep, 8.0);
    }
}

}  // namespace
