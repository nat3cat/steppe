// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// How a stroke sounds is decided by how long it rings, measured from its own
// recording. A sheet's frame is 43 ms long and its partials ring 15 ms at
// the least: a closed hi-hat, whose bands are gone in 35 ms, is over before
// the sheet has said anything, and is noise in time from its first sample
// to its last. An open one is a second of partials and is the sheet's. One
// in between is both, in the measure that it rings.
//
// The measure is the stroke's decay time: from its onset, the time after
// which what is left of its energy (both channels, every frequency) is
// 40 dB under the whole (Schroeder's backward integral, the recording's own
// floor taken off first and the integral stopped where the sound reaches
// it). At or under `kDecayNoiseMs` the stroke is all noise in time
// (`sheetMix` 0), at or over `kDecaySheetMs` all sheet (1), and between
// them the sheet's share rises evenly with the time.
#pragma once

#include "cymbal_measure.h"

namespace {

constexpr double kDecayNoiseMs = 240.0;
constexpr double kDecaySheetMs = 1250.0;

double sheetMixOf(double decayMs) {
    return std::clamp((decayMs - kDecayNoiseMs) / (kDecaySheetMs - kDecayNoiseMs), 0.0, 1.0);
}

// A whole recording's decay time, ms.
double decayTimeMs(const Sound& x) {
    const int n = x.size();
    if (n < 2) return 0.0;
    double peak = 0.0;
    for (int i = 0; i < n; ++i) peak = std::max(peak, std::max(std::abs(x.l[i]), std::abs(x.r[i])));
    int onset = 0;
    while (onset < n && !(std::max(std::abs(x.l[onset]), std::abs(x.r[onset])) > 0.05 * peak))
        ++onset;
    if (onset >= n) return 0.0;
    std::vector<double> sum(n + 1, 0.0);
    for (int i = 0; i < n; ++i) sum[i + 1] = sum[i] + x.l[i] * x.l[i] + x.r[i] * x.r[i];
    // The floor: the quietest 20 ms after the onset. The sound has reached
    // it at the first 20 ms after its loudest that are within 6 dB of it.
    const int w = static_cast<int>(0.02 * kRate);
    int end = n;
    double floor = 0.0;
    if (n - onset > 2 * w) {
        floor = 1e300;
        double most = -1.0;
        int loudest = onset;
        for (int i = onset; i + w <= n; ++i) {
            const double m = (sum[i + w] - sum[i]) / w;
            floor = std::min(floor, m);
            if (m > most) {
                most = m;
                loudest = i;
            }
        }
        for (int i = loudest; i + w <= n; ++i)
            if ((sum[i + w] - sum[i]) / w < 4.0 * floor) {
                end = i;
                break;
            }
    }
    const int from = std::max(0, onset - kCymPre);
    const double whole = sum[end] - sum[from] - floor * (end - from);
    if (!(whole > 0.0)) return 0.0;
    for (int i = from; i < end; ++i) {
        const double left = sum[end] - sum[i] - floor * (end - i);
        if (left < 1e-4 * whole) return 1000.0 * (i - from) / kRate;
    }
    return 1000.0 * (end - from) / kRate;
}

// --- a short stroke's lines and its onset --------------------------------------------------------
//
// What the sheet rings of a stroke has its partials from the sheet. What it
// does not ring (the grain) is noise, and has none: yet a closed hi-hat is
// some forty partials that ring 20 to 100 ms from 200 Hz to 16 kHz, and
// without them it is paper. They are too short for the windows the long
// strokes' bodies are measured in, and they are not only low. So a stroke
// that is not all sheet is searched once more for them, where they are: the
// spectrum of its first half decay time (60 ms at the least, 500 at the
// most; from a millisecond after the stroke, past the stick's click), every
// line from `kLineLowest` to `kLineHighest` that stands `kLineStands` dB over
// the median about it, the strongest first, none nearer one already taken
// than two and a half bins of that spectrum or half a percent (the pool's
// bins are a quarter of a percent wide). A line's level is its own in that
// spectrum, each channel's, over the median; its ring is a line through its
// levels in four windows that are as long as the stroke is (2 to 20, 20 to
// 50, 50 to 110 and 110 to 220 ms for a decay time of 210 ms, and in that
// measure longer), from the louder of the first two on; and it rises as its
// group of bands does (`onsetTimes`), so a pedalled chick's lines come up
// with its plates and a stick's are there at once. The grain's share of the
// stroke is all these lines stand for: their power is times (1 − `sheetMix`),
// and a stroke that is all sheet has none.
constexpr double kLineStands = 9.0;       // dB over the median about it
constexpr double kLineLowest = 150.0;     // Hz
constexpr double kLineHighest = 16000.0;  // Hz
constexpr double kLineOnsetMs = 6.0;      // a group slower than this to come up has none

// How long each group of bands takes to come up: from the onset to where
// its power (under a Hann window of 2.7 ms for the high bands, 5.3 for the
// middle, 21 for the low; 8 frames apart) is first within 6 dB of its
// loudest in the stroke's first 80 ms, ms. A stick's stroke is there at
// once in every group (0); a pedal's plates take some 10 ms to meet.
std::array<double, E::kParts> onsetTimes(const Sound& ref, const std::array<int, E::kBands>& part) {
    static const int kSizes[E::kParts] = {1024, 256, 128};
    std::array<double, E::kParts> out{};
    for (int g = 0; g < E::kParts; ++g) {
        const int size = kSizes[g];
        constexpr int hop = 8;
        const int frames = static_cast<int>(0.08 * kRate) / hop;
        const std::vector<double> w = hann(size);
        std::vector<double> bl(size), br(size), power(frames, 0.0);
        Spectrum fl, fr;
        double most = 0.0;
        for (int j = 0; j < frames; ++j) {
            const int from = j * hop - size / 2;
            for (int i = 0; i < size; ++i) {
                const int at = from + i;
                const bool in = at >= 0 && at < ref.size();
                bl[i] = in ? ref.l[at] * w[i] : 0.0;
                br[i] = in ? ref.r[at] * w[i] : 0.0;
            }
            fft(bl, fl);
            fft(br, fr);
            for (size_t kb = 1; kb < fl.size(); ++kb) {
                const double hz = kb * kRate / size;
                if (hz < cymEdge(0) || hz >= cymEdge(E::kBands)) continue;
                if (std::clamp(part[cymBandOf(hz)], 0, E::kParts - 1) != g) continue;
                power[j] += std::norm(fl[kb]) + std::norm(fr[kb]);
            }
            most = std::max(most, power[j]);
        }
        int first = 0;
        while (first + 1 < frames && power[first] < 0.25 * most) ++first;
        // A step under the window is a quarter up a tenth of the window
        // before the window's middle reaches it.
        out[g] = std::max(0.0, 1000.0 * (first * hop + 0.1 * size - kCymPre) / kRate);
    }
    return out;
}

// The lines of a stroke that is not all sheet (above), `most` at the most,
// past the modes its body has already.
std::vector<CymMode> grainModes(const Sound& ref, const std::vector<CymMode>& taken, double decayMs,
                                double mix, int most, const std::array<double, E::kParts>& onsetMs,
                                const std::array<int, E::kBands>& part) {
    std::vector<CymMode> modes;
    if (most <= 0 || !(mix < 1.0)) return modes;
    const int s0 = kCymPre + static_cast<int>(0.001 * kRate);
    const int s1 = std::min(
        ref.size(), kCymPre + static_cast<int>(std::clamp(0.0005 * decayMs, 0.06, 0.5) * kRate));
    const int nw = s1 - s0;
    if (nw < 1024) return modes;
    const std::vector<double> w = hann(nw);
    std::vector<double> bl(nw), br(nw);
    double wSum = 0.0;
    for (int i = 0; i < nw; ++i) {
        bl[i] = ref.l[s0 + i] * w[i];
        br[i] = ref.r[s0 + i] * w[i];
        wSum += w[i] * w[i];
    }
    Spectrum xl, xr;
    fft(bl, xl);
    fft(br, xr);
    const int bins = static_cast<int>(xl.size());
    const double df = kRate / nw;
    const double scale = 2.0 / (nw * wSum);
    std::vector<double> p(bins);
    for (int k = 0; k < bins; ++k) {
        p[k] = 0.5 * (std::norm(xl[k]) + std::norm(xr[k])) * scale + 1e-30;
    }
    const auto about = [&](const std::vector<double>& v, int k) {
        const int half =
            std::max(8, static_cast<int>(std::lround(std::max(80.0, 0.05 * k * df) / df)));
        const int lo = std::max(1, k - half), hi = std::min(bins, k + half + 1);
        return medianOf(std::vector<double>(v.begin() + lo, v.begin() + hi));
    };
    struct Line {
        double power;
        int k;
    };
    std::vector<Line> lines;
    for (int k = 3; k + 3 < bins; ++k) {
        const double f = k * df;
        if (f < kLineLowest || f > kLineHighest || !(p[k] > p[k - 1] && p[k] >= p[k + 1])) continue;
        if (10.0 * std::log10(p[k] / (about(p, k) + 1e-30)) >= kLineStands)
            lines.push_back({p[k], k});
    }
    std::sort(lines.begin(), lines.end(),
              [](const Line& a, const Line& b) { return a.power > b.power; });
    struct Chosen {
        double hz;
        int k;
    };
    std::vector<Chosen> chosen;
    std::vector<double> places;
    for (const CymMode& m : taken) places.push_back(m.hz);
    for (const Line& line : lines) {
        const int k = line.k;
        // The engine strikes a body's modes at the stroke: a group that
        // takes its time (a pedal's plates meeting) keeps its noise, which
        // arrives through its swell.
        if (onsetMs[std::clamp(part[cymBandOf(k * df)], 0, E::kParts - 1)] > kLineOnsetMs) continue;
        const double a = std::log(p[k - 1]), b = std::log(p[k]), c = std::log(p[k + 1]);
        const double d = std::clamp(0.5 * (a - c) / (a - 2.0 * b + c - 1e-30), -0.5, 0.5);
        const double fm = (k + d) * df;
        const double apart = std::max(2.5 * df, 0.005 * fm);
        bool near = false;
        for (double f0 : places) near = near || std::abs(fm - f0) < apart;
        if (near) continue;
        places.push_back(fm);
        chosen.push_back({fm, k});
        if (static_cast<int>(chosen.size()) >= most) break;
    }
    if (chosen.empty()) return modes;
    std::sort(chosen.begin(), chosen.end(),
              [](const Chosen& a, const Chosen& b) { return a.hz < b.hz; });

    // The same spectrum a quarter, a half, one, two and four spans later:
    // there the lines stand as far apart as in the first, and a line's fall
    // from one to the next is its ring. In each, a line is the five bins
    // about it (those nearer another line are that line's) over the ground
    // about them (the median of the ten bins either side past them). The
    // last (`kStruck`) is the span once more under a window that falls
    // from one at the stroke to nothing at its end: a line's level is read
    // there, where most of it is.
    constexpr int kLater = 7, kStruck = 6;
    static const double kAfter[kLater] = {0.0, 0.25, 0.5, 1.0, 2.0, 4.0, 0.0};
    std::vector<double> falling(nw);
    double fallSum = 0.0;
    for (int i = 0; i < nw; ++i) {
        falling[i] = 0.5 * (1.0 + std::cos(kPi * i / nw));
        fallSum += falling[i] * falling[i];
    }
    const double fallScale = 2.0 / (nw * fallSum);
    const int found = static_cast<int>(chosen.size());
    const double longer = std::max(1.0, decayMs / 210.0);
    std::array<bool, kLater> on{};
    std::array<double, kLater> after{};
    std::vector<double> lineL(kLater * found, 0.0), lineR(kLater * found, 0.0),
        all(kLater * found, 0.0), ground(kLater * found, 0.0);
    for (int j = 0; j < kLater; ++j) {
        const int from = s0 + static_cast<int>(kAfter[j] * nw);
        if (from + nw > ref.size()) continue;
        on[j] = true;
        after[j] = (from - s0) / kRate;
        const std::vector<double>& wj = j == kStruck ? falling : w;
        const double scaleJ = j == kStruck ? fallScale : scale;
        Spectrum yl = xl, yr = xr;
        if (j > 0) {
            for (int i = 0; i < nw; ++i) {
                bl[i] = ref.l[from + i] * wj[i];
                br[i] = ref.r[from + i] * wj[i];
            }
            fft(bl, yl);
            fft(br, yr);
        }
        for (int i = 0; i < found; ++i) {
            const int k0 = chosen[i].k;
            std::vector<double> nearL, nearR;
            for (int k = k0 - 14; k <= k0 + 14; ++k)
                if (k >= 1 && k < bins && std::abs(k - k0) >= 4) {
                    nearL.push_back(std::norm(yl[k]) * scaleJ);
                    nearR.push_back(std::norm(yr[k]) * scaleJ);
                }
            const double gL = medianOf(nearL), gR = medianOf(nearR);
            for (int k = k0 - 2; k <= k0 + 2; ++k) {
                bool mine = k >= 1 && k < bins;
                for (int q = 0; q < found && mine; ++q)
                    mine = q == i || std::abs(k - chosen[q].k) > std::abs(k - k0) ||
                           (std::abs(k - chosen[q].k) == std::abs(k - k0) && q > i);
                if (!mine) continue;
                const double vL = std::norm(yl[k]) * scaleJ, vR = std::norm(yr[k]) * scaleJ;
                lineL[j * found + i] += std::max(0.0, vL - gL);
                lineR[j * found + i] += std::max(0.0, vR - gR);
                all[j * found + i] += 0.5 * (vL + vR);
                ground[j * found + i] += 0.5 * (gL + gR);
            }
        }
    }
    // What a line of one at `hz` that rises in `rise` and rings `tau`
    // leaves in the same bins (those of line i) of the search's spectrum
    // and of the falling window's: measured as the recording's is.
    const auto unit = [&](int i, double hz, double rise, double tau, double& searched,
                          double& struck) {
        const int k0 = chosen[i].k;
        searched = 1e-30;
        struck = 1e-30;
        const double keepRing = std::exp(-1.0 / (tau * kRate));
        const double keepRise = std::exp(-1.0 / (rise * kRate));
        const double t0 = (s0 - kCymPre) / kRate;
        for (int k = k0 - 2; k <= k0 + 2; ++k) {
            bool mine = k >= 1 && k < bins;
            for (int q = 0; q < found && mine; ++q)
                mine = q == i || std::abs(k - chosen[q].k) > std::abs(k - k0) ||
                       (std::abs(k - chosen[q].k) == std::abs(k - k0) && q > i);
            if (!mine) continue;
            // (The line's other half, at −hz, is nowhere near.)
            const double turn = 2.0 * kPi * (hz / kRate - static_cast<double>(k) / nw);
            const std::complex<double> step(std::cos(turn), std::sin(turn));
            std::complex<double> at(0.5, 0.0), accW = 0.0, accF = 0.0;
            double ring = std::exp(-t0 / tau), risen = std::exp(-t0 / rise);
            for (int n = 0; n < nw; ++n) {
                const std::complex<double> v = at * ((1.0 - risen) * ring);
                accW += v * w[n];
                accF += v * falling[n];
                at *= step;
                ring *= keepRing;
                risen *= keepRise;
            }
            searched += std::norm(accW) * scale;
            struck += std::norm(accF) * fallScale;
        }
    };
    // A stroke's own ring, were it one: what a line seen once only rings
    // for at the most.
    const double plain = 0.001 * decayMs / 4.6;
    const double share = std::sqrt(1.0 - mix);
    for (int i = 0; i < found; ++i) {
        const auto power = [&](int j) {
            return 0.5 * (lineL[j * found + i] + lineR[j * found + i]) + 1e-30;
        };
        // The spectra that hold it: from the first on, while it stands over
        // its ground and within 30 dB of where it began.
        std::vector<int> seen(1, 0);
        for (int j = 1;
             j < kStruck && on[j] && power(j) > ground[j * found + i] && power(j) > 1e-3 * power(0);
             ++j)
            seen.push_back(j);
        CymMode m;
        m.hz = chosen[i].hz;
        m.tau = plain;
        if (seen.size() >= 2) {
            double sx = 0, sy = 0, sxx = 0, sxy = 0;
            for (int j : seen) {
                const double x = after[j], y = 0.5 * std::log(power(j));
                sx += x;
                sy += y;
                sxx += x * x;
                sxy += x * y;
            }
            const double n = static_cast<double>(seen.size());
            const double slope = (n * sxy - sx * sy) / (n * sxx - sx * sx);
            m.tau = -1.0 / std::min(slope, -1e-3);
        }
        // No ring is longer than the recording allows: in no later spectrum
        // may the line be louder than all its place holds there (which is
        // what keeps a line the noise took over from whistling on).
        for (int j = 1; j < kStruck; ++j)
            if (on[j] && all[j * found + i] < power(0))
                m.tau = std::min(m.tau, 2.0 * after[j] / std::log(power(0) / all[j * found + i]));
        m.tau = std::clamp(m.tau, 0.015, 0.35 * longer);
        // Its rise: as fast as its group of bands comes up, or as much
        // slower (to 30 ms, times how long the stroke is) as brings what
        // the falling window holds of it, against what the search's does,
        // nearest the recording's. (A closed hi-hat's lines are not there
        // at the stick: they come up over its first 10 to 20 ms, while the
        // plates rattle. Run back to the stroke as if they fell from it,
        // they would be 10 dB over the recording in its first milliseconds.)
        const int g = std::clamp(part[cymBandOf(m.hz)], 0, E::kParts - 1);
        const double quick = std::max(0.0015, 0.00145 * onsetMs[g]);
        const double slow = std::max(quick, 0.03 * longer);
        const double early = 0.5 * (lineL[kStruck * found + i] + lineR[kStruck * found + i]);
        const double want = std::log(power(0) / (early + 1e-30));
        constexpr int nRises = 8;
        double held = 1.0, least = 1e300;
        for (int q = 0; q < nRises; ++q) {
            const double rise = quick * std::pow(slow / quick, q / static_cast<double>(nRises - 1));
            double searched = 0.0, struck = 0.0;
            unit(i, m.hz, rise, m.tau, searched, struck);
            const double off = std::abs(std::log(searched / struck) - want);
            if (off < least) {
                least = off;
                m.rise = rise;
                held = searched;
            }
        }
        // Its level: what the search's spectrum holds of it, each channel,
        // against what a line of one that rises and rings so leaves there.
        m.aL = share * std::sqrt(lineL[i] / held);
        m.aR = share * std::sqrt(lineR[i] / held);
        m.lead = std::arg(xr[chosen[i].k] * std::conj(xl[chosen[i].k]));
        if (std::hypot(m.aL, m.aR) < 1e-7) continue;
        modes.push_back(m);
    }
    return modes;
}

}  // namespace
