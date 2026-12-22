// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// fit-cymbals fits every cymbal stroke to its own overhead recording: the
// first round-robin take of each dynamic layer, by itself, with no room.
// Nothing is shared between a piece's strokes and nothing is corrected
// against a render afterwards: a stroke's numbers are what its recording
// measures, and the engine plays them as they are.
//
// A recording is cut from 48 frames before its onset (the first frame past
// a twentieth of its peak). Its body's clean modes are the lines that stand
// 12 dB out of the spectrum from 80 ms to 1.4 s (a short hi-hat's: 13 dB,
// from 8 to 280 ms), each with its ring, its rise and its place between the
// channels; they are played back and taken out of the band powers, no band
// giving them more than 0.72 of what it holds. Each band of 28 (140 Hz to
// 20 kHz) is measured in ten windows from the stroke (eight for a short
// sound). What is left is shared between the sheet's partials and its
// turbulent continuum by how peaky the early spectrum is (its 95th
// percentile over its median), and the two are fitted jointly over a grid
// of rings, with a bloom where a band rises. What the first window holds
// beyond them is the fast attack. Two laws measure: `b` (Hann windows
// throughout) for the crashes, the rides' bows and edges, the splash and
// the open hi-hat; `c` (the first window flat from the stroke, so a stick's
// impact is whole, and a continuum that may ring nearly as long as the
// partials) for the chinas, the bells and the hi-hat's other strokes.
//
// How much of a stroke its sheet rings is then read off its decay time (the
// decay-time rule, below), and a stroke that is not all sheet is measured
// once more in time: its bands under windows as short as they allow, its
// groups' swells, how alike its channels are, and its stick's click.
#pragma once

#include "checks.h"

namespace {

struct CymTarget {
    int recipe;
    int layer;
    double vel;
    const char* prefix;
    char law;        // 'b' or 'c'
    bool brief;      // a short sound: its windows end at 650 ms
    int partials;    // its draw of the sheet: how many ...
    double sigma;    // ... and how widely their levels spread, dB
    int modes;       // the most modes its body has
    double modesTo;  // ... and the highest they may be, Hz
};

// Each articulation's layers: the recordings' names and velocities, and how
// each is measured.
const CymTarget kCymTargets[] = {
    {E::rHat + 0, 0, 33, "hihatClosed_OH_P", 'c', true, 1200, 3.8, 16, 2800.0},
    {E::rHat + 0, 1, 96, "hihatClosed_OH_F", 'c', true, 1200, 3.8, 16, 2800.0},
    {E::rHat + 1, 0, 32, "hihatSemiOpen1_OH_P", 'c', false, 1400, 3.8, 24, 2400.0},
    {E::rHat + 1, 1, 96, "hihatSemiOpen1_OH_F", 'c', false, 1400, 3.8, 24, 2400.0},
    {E::rHat + 2, 0, 32, "hihatSemiOpen2_OH_P", 'c', false, 1400, 3.8, 24, 2400.0},
    {E::rHat + 2, 1, 96, "hihatSemiOpen2_OH_F", 'c', false, 1400, 3.8, 24, 2400.0},
    {E::rHat + 3, 0, 32, "hihatSemiOpen3_OH_P", 'c', false, 1400, 3.8, 24, 2400.0},
    {E::rHat + 3, 1, 96, "hihatSemiOpen3_OH_F", 'c', false, 1400, 3.8, 24, 2400.0},
    {E::rHat + 4, 0, 32, "hihatSemiOpen4_OH_P", 'c', false, 1400, 3.8, 24, 2400.0},
    {E::rHat + 4, 1, 96, "hihatSemiOpen4_OH_F", 'c', false, 1400, 3.8, 24, 2400.0},
    {E::rHat + 5, 0, 32, "hihatSemiOpen5_OH_P", 'c', false, 1400, 3.8, 24, 2400.0},
    {E::rHat + 5, 1, 96, "hihatSemiOpen5_OH_F", 'c', false, 1400, 3.8, 24, 2400.0},
    {E::rHat + 6, 0, 32, "hihatSemiOpen6_OH_P", 'c', false, 1400, 3.8, 24, 2400.0},
    {E::rHat + 6, 1, 96, "hihatSemiOpen6_OH_F", 'c', false, 1400, 3.8, 24, 2400.0},
    {E::rHat + 7, 0, 32, "hihatSemiOpen7_OH_P", 'c', false, 1400, 3.8, 24, 2400.0},
    {E::rHat + 7, 1, 96, "hihatSemiOpen7_OH_F", 'c', false, 1400, 3.8, 24, 2400.0},
    {E::rHat + 8, 0, 26, "hihatOpen_OH_P", 'b', false, 1400, 3.8, 24, 1800.0},
    {E::rHat + 8, 1, 70, "hihatOpen_OH_F", 'b', false, 1400, 3.8, 24, 1800.0},
    {E::rHat + 8, 2, 108, "hihatOpen_OH_FF", 'b', false, 1400, 3.8, 24, 1800.0},
    {E::rHatChick, 0, 70, "hihatFoot_OH_MP", 'c', true, 1200, 3.8, 16, 2800.0},
    {E::rHatSplash, 0, 80, "hihatFootStomp_OH_MP", 'c', false, 1400, 3.8, 24, 2000.0},
    {E::rRide1, 0, 46, "ride1_OH_MP", 'b', false, 1024, 5.5, 48, 3800.0},
    {E::rRide1, 1, 109, "ride1_OH_FF", 'b', false, 1152, 5.2, 48, 3800.0},
    {E::rRide1Bell, 0, 96, "ride1Bell_OH_F", 'c', false, 1024, 5.8, 48, 4500.0},
    {E::rRide2, 0, 16, "ride2_OH_PP", 'b', false, 1024, 5.2, 48, 3800.0},
    {E::rRide2, 1, 56, "ride2_OH_MP", 'b', false, 1024, 5.2, 48, 3800.0},
    {E::rRide2, 2, 104, "ride2_OH_FF", 'b', false, 1024, 5.2, 48, 3800.0},
    {E::rRide2Bell, 0, 96, "ride2Bell_OH_F", 'c', false, 1024, 5.8, 48, 4500.0},
    {E::rRide2Edge, 0, 30, "ride2Crash_OH_MP", 'b', false, 1400, 3.8, 32, 2400.0},
    {E::rRide2Edge, 1, 94, "ride2Crash_OH_FF", 'b', false, 1400, 3.8, 32, 2400.0},
    {E::rCrash1, 0, 30, "crash1_OH_P", 'b', false, 1400, 3.8, 24, 1600.0},
    {E::rCrash1, 1, 94, "crash1_OH_FF", 'b', false, 1400, 3.6, 24, 1600.0},
    {E::rCrash2, 0, 30, "crash2_OH_P", 'b', false, 1400, 3.8, 24, 1600.0},
    {E::rCrash2, 1, 94, "crash2_OH_FF", 'b', false, 1400, 3.6, 24, 1600.0},
    {E::rCrash3, 0, 94, "crash3_OH_FF", 'b', false, 1400, 3.6, 24, 1600.0},
    {E::rChina1, 0, 94, "china1_OH_FF", 'c', false, 1400, 3.5, 20, 1600.0},
    {E::rChina2, 0, 94, "china2_OH_FF", 'c', false, 1400, 3.5, 20, 1600.0},
    {E::rSplash, 0, 30, "splash1_OH_P", 'b', false, 1200, 3.6, 24, 1600.0},
    {E::rSplash, 1, 94, "splash1_OH_F", 'b', false, 1200, 3.6, 24, 1600.0},
    {E::rBell, 0, 94, "bellchime_F", 'c', false, 512, 5.8, 48, 10000.0},
};
constexpr int kCymCount = static_cast<int>(sizeof(kCymTargets) / sizeof(kCymTargets[0]));
static_assert(kCymCount <= E::kBodies, "a body for every recorded cymbal stroke");

constexpr int kCymPre = 48;        // frames before the onset
constexpr double kCymMost = 2.8;   // s of a recording that are measured
constexpr double kCymTail = 0.06;  // ... and what of its end is left out

using Window = std::array<double, 2>;

// The windows a stroke's bands are measured in.
std::vector<Window> cymWindows(const CymTarget& t) {
    static const double kB[] = {0.000, 0.012, 0.032, 0.070, 0.140, 0.260,
                                0.460, 0.780, 1.250, 1.900, 2.600};
    static const double kC[] = {0.000, 0.010, 0.028, 0.065, 0.135, 0.260,
                                0.460, 0.780, 1.250, 1.900, 2.600};
    static const double kBrief[] = {0.000, 0.008, 0.022, 0.045, 0.085, 0.150, 0.260, 0.420, 0.650};
    const double* e = t.brief ? kBrief : (t.law == 'c' ? kC : kB);
    const int n = t.brief ? 8 : 10;
    std::vector<Window> w;
    for (int i = 0; i < n; ++i) w.push_back({e[i], e[i + 1]});
    return w;
}

double cymEdge(int b) { return 140.0 * std::pow(20000.0 / 140.0, b / 28.0); }
double cymCentre(int b) { return std::sqrt(cymEdge(b) * cymEdge(b + 1)); }

// The band a frequency is in, an edge belonging to the band under it.
int cymBandOf(double hz) {
    int b = 0;
    while (b + 1 < E::kBands && hz > cymEdge(b + 1)) ++b;
    return b;
}

// A symmetric Hann of n points, its ends zero.
std::vector<double> hann(int n) {
    std::vector<double> w(std::max(n, 0), 1.0);
    for (int i = 0; i < n && n > 1; ++i) w[i] = 0.5 - 0.5 * std::cos(2.0 * kPi * i / (n - 1));
    return w;
}

int ceilPow2(int n) {
    int p = 1;
    while (p < n) p *= 2;
    return p;
}

double medianOf(std::vector<double> v) {
    if (v.empty()) return 0.0;
    std::sort(v.begin(), v.end());
    const size_t n = v.size();
    return n % 2 == 1 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

// A sorted list's value at a share q of the way along it, between its points.
double shareOf(const std::vector<double>& sorted, double q) {
    const double at = q * (sorted.size() - 1);
    const size_t i = static_cast<size_t>(at);
    if (i + 1 >= sorted.size()) return sorted.back();
    return sorted[i] + (at - i) * (sorted[i + 1] - sorted[i]);
}

// A recording from 48 frames before its onset, as long as is measured.
Sound alignedOf(const Sound& x) {
    double peak = 0.0;
    for (int i = 0; i < x.size(); ++i)
        peak = std::max(peak, std::max(std::abs(x.l[i]), std::abs(x.r[i])));
    int onset = 0;
    while (onset < x.size() &&
           !(std::max(std::abs(x.l[onset]), std::abs(x.r[onset])) > 0.05 * peak))
        ++onset;
    if (onset >= x.size()) onset = 0;
    const int from = std::max(0, onset - kCymPre);
    const double seconds = std::min(kCymMost, x.size() / kRate - kCymTail);
    const int n = std::max(0, static_cast<int>(seconds * kRate));
    Sound y;
    y.l.assign(n, 0.0);
    y.r.assign(n, 0.0);
    for (int i = 0; i < n && from + i < x.size(); ++i) {
        y.l[i] = x.l[from + i];
        y.r[i] = x.r[from + i];
    }
    return y;
}

// Band powers in each window, each channel: [window][band]. A window is
// under a Hann; `whole` leaves the first one flat for its first third and
// closes it with a half Hann, so the onset is not windowed away.
using Powers = std::vector<std::array<double, E::kBands>>;
struct BandPowers {
    Powers l, r;
};

BandPowers bandPowers(const Sound& x, const std::vector<Window>& wins, bool whole) {
    BandPowers p;
    p.l.assign(wins.size(), std::array<double, E::kBands>{});
    p.r.assign(wins.size(), std::array<double, E::kBands>{});
    for (size_t wi = 0; wi < wins.size(); ++wi) {
        const int ia = static_cast<int>(wins[wi][0] * kRate);
        const int ib = std::min(x.size(), static_cast<int>(wins[wi][1] * kRate));
        const int nw = ib - ia;
        if (nw < 16) continue;
        std::vector<double> w;
        if (whole && wi == 0 && wins[wi][0] == 0.0) {
            const int flat = std::max(8, nw / 3);
            const int taper = nw - flat;
            w.assign(nw, 1.0);
            for (int i = 0; i < taper; ++i)
                w[flat + i] = 0.5 * (1.0 + std::cos(kPi * i / std::max(1, taper)));
        } else {
            w = hann(nw);
        }
        const int nfft = std::max(4096, ceilPow2(nw));
        std::vector<double> bl(nfft, 0.0), br(nfft, 0.0);
        double sum = 0.0;
        for (int i = 0; i < nw; ++i) {
            bl[i] = x.l[ia + i] * w[i];
            br[i] = x.r[ia + i] * w[i];
            sum += w[i] * w[i];
        }
        Spectrum fl, fr;
        fft(bl, fl);
        fft(br, fr);
        const double scale = 2.0 / (nfft * sum);
        int b = 0;
        for (size_t kb = 0; kb < fl.size(); ++kb) {
            const double f = kb * kRate / nfft;
            if (f < cymEdge(0)) continue;
            while (b < E::kBands && f >= cymEdge(b + 1)) ++b;
            if (b >= E::kBands) break;
            p.l[wi][b] += std::norm(fl[kb]) * scale;
            p.r[wi][b] += std::norm(fr[kb]) * scale;
        }
        for (int q = 0; q < E::kBands; ++q) {
            p.l[wi][q] += 1e-24;
            p.r[wi][q] += 1e-24;
        }
    }
    return p;
}

// A body mode: its frequency, ring, rise, each channel's amplitude and the
// right channel's lead (radians).
struct CymMode {
    double hz = 0.0, tau = 0.0, rise = 0.0, aL = 0.0, aR = 0.0, lead = 0.0;
};

// The body's clean modes: the lines of the spectrum (from 80 ms to 1.4 s; a
// short sound's from 8 to 280 ms) that stand out of the median about them,
// the strongest first, none too near one already taken; each then measured
// in a few windows for its ring, whether it rises, and its two channels.
std::vector<CymMode> bodyModes(const Sound& ref, int most, double highest, bool brief) {
    std::vector<CymMode> modes;
    if (most <= 0) return modes;
    const int s0 = static_cast<int>((brief ? 0.008 : 0.08) * kRate);
    const int s1 = std::min(ref.size(), static_cast<int>((brief ? 0.28 : 1.4) * kRate));
    const int nw = s1 - s0;
    if (nw < 256) return modes;
    std::vector<double> bl(nw), br(nw);
    {
        const std::vector<double> w = hann(nw);
        for (int i = 0; i < nw; ++i) {
            bl[i] = ref.l[s0 + i] * w[i];
            br[i] = ref.r[s0 + i] * w[i];
        }
    }
    Spectrum xl, xr;
    fft(bl, xl);
    fft(br, xr);
    const int bins = static_cast<int>(xl.size());
    std::vector<double> p(bins), db(bins);
    for (int k = 0; k < bins; ++k) {
        p[k] = 0.5 * (std::norm(xl[k]) + std::norm(xr[k])) + 1e-30;
        db[k] = 10.0 * std::log10(p[k]);
    }
    const double df = kRate / nw;
    const int half = brief ? std::max(8, static_cast<int>(std::lround(80.0 / df)))
                           : std::max(10, static_cast<int>(std::lround(60.0 / df)));
    const double lowest = brief ? 250.0 : 140.0;
    const double stands = brief ? 13.0 : 12.0;
    std::vector<std::pair<double, int>> scored;
    for (int k = 1; k + 1 < bins; ++k) {
        const double f = k * df;
        if (!(p[k] > p[k - 1] && p[k] > p[k + 1]) || f < lowest || f > highest) continue;
        const int lo = std::max(1, k - half), hi = std::min(bins, k + half + 1);
        const double med = medianOf(std::vector<double>(db.begin() + lo, db.begin() + hi));
        if (db[k] - med >= stands) scored.push_back({p[k], k});
    }
    std::sort(scored.begin(), scored.end(),
              [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<double> chosen;
    for (const auto& s : scored) {
        const int k = s.second;
        double fm = k * df;
        if (!brief) {
            const double a = std::log(p[k - 1] + 1e-30), b = std::log(p[k] + 1e-30),
                         c = std::log(p[k + 1] + 1e-30);
            const double d = std::clamp(0.5 * (a - c) / (a - 2.0 * b + c + 1e-30), -0.5, 0.5);
            fm = (k + d) * df;
        }
        const double apart = brief ? std::max(25.0, 0.02 * fm) : std::max(18.0, 0.015 * fm);
        bool near = false;
        for (double f0 : chosen) near = near || std::abs(fm - f0) < apart;
        if (near) continue;
        chosen.push_back(fm);
        if (static_cast<int>(chosen.size()) >= most) break;
    }
    std::sort(chosen.begin(), chosen.end());
    if (chosen.empty()) return modes;

    static const Window kLong[] = {
        {0.02, 0.10}, {0.10, 0.28}, {0.28, 0.65}, {0.65, 1.30}, {1.30, 2.20}};
    static const Window kShort[] = {{0.004, 0.025}, {0.025, 0.065}, {0.065, 0.140}, {0.140, 0.280}};
    const Window* wins = brief ? kShort : kLong;
    const int count = brief ? 4 : 5;
    struct Cut {
        bool on = false;
        int nfft = 0;
        double scale = 0.0, length = 0.0;
        Spectrum l, r;
    };
    std::vector<Cut> cut(count);
    std::vector<double> tc(count);
    for (int wi = 0; wi < count; ++wi) {
        tc[wi] = 0.5 * (wins[wi][0] + wins[wi][1]);
        const int ia = static_cast<int>(wins[wi][0] * kRate);
        const int ib = std::min(ref.size(), static_cast<int>(wins[wi][1] * kRate));
        const int nn = ib - ia;
        if (nn < 64) continue;
        Cut& c = cut[wi];
        c.on = true;
        c.nfft = std::max(8192, ceilPow2(nn * 2));
        c.length = wins[wi][1] - wins[wi][0];
        const std::vector<double> w = hann(nn);
        std::vector<double> al(c.nfft, 0.0), ar(c.nfft, 0.0);
        double sum = 0.0;
        for (int i = 0; i < nn; ++i) {
            al[i] = ref.l[ia + i] * w[i];
            ar[i] = ref.r[ia + i] * w[i];
            sum += w[i] * w[i];
        }
        fft(al, c.l);
        fft(ar, c.r);
        c.scale = 2.0 / (c.nfft * sum);
    }
    for (double fm : chosen) {
        std::vector<double> pl(count, 0.0), pr(count, 0.0), lead(count, 0.0);
        for (int wi = 0; wi < count; ++wi) {
            const Cut& c = cut[wi];
            if (!c.on) continue;
            const double dff = kRate / c.nfft;
            const double bw = brief ? std::max(8.0, 1.5 / c.length) : std::max(4.5, 1.2 / c.length);
            const double in = brief ? 18.0 : 12.0, out = brief ? 60.0 : 40.0;
            const int top = static_cast<int>(c.l.size()) - 1;
            const auto first = [&](double hz) {
                return std::clamp(static_cast<int>(std::ceil(hz / dff - 1e-9)), 0, top + 1);
            };
            const auto last = [&](double hz) {
                return std::clamp(static_cast<int>(std::floor(hz / dff + 1e-9)), -1, top);
            };
            std::vector<double> gl, gr;
            for (int side = 0; side < 2; ++side) {
                const int a = first(side == 0 ? fm - out : fm + in);
                const int b = last(side == 0 ? fm - in : fm + out);
                for (int k = a; k <= b; ++k) {
                    gl.push_back(std::norm(c.l[k]));
                    gr.push_back(std::norm(c.r[k]));
                }
            }
            const double bgL = gl.empty() ? 0.0 : medianOf(gl) * c.scale;
            const double bgR = gr.empty() ? 0.0 : medianOf(gr) * c.scale;
            for (int k = first(fm - bw); k <= last(fm + bw); ++k) {
                pl[wi] += std::max(0.0, std::norm(c.l[k]) * c.scale - bgL);
                pr[wi] += std::max(0.0, std::norm(c.r[k]) * c.scale - bgR);
            }
            const int kc = std::clamp(static_cast<int>(std::lround(fm / dff)), 0, top);
            lead[wi] = std::arg(c.r[kc] * std::conj(c.l[kc]));
        }
        std::vector<double> rms(count);
        for (int wi = 0; wi < count; ++wi) rms[wi] = std::sqrt(0.5 * (pl[wi] + pr[wi]) + 1e-24);
        int pk = 0;
        if (!brief)
            for (int wi = 1; wi < 3; ++wi)
                if (rms[wi] > rms[pk]) pk = wi;
        if (rms[pk] < 1e-5) continue;
        // The ring: a line through the windows' levels (in the logarithm)
        // from the loudest on.
        std::vector<int> valid;
        for (int wi = pk; wi < count; ++wi)
            if (rms[wi] > rms[pk] * (brief ? 0.04 : 0.03)) valid.push_back(wi);
        CymMode m;
        m.hz = fm;
        if (valid.size() >= 2) {
            double sx = 0, sy = 0, sxx = 0, sxy = 0;
            for (int wi : valid) {
                const double x = tc[wi] - tc[pk], y = std::log(rms[wi]);
                sx += x;
                sy += y;
                sxx += x * x;
                sxy += x * y;
            }
            const double n = static_cast<double>(valid.size());
            const double slope = (n * sxy - sx * sy) / (n * sxx - sx * sx);
            m.tau = brief ? std::clamp(-1.0 / std::min(slope, -1.5), 0.012, 0.35)
                          : std::clamp(-1.0 / std::min(slope, -0.15), 0.04, 5.0);
        } else {
            m.tau = brief ? 0.045 : 0.25;
        }
        double gain = std::exp(-tc[pk] / m.tau);
        m.rise = brief ? 0.0015 : 0.002;
        if (!brief && pk >= 1 && rms[pk] > rms[0] * 1.25) {
            m.rise = std::clamp(tc[pk] * 0.45, 0.010, 0.12);
            gain = (1.0 - std::exp(-tc[pk] / m.rise)) * std::exp(-tc[pk] / m.tau);
        }
        m.aL = std::sqrt(2.0 * pl[pk]) / std::max(gain, 0.15);
        m.aR = std::sqrt(2.0 * pr[pk]) / std::max(gain, 0.15);
        if (!brief && m.aL > 1e-9 && m.aR > 1e-9) {
            const double ratio = std::clamp(m.aR / m.aL, 0.5, 2.0);
            const double mean = std::sqrt(0.5 * (m.aL * m.aL + m.aR * m.aR));
            m.aL = mean * std::sqrt(2.0 / (1.0 + ratio * ratio));
            m.aR = m.aL * ratio;
        }
        m.lead = lead[pk];
        modes.push_back(m);
    }
    return modes;
}

// The modes played back for n frames, each at a phase of its own.
Sound playModes(const std::vector<CymMode>& modes, int n, unsigned& seed) {
    Sound y;
    y.l.assign(n, 0.0);
    y.r.assign(n, 0.0);
    for (const CymMode& m : modes) {
        seed = seed * 1664525u + 1013904223u;
        const double p0 = 2.0 * kPi * ((seed >> 8) & 0xFFFFFF) / 16777216.0;
        const double w = 2.0 * kPi * m.hz / kRate;
        for (int i = 0; i < n; ++i) {
            const double t = i / kRate;
            const double env = (1.0 - std::exp(-t / m.rise)) * std::exp(-t / m.tau);
            y.l[i] += env * m.aL * std::cos(w * i + p0);
            y.r[i] += env * m.aR * std::cos(w * i + p0 + m.lead);
        }
    }
    return y;
}

// A band's part as it rings from the stroke: what does not bloom falls from
// one; what blooms leaves a reservoir that empties into it over the bloom.
double envShape(double t, double ts, double tb, double beta) {
    if (beta > 0.0 && std::abs(ts - tb) > 1e-4)
        return (1.0 - beta) * std::exp(-t / ts) +
               beta * (ts / (ts - tb)) * (std::exp(-t / ts) - std::exp(-t / tb));
    if (beta > 0.0) return (1.0 - beta) * std::exp(-t / ts) + beta * (t / ts) * std::exp(-t / ts);
    return std::exp(-t / ts);
}

// A stroke as its recording measures.
struct CymFit {
    Sound ref;
    double peak = 0.0;  // dB
    std::vector<CymMode> modes;
    std::array<double, E::kBands> fast{}, fastTau{}, modal{}, modalTau{}, turb{}, turbTau{},
        bloom{}, beta{}, ild{}, share{}, ratio{};
    // What its decay time makes of it (the rule below): the share of its
    // body its sheet rings, and for a stroke that is not all sheet, what its
    // noise in time needs: each group's swells and how alike its channels
    // are, and how far the fit lies from the recording's fine envelope.
    double decayMs = 0.0, mix = 1.0, fineDb = 0.0, click = 0.0, clickDb = 0.0;
    // Its rings as its windows gave them, whatever was made of them since:
    // what the hi-hat's pedal law is made of.
    std::array<double, E::kBands> lawFast{}, lawSlow{}, lawTurb{};
    std::array<double, E::kParts> swellFast{}, swellSlow{}, common{};
    // Its body's modes as the long windows found them come first (`own` of
    // them); the lines of a stroke that is not all sheet follow. And how
    // long each group of its bands takes to come up, ms.
    int own = 0;
    std::vector<double> ownAmp;  // ... each as loud as it was measured by itself
    std::array<double, E::kParts> onsetMs{};
};

}  // namespace
