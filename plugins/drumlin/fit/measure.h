// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// What is measured of a sound, and the score of a render against a recording.
#pragma once

#include "render.h"

namespace {

using Spectrum = std::vector<std::complex<double>>;

void fft(const std::vector<double>& in, Spectrum& out) {
    const size_t n = in.size();
    out.resize(n / 2 + 1);
    const pocketfft::shape_t shape{n};
    const pocketfft::stride_t sIn{sizeof(double)}, sOut{sizeof(std::complex<double>)};
    pocketfft::r2c(shape, sIn, sOut, 0, true, in.data(), out.data(), 1.0);
}

int floorDiv(int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }

// Where the hit is: the first sample past a quarter of the peak.
int hitAt(const std::vector<double>& x) {
    double peak = 0.0;
    for (double v : x) peak = std::max(peak, std::abs(v));
    for (size_t i = 0; i < x.size(); ++i)
        if (std::abs(x[i]) > 0.25 * peak) return static_cast<int>(i);
    return 0;
}

double at(const std::vector<double>& x, int i) {
    return i >= 0 && i < static_cast<int>(x.size()) ? x[i] : 0.0;
}

struct Bands {
    int size = 0, hop = 0, count = 0;
    std::vector<int> lo, hi;  // bins per band
    std::vector<double> window;
};

Bands makeBands(int size, int hop, double lowHz, double highHz, int count) {
    Bands b;
    b.size = size;
    b.hop = hop;
    b.window.resize(size);
    for (int i = 0; i < size; ++i) b.window[i] = 0.5 - 0.5 * std::cos(2.0 * kPi * (i + 0.5) / size);
    const double binHz = kRate / size;
    int last = -1;
    for (int k = 0; k < count; ++k) {
        const double a = lowHz * std::pow(highHz / lowHz, double(k) / count);
        const double z = lowHz * std::pow(highHz / lowHz, double(k + 1) / count);
        const int l = std::max(last + 1, static_cast<int>(a / binHz));
        const int h = std::min(std::max(l + 1, static_cast<int>(z / binHz)), size / 2);
        if (l >= h) continue;
        b.lo.push_back(l);
        b.hi.push_back(h);
        last = h - 1;
    }
    b.count = static_cast<int>(b.lo.size());
    return b;
}

// Band energies (dB) of x in frames centred from `from` for `frames` hops.
std::vector<double> energyMap(const std::vector<double>& x, int from, int frames, const Bands& b) {
    std::vector<double> out(static_cast<size_t>(frames) * b.count), buf(b.size);
    Spectrum spec;
    for (int f = 0; f < frames; ++f) {
        const int start = from + f * b.hop - b.size / 2;
        for (int i = 0; i < b.size; ++i) buf[i] = at(x, start + i) * b.window[i];
        fft(buf, spec);
        for (int k = 0; k < b.count; ++k) {
            double e = 0.0;
            for (int j = b.lo[k]; j < b.hi[k]; ++j) e += std::norm(spec[j]);
            out[static_cast<size_t>(f) * b.count + k] = 10.0 * std::log10(e + 1e-20);
        }
    }
    return out;
}

// Level (dB) of x every 2 ms from `from`, each over 8 ms around it.
constexpr int kLevelHop = 96, kLevelWindow = 384;
// The level over time counts down to this far under the recording's loudest
// frame. Further down is the room dying away for a second after a drum: many
// frames, and with them in the count a search covers them with a ring that
// is twice too long, at the cost of the stroke's first third of a second.
constexpr double kLevelFloor = 50.0;
std::vector<double> levels(const std::vector<double>& x, int from, int frames) {
    std::vector<double> out(frames);
    for (int f = 0; f < frames; ++f) {
        double e = 0.0;
        for (int i = 0; i < kLevelWindow; ++i) {
            const double v = at(x, from + f * kLevelHop + i - kLevelWindow / 2);
            e += v * v;
        }
        out[f] = 10.0 * std::log10(e / kLevelWindow + 1e-20);
    }
    return out;
}

// The power spectra (150 Hz to 20 kHz, n points) of x's frames from `from`,
// a quarter frame apart, summed up to each: row c holds the first c frames'.
struct FineSum {
    int n = 0, bins = 0, frames = 0;
    std::vector<double> sum;  // (frames + 1) x bins
};

int fineLow(int n) { return static_cast<int>(150.0 * n / kRate); }
int fineHigh(int n) { return static_cast<int>(20000.0 * n / kRate); }
int fineCount(int from, int to, int n) { return std::max(1, floorDiv(to - from - n, n / 4) + 1); }

FineSum fineSums(const std::vector<double>& x, int from, int frames, int n) {
    FineSum f;
    f.n = n;
    f.bins = fineHigh(n) - fineLow(n);
    f.frames = frames;
    f.sum.assign(static_cast<size_t>(frames + 1) * f.bins, 0.0);
    std::vector<double> buf(n), window(n);
    for (int i = 0; i < n; ++i) window[i] = 0.5 - 0.5 * std::cos(2.0 * kPi * (i + 0.5) / n);
    Spectrum spec;
    const int lo = fineLow(n);
    for (int k = 0; k < frames; ++k) {
        const int start = from + k * (n / 4);
        for (int i = 0; i < n; ++i) buf[i] = at(x, start + i) * window[i];
        fft(buf, spec);
        const double* prev = &f.sum[static_cast<size_t>(k) * f.bins];
        double* next = &f.sum[static_cast<size_t>(k + 1) * f.bins];
        for (int j = 0; j < f.bins; ++j) next[j] = prev[j] + std::norm(spec[lo + j]);
    }
    return f;
}

// The fine spectrum (dB) over the first `count` of a sum's frames.
std::vector<double> fineOf(const FineSum& f, int count) {
    count = std::clamp(count, 1, f.frames);
    std::vector<double> out(f.bins);
    const double* row = &f.sum[static_cast<size_t>(count) * f.bins];
    for (int j = 0; j < f.bins; ++j) out[j] = 10.0 * std::log10(row[j] / count + 1e-20);
    return out;
}

std::vector<double> fineSpectrum(const std::vector<double>& x, int from, int to, int n) {
    const int count = fineCount(from, to, n);
    return fineOf(fineSums(x, from, count, n), count);
}

// How far each bin of a fine spectrum (dB) stands above the mean of its
// third of an octave (dB): a pure tone stands 15 to 30 dB out, broad noise
// and a real drum's partials, which noise and damping widen, far less.
std::vector<double> prominence(const std::vector<double>& fine, int points) {
    const int lo = fineLow(points), n = static_cast<int>(fine.size());
    std::vector<double> sum(n + 1, 0.0), out(n);
    for (int i = 0; i < n; ++i) sum[i + 1] = sum[i] + fine[i];
    for (int i = 0; i < n; ++i) {
        const int k = lo + i;
        const int a = std::max(0, static_cast<int>(k / 1.12) - lo);
        const int b = std::min(n, static_cast<int>(k * 1.12) - lo + 1);
        out[i] = fine[i] - (sum[b] - sum[a]) / std::max(1, b - a);
    }
    return out;
}

// The fine bins' third octaves from 150 Hz, none under eight bins: where a
// spectrum's texture is taken. The edges, the last one the bins' count.
std::vector<int> thirds(int points, int n) {
    const int lo = fineLow(points);
    const double step = std::cbrt(2.0);
    std::vector<int> edges{0};
    for (double hz = 150.0 * step;; hz *= step) {
        const int e = static_cast<int>(hz * points / kRate) - lo;
        if (e >= n) break;
        if (e > edges.back() + 7) edges.push_back(e);
    }
    edges.push_back(n);
    return edges;
}

// A spectrum's prominences sorted within each third octave, the most first:
// how far its peaks stand out and its gaps fall, wherever in the third they are.
std::vector<double> ranked(const std::vector<double>& prom, const std::vector<int>& edges) {
    std::vector<double> out = prom;
    for (size_t k = 0; k + 1 < edges.size(); ++k)
        std::sort(out.begin() + edges[k], out.begin() + edges[k + 1], std::greater<double>());
    return out;
}

// One of the ring's spans, as the recordings have it.
struct Span {
    int from = 0, length = 0, points = 0;  // from the hit
    double top = -300.0;
    std::vector<double> prom;            // the recordings' most, each bin
    std::vector<int> edges;              // its third octaves
    std::vector<double> rank;            // the recordings' most, each rank of each third
    bool textured = false;               // fine and late enough for the texture
    int textureFrom = 0, textureTo = 0;  // ... which these thirds count in
};

// The ring: the render's narrow peaks (within 50 dB of the recordings'
// loudest bin) standing out further than any of the recordings does at the
// same bin, by more than kRingSlack dB (what a fixed noise seed's own random
// peaks reach), as the RMS over the worst handful: one pure tone 25 dB out
// where the recordings have noise scores about 5 dB.
//
// By rank (`rankSlack` not negative) a peak is also allowed where it stands
// out no further than the recordings' peaks of the same rank in its third
// octave do, by more than the slack: a cymbal's hundreds of partials are a
// little elsewhere in every cymbal, and a plate's lie where its lines put
// them, so the rule by bins alone passes only noise (another real ride
// scores 20 against a ride's recordings by bins, 2 by rank; a whistle the
// recordings have nothing like fails both).
constexpr double kRingSlack = 10.0;
constexpr double kRingSpans[4][2] = {{0.005, 0.06}, {0.06, 0.25}, {0.25, 1.5}, {1.5, 6.0}};
struct Ring {
    double gate = 0.0;  // by the rule in use
    double bin = 0.0;   // by bins alone
};

Ring ringOf(const Span& span, const std::vector<double>& fine, const std::vector<double>& prom,
            double rankSlack) {
    Ring out;
    double sum = 0.0;
    for (size_t i = 0; i < fine.size(); ++i) {
        if (fine[i] < span.top - 50.0) continue;
        const double over = prom[i] - std::max(span.prom[i], 0.0) - kRingSlack;
        if (over > 0.0) sum += over * over;
    }
    out.bin = std::sqrt(sum / 8.0);
    out.gate = out.bin;
    if (rankSlack < 0.0) return out;
    sum = 0.0;
    std::vector<int> order;
    for (size_t k = 0; k + 1 < span.edges.size(); ++k) {
        const int a = span.edges[k], b = span.edges[k + 1];
        order.resize(b - a);
        for (int i = 0; i < b - a; ++i) order[i] = a + i;
        std::sort(order.begin(), order.end(), [&](int x, int y) { return prom[x] > prom[y]; });
        for (int r = 0; r < b - a; ++r) {
            const int i = order[r];
            if (fine[i] < span.top - 50.0) continue;
            const double byBin = std::max(span.prom[i], 0.0) + kRingSlack;
            const double byRank = std::max(span.rank[a + r], 0.0) + rankSlack;
            const double over = prom[i] - std::max(byBin, byRank);
            if (over > 0.0) sum += over * over;
        }
    }
    out.gate = std::sqrt(sum / 8.0);
    return out;
}

// The texture: how far the render's prominences, sorted within each third
// octave from 500 Hz to 12 kHz, lie from a recording's, rank by rank (dB,
// the RMS over the thirds of each one's mean difference). Noise through a
// band is 2 to 3 dB of spread and a ride's partials 9 to 13, wherever the
// partials are.
double textureOf(const Span& span, const std::vector<double>& a, const std::vector<double>& b) {
    double sum = 0.0;
    int count = 0;
    for (int k = span.textureFrom; k < span.textureTo; ++k) {
        double d = 0.0;
        for (int i = span.edges[k]; i < span.edges[k + 1]; ++i) d += std::abs(a[i] - b[i]);
        d /= std::max(1, span.edges[k + 1] - span.edges[k]);
        sum += d * d;
        ++count;
    }
    return count > 0 ? std::sqrt(sum / count) : 0.0;
}

// Crest factors (peak over RMS, dB) and levels (dB) of x in 5 ms windows.
constexpr int kCrestWindow = 240;
void crests(const std::vector<double>& x, int from, int count, std::vector<double>& crest,
            std::vector<double>& level) {
    crest.assign(count, 0.0);
    level.assign(count, -200.0);
    for (int w = 0; w < count; ++w) {
        double peak = 0.0, e = 0.0;
        for (int i = 0; i < kCrestWindow; ++i) {
            const double v = at(x, from + w * kCrestWindow + i);
            peak = std::max(peak, std::abs(v));
            e += v * v;
        }
        const double rms = std::sqrt(e / kCrestWindow);
        crest[w] = 20.0 * std::log10((peak + 1e-12) / (rms + 1e-12));
        level[w] = 20.0 * std::log10(rms + 1e-12);
    }
}

// The stereo image of x[from, to), its ends tapered over `ramp` samples: in
// each of three bands (40 Hz to 300 Hz to 3 kHz to 16 kHz) the level
// difference (dB, left over right) and six times the channels' correlation.
// `heard`, when given, takes how much each band counts: all of it when the
// band holds a hundredth of the window's energy or more, none of it at a ten
// thousandth (a splash's lowest band is the stand's rumble, not the splash).
void stereoWindow(const Sound& x, int from, int to, int ramp, double* out,
                  double* heard = nullptr) {
    to = std::min(to, x.size());
    const int n = to - from;
    if (n < 32) {
        for (int k = 0; k < 3; ++k) {
            out[k * 2] = 0.0;
            out[k * 2 + 1] = 6.0;
            if (heard) heard[k] = 1.0;
        }
        return;
    }
    int nfft = 4096;
    while (nfft < n) nfft *= 2;
    std::vector<double> l(nfft, 0.0), r(nfft, 0.0);
    const int rr = std::min(std::max(ramp, 1), n / 2);
    for (int i = 0; i < n; ++i) {
        double w = 1.0;
        if (i < rr) w = 0.5 - 0.5 * std::cos(kPi * (i + 0.5) / rr);
        if (i >= n - rr) w = 0.5 - 0.5 * std::cos(kPi * (n - 1 - i + 0.5) / rr);
        l[i] = x.l[from + i] * w;
        r[i] = x.r[from + i] * w;
    }
    Spectrum fl, fr;
    fft(l, fl);
    fft(r, fr);
    const double edges[4] = {40.0, 300.0, 3000.0, 16000.0};
    double power[3] = {};
    for (int k = 0; k < 3; ++k) {
        const int a = static_cast<int>(std::ceil(edges[k] * nfft / kRate));
        const int b = static_cast<int>(std::ceil(edges[k + 1] * nfft / kRate));
        double ll = 0.0, rrr = 0.0, lr = 0.0;
        for (int j = a; j < b; ++j) {
            ll += std::norm(fl[j]);
            rrr += std::norm(fr[j]);
            lr += (fl[j] * std::conj(fr[j])).real();
        }
        out[k * 2] =
            10.0 * std::log10(std::max(ll, 1e-30)) - 10.0 * std::log10(std::max(rrr, 1e-30));
        out[k * 2 + 1] = 6.0 * lr / (std::sqrt(ll * rrr) + 1e-30);
        power[k] = ll + rrr;
    }
    if (heard) {
        const double all = power[0] + power[1] + power[2] + 1e-30;
        for (int k = 0; k < 3; ++k)
            heard[k] = std::clamp(
                (10.0 * std::log10(std::max(power[k] / all, 1e-30)) + 40.0) / 20.0, 0.0, 1.0);
    }
}

// What the velocity curves follow, of a sound about its hit: the hit's and
// the body's tilt (dB above 2 kHz over below), the crest factor of its first
// 60 ms (dB), and six times the octaves of its first quarter second's centroid.
void toneOf(const std::vector<double>& x, int hit, double* out) {
    const auto tilt = [&](int from, int to, bool centroid) {
        const int n = to - from;
        int nfft = 1024;
        while (nfft < n) nfft *= 2;
        std::vector<double> buf(nfft, 0.0);
        for (int i = 0; i < n; ++i)
            buf[i] = at(x, from + i) * (0.5 - 0.5 * std::cos(2.0 * kPi * (i + 0.5) / n));
        Spectrum s;
        fft(buf, s);
        double lo = 1e-30, hi = 1e-30, num = 0.0, den = 1e-30;
        for (int j = 1; j < nfft / 2; ++j) {
            const double hz = j * kRate / nfft, p = std::norm(s[j]);
            if (hz < 50.0 || hz > 20000.0) continue;
            (hz < 2000.0 ? lo : hi) += p;
            num += hz * p;
            den += p;
        }
        return centroid ? 6.0 * std::log2(num / den) : 10.0 * std::log10(hi / lo);
    };
    out[0] = tilt(hit, hit + 480, false);
    out[1] = tilt(hit + 2880, hit + 12000, false);
    double peak = 0.0, e = 0.0;
    for (int i = 0; i < 2880; ++i) {
        const double v = at(x, hit + i);
        peak = std::max(peak, std::abs(v));
        e += v * v;
    }
    out[2] = 20.0 * std::log10((peak + 1e-12) / (std::sqrt(e / 2880) + 1e-12));
    out[3] = tilt(hit, hit + 12000, true);
}

struct Score {
    double total = 0.0, hit = 0.0, body = 0.0, level = 0.0, wave = 0.0, fine = 0.0, crest = 0.0;
    double stereo = 0.0, ring = 0.0;
    double ringBin = 0.0, texture = 0.0, tail = 0.0;
    double attack = 0.0, wash = 0.0, flutter = 0.0;
    void add(const Score& s, double w) {
        attack += w * s.attack;
        wash += w * s.wash;
        flutter += w * s.flutter;
        ringBin += w * s.ringBin;
        texture += w * s.texture;
        tail += w * s.tail;
        total += w * s.total;
        hit += w * s.hit;
        body += w * s.body;
        level += w * s.level;
        wave += w * s.wave;
        fine += w * s.fine;
        crest += w * s.crest;
        stereo += w * s.stereo;
        ring += w * s.ring;
    }
};

// A recording as the score sees it, measured once.
struct Reference {
    int at = 0, after = 0;
    int hitFrames = 0, bodyFrames = 0, levelFrames = 0, fineFrames = 0, crestCount = 0;
    std::vector<double> mono, hitMap, bodyMap, level, fine, crest, crestLevel;
    std::vector<double> bodyWeight, levelWeight;
    double hitTop = 0.0, bodyTop = 0.0, levelTop = 0.0, fineTop = 0.0;
    int sustain = 0;  // the stereo sustain window's length
    double stereo[12] = {};
    double heard[6] = {};  // how much each band of its two stereo windows counts
    std::vector<std::vector<double>> texture;  // its ranked prominences, each textured span
    int tailFrames = 0;                        // its tail's map, from 2 s after the hit
    std::vector<double> tailMap;
    double tailTop = 0.0;
    std::vector<double> attackMap;  // its first 15 ms: seven bands in four spans
    double attackTop = 0.0;
    int washFrames = 0;  // its wash's map, from 0.1 s to 2 s after the hit
    std::vector<double> washMap;
    double washTop = 0.0;
    std::vector<double> flutter;  // how far each third's level flutters about its decay, dB
};

// A layer's recordings together.
struct Set {
    std::vector<Reference> refs;
    Bands hitBands, bodyBands;
    int pre = 0;
    int length = 0;           // the render's, from its stroke
    std::vector<Span> spans;  // the ring's
    double rankSlack = -1.0;  // ... and its rule by rank, when not negative
    Bands tailBands;
    Bands attackBands, flutterBands;
    double tone[4] = {};  // the velocity curves' measures, the set's mean
};

// The tail: twelve bands' levels in frames 43 ms apart from 2 s after the
// hit, down to 40 dB under the tail's loudest: what the body's weights,
// which fall with time, leave nearly uncounted.
constexpr int kTailFrom = 96000, kTailSize = 4096, kTailHop = 2048;
constexpr double kTailFloor = 40.0;

// The attack: seven bands' levels (1.1 to 21 kHz) in four spans of the
// stroke's first 15 ms: to 1 ms after the hit, to 3.5 ms, to 8 ms and to
// 15 ms, each the mean of 2.7 ms frames half a millisecond apart. The hit's
// map has 6 ms frames over 60 ms: it cannot tell a stick's tick, over in two
// milliseconds, from the same energy spread over eight, nor does one band
// 12 dB out for 10 ms cost it much. Frame by frame the bands would be the
// noise's own chance, which no search can move; a span's mean is not.
constexpr int kAttackSize = 128, kAttackHop = 24, kAttackFrames = 33, kAttackPre = 48;
constexpr int kAttackSpans = 4;
constexpr int kAttackSpan[kAttackSpans + 1] = {1, 5, 10, 19, 33};  // each span's first frame
constexpr double kAttackFloor = 40.0;

std::vector<double> attackSpans(const std::vector<double>& map, int bands) {
    std::vector<double> out(static_cast<size_t>(kAttackSpans) * bands);
    for (int k = 0; k < kAttackSpans; ++k)
        for (int b = 0; b < bands; ++b) {
            double e = 0.0;
            for (int f = kAttackSpan[k]; f < kAttackSpan[k + 1]; ++f)
                e += std::pow(10.0, 0.1 * map[static_cast<size_t>(f) * bands + b]);
            out[static_cast<size_t>(k) * bands + b] =
                10.0 * std::log10(e / (kAttackSpan[k + 1] - kAttackSpan[k]) + 1e-20);
        }
    return out;
}

// The wash: the tail's twelve bands from 30 ms to 2 s, every frame counted
// alike. The body's weights fall with time (a sixth at 0.4 s), so a crash's
// 30-150 ms bloom rise or a top that dies 5 dB early between 0.15 and 1 s
// costs the body little.
constexpr int kWashFrom = 1440, kWashTo = 96000;
constexpr double kWashFloor = 50.0;

// The flutter: how far each third octave's level (1 to 8 kHz, 21 ms frames
// 5 ms apart, 0.3 to 3.5 s after the hit) strays from its own smooth decay
// (a parabola in dB), as a standard deviation in dB. A cymbal's dense
// partials beat, about 1 dB of it; noise through a band and a few steady
// partials both flutter less. The score is six times the difference.
constexpr int kFlutterFrom = 14400, kFlutterTo = 168000, kFlutterSize = 1024, kFlutterHop = 240;

std::vector<double> flutterOf(const std::vector<double>& x, int hit, int after, const Bands& b) {
    const int frames =
        (std::min(after, kFlutterTo) - kFlutterFrom - kFlutterSize / 2) / kFlutterHop;
    if (frames < 100) return {};
    const auto map = energyMap(x, hit + kFlutterFrom, frames, b);
    std::vector<double> out(b.count);
    for (int k = 0; k < b.count; ++k) {
        // Least squares of a parabola over t in [-1, 1].
        double s0 = 0, s1 = 0, s2 = 0, s3 = 0, s4 = 0, y0 = 0, y1 = 0, y2 = 0;
        for (int f = 0; f < frames; ++f) {
            const double t = 2.0 * f / (frames - 1) - 1.0,
                         y = map[static_cast<size_t>(f) * b.count + k];
            s0 += 1.0;
            s1 += t;
            s2 += t * t;
            s3 += t * t * t;
            s4 += t * t * t * t;
            y0 += y;
            y1 += y * t;
            y2 += y * t * t;
        }
        // The moments' matrix, solved by Cramer's rule.
        const double det =
            s0 * (s2 * s4 - s3 * s3) - s1 * (s1 * s4 - s3 * s2) + s2 * (s1 * s3 - s2 * s2);
        const double a =
            (y0 * (s2 * s4 - s3 * s3) - s1 * (y1 * s4 - s3 * y2) + s2 * (y1 * s3 - s2 * y2)) / det;
        const double bb =
            (s0 * (y1 * s4 - s3 * y2) - y0 * (s1 * s4 - s3 * s2) + s2 * (s1 * y2 - y1 * s2)) / det;
        const double cc =
            (s0 * (s2 * y2 - y1 * s3) - s1 * (s1 * y2 - y1 * s2) + y0 * (s1 * s3 - s2 * s2)) / det;
        double sum = 0.0;
        for (int f = 0; f < frames; ++f) {
            const double t = 2.0 * f / (frames - 1) - 1.0;
            const double d = map[static_cast<size_t>(f) * b.count + k] - (a + bb * t + cc * t * t);
            sum += d * d;
        }
        out[k] = std::sqrt(sum / frames);
    }
    return out;
}

std::vector<double> weigh(int frames, int hop, int pre) {
    std::vector<double> w(frames);
    for (int f = 0; f < frames; ++f) {
        const double sec = (f * hop - pre) / kRate;
        w[f] = sec < 0.0 ? 0.5 : 1.0 / (1.0 + sec / 0.08);
    }
    return w;
}

Set measure(const Spec& spec, const Target& t) {
    Set set;
    set.pre = static_cast<int>(spec.before * kRate);
    const int hs = static_cast<int>(std::lround(0.006 * kRate / 2.0)) * 2;
    const int hh = std::max(1, static_cast<int>(std::lround(0.00075 * kRate)));
    set.hitBands = makeBands(hs, hh, 150.0, 20000.0, 28);
    set.bodyBands = makeBands(2048, 256, 25.0, 20000.0, 44);
    set.tailBands = makeBands(kTailSize, kTailHop, 250.0, 16000.0, 12);
    set.attackBands = makeBands(kAttackSize, kAttackHop, 1147.0, 21000.0, 7);
    set.flutterBands = makeBands(kFlutterSize, kFlutterHop, 1000.0, 8000.0, 9);
    set.rankSlack = spec.rankSlack;
    int longest = 0;
    for (const Sound& x : t.hits) {
        Reference r;
        r.mono = monoOf(x);
        const int n = static_cast<int>(r.mono.size());
        r.at = hitAt(r.mono);
        r.after = std::min(n - r.at, static_cast<int>(spec.longest * kRate));
        r.hitFrames = (set.pre + static_cast<int>(0.06 * kRate)) / hh;
        r.bodyFrames = std::max(1, (set.pre + r.after) / 256);
        r.levelFrames = std::max(1, (set.pre + r.after) / kLevelHop);
        r.hitMap = energyMap(r.mono, r.at - set.pre, r.hitFrames, set.hitBands);
        r.bodyMap = energyMap(r.mono, r.at - set.pre, r.bodyFrames, set.bodyBands);
        r.level = levels(r.mono, r.at - set.pre, r.levelFrames);
        const int f0 = r.at + static_cast<int>(0.005 * kRate), f1 = r.at + r.after;
        r.fineFrames = fineCount(f0, f1, 2048);
        r.fine = fineSpectrum(r.mono, f0, f1, 2048);
        r.crestCount = std::min(r.after, static_cast<int>(0.06 * kRate)) / kCrestWindow;
        crests(r.mono, r.at, r.crestCount, r.crest, r.crestLevel);
        r.hitTop = *std::max_element(r.hitMap.begin(), r.hitMap.end());
        r.bodyTop = *std::max_element(r.bodyMap.begin(), r.bodyMap.end());
        r.levelTop = *std::max_element(r.level.begin(), r.level.end());
        r.fineTop = *std::max_element(r.fine.begin(), r.fine.end());
        r.bodyWeight = weigh(r.bodyFrames, 256, set.pre);
        r.levelWeight = weigh(r.levelFrames, kLevelHop, set.pre);
        r.tailFrames = std::max(0, (r.after - kTailFrom - kTailSize / 2) / kTailHop);
        if (r.tailFrames > 0) {
            r.tailMap = energyMap(r.mono, r.at + kTailFrom, r.tailFrames, set.tailBands);
            r.tailTop = *std::max_element(r.tailMap.begin(), r.tailMap.end());
        }
        r.attackMap =
            attackSpans(energyMap(r.mono, r.at - kAttackPre, kAttackFrames, set.attackBands),
                        set.attackBands.count);
        r.attackTop = *std::max_element(r.attackMap.begin(), r.attackMap.end());
        r.washFrames =
            std::max(0, (std::min(r.after, kWashTo) - kWashFrom - kTailSize / 2) / kTailHop);
        if (r.washFrames > 0) {
            r.washMap = energyMap(r.mono, r.at + kWashFrom, r.washFrames, set.tailBands);
            r.washTop = *std::max_element(r.washMap.begin(), r.washMap.end());
        }
        r.flutter = flutterOf(r.mono, r.at, r.after, set.flutterBands);
        stereoWindow(x, r.at, r.at + 1440, 96, r.stereo, r.heard);
        const int s0 = r.at + 2880, s1 = std::min(n, r.at + 72000);
        r.sustain = std::max(0, s1 - s0);
        stereoWindow(x, s0, s1, 480, r.stereo + 6, r.heard + 3);
        double tone[4];
        toneOf(r.mono, r.at, tone);
        for (int k = 0; k < 4; ++k) set.tone[k] += tone[k] / t.hits.size();
        longest = std::max(longest, n - r.at);
        set.refs.push_back(std::move(r));
    }
    // The ring's spans: each as fine as every recording allows, and the
    // recordings' own prominence there, the most of any at each bin, widened
    // a bin either side.
    for (int k = 0; k < 4; ++k) {
        Span span;
        span.from = static_cast<int>(kRingSpans[k][0] * kRate);
        int shortest = 1 << 30;
        for (const Reference& r : set.refs) {
            const int n = static_cast<int>(r.mono.size());
            shortest =
                std::min(shortest, std::min(n - r.at, static_cast<int>(kRingSpans[k][1] * kRate)) -
                                       span.from);
        }
        if (shortest < 512) continue;
        span.length = shortest;
        span.points = 1024;
        while (span.points < 8192 && span.points * 2 <= shortest) span.points *= 2;
        for (const Reference& r : set.refs) {
            const int n = static_cast<int>(r.mono.size());
            const int s0 = r.at + span.from;
            const int s1 = std::min(n, r.at + static_cast<int>(kRingSpans[k][1] * kRate));
            const auto fine = fineSpectrum(r.mono, s0, s1, span.points);
            const auto prom = prominence(fine, span.points);
            span.top = std::max(span.top, *std::max_element(fine.begin(), fine.end()));
            if (span.prom.empty()) {
                span.prom.assign(prom.size(), -300.0);
                span.rank.assign(prom.size(), -300.0);
                span.edges = thirds(span.points, static_cast<int>(prom.size()));
            }
            const auto rank = ranked(prom, span.edges);
            for (size_t i = 0; i < prom.size(); ++i) {
                span.prom[i] = std::max(span.prom[i], prom[i]);
                span.rank[i] = std::max(span.rank[i], rank[i]);
            }
        }
        // The texture's: the spans from 60 ms on at their finest (the first of
        // them is a bell's clang and a hard stroke's bloom), each recording's
        // over the same length as the render's.
        span.textured = span.points == 8192 && kRingSpans[k][0] >= 0.06;
        if (span.textured) {
            const int lo = fineLow(span.points);
            const double binHz = kRate / span.points;
            const int count = static_cast<int>(span.edges.size()) - 1;
            span.textureFrom = count;
            span.textureTo = 0;
            for (int e = 0; e < count; ++e) {
                if ((lo + span.edges[e]) * binHz < 300.0 ||
                    (lo + span.edges[e + 1]) * binHz > 12000.0)
                    continue;
                span.textureFrom = std::min(span.textureFrom, e);
                span.textureTo = std::max(span.textureTo, e + 1);
            }
            for (Reference& r : set.refs) {
                const int s0 = r.at + span.from;
                const auto fine = fineSpectrum(r.mono, s0, s0 + span.length, span.points);
                r.texture.push_back(ranked(prominence(fine, span.points), span.edges));
            }
        }
        std::vector<double> wide = span.prom;
        for (size_t i = 0; i < wide.size(); ++i) {
            if (i > 0) wide[i] = std::max(wide[i], span.prom[i - 1]);
            if (i + 1 < wide.size()) wide[i] = std::max(wide[i], span.prom[i + 1]);
        }
        span.prom = wide;
        set.spans.push_back(span);
    }
    set.length =
        std::min(longest, static_cast<int>(std::max(6.0, spec.longest) * kRate)) + 4096 + 1024;
    return set;
}

// Mean squared dB difference over the first n values, each side floored
// `floorDb` below the reference's top so that what neither can hear does not
// count; with weights, one for each frame of `bands` values.
double mapDistance(const std::vector<double>& a, const std::vector<double>& b, size_t n, int bands,
                   double top, double floorDb, const std::vector<double>* weight) {
    double sum = 0.0, norm = 0.0;
    const double floor = top - floorDb;
    for (size_t i = 0; i < n; ++i) {
        const double w = weight ? (*weight)[i / bands] : 1.0;
        const double d = std::max(a[i], floor) - std::max(b[i], floor);
        sum += w * d * d;
        norm += w;
    }
    return sum / std::max(norm, 1e-9);
}

// A render measured as the set's recordings are, each part as long as the
// longest recording needs.
struct Rendered {
    int at = 0;
    std::vector<double> mono, hitMap, bodyMap, level, crest, crestLevel;
    FineSum fine;
    double attack[6] = {};
    std::map<int, std::array<double, 6>> sustain;  // by the window's length
    double tone[4] = {};
    double ring = 0.0, ringBin = 0.0;
    std::vector<std::vector<double>> texture;  // its ranked prominences, each textured span
    std::vector<double> tailMap;
    std::vector<double> attackMap, washMap;
    std::map<int, std::vector<double>> flutter;  // by how much of the sound it is over
};

Rendered measureRender(const Set& set, const Sound& y) {
    Rendered m;
    m.mono = monoOf(y);
    m.at = hitAt(m.mono);
    int hitFrames = 0, bodyFrames = 0, levelFrames = 0, fineFrames = 0, crestCount = 0;
    int tailFrames = 0, washFrames = 0;
    for (const Reference& r : set.refs) {
        tailFrames = std::max(tailFrames, r.tailFrames);
        washFrames = std::max(washFrames, r.washFrames);
        if (!r.flutter.empty() && !m.flutter.count(r.after))
            m.flutter[r.after] = flutterOf(m.mono, m.at, r.after, set.flutterBands);
        hitFrames = std::max(hitFrames, r.hitFrames);
        bodyFrames = std::max(bodyFrames, r.bodyFrames);
        levelFrames = std::max(levelFrames, r.levelFrames);
        fineFrames = std::max(fineFrames, r.fineFrames);
        crestCount = std::max(crestCount, r.crestCount);
        if (!m.sustain.count(r.sustain)) {
            std::array<double, 6> v{};
            stereoWindow(y, m.at + 2880, m.at + 2880 + r.sustain, 480, v.data());
            m.sustain[r.sustain] = v;
        }
    }
    m.hitMap = energyMap(m.mono, m.at - set.pre, hitFrames, set.hitBands);
    m.bodyMap = energyMap(m.mono, m.at - set.pre, bodyFrames, set.bodyBands);
    m.level = levels(m.mono, m.at - set.pre, levelFrames);
    m.fine = fineSums(m.mono, m.at + static_cast<int>(0.005 * kRate), fineFrames, 2048);
    crests(m.mono, m.at, crestCount, m.crest, m.crestLevel);
    stereoWindow(y, m.at, m.at + 1440, 96, m.attack);
    toneOf(m.mono, m.at, m.tone);
    if (tailFrames > 0) m.tailMap = energyMap(m.mono, m.at + kTailFrom, tailFrames, set.tailBands);
    m.attackMap = attackSpans(energyMap(m.mono, m.at - kAttackPre, kAttackFrames, set.attackBands),
                              set.attackBands.count);
    if (washFrames > 0) m.washMap = energyMap(m.mono, m.at + kWashFrom, washFrames, set.tailBands);
    for (const auto& span : set.spans) {
        const int s0 = m.at + span.from;
        const auto fine = fineSpectrum(m.mono, s0, s0 + span.length, span.points);
        const auto prom = prominence(fine, span.points);
        const Ring ring = ringOf(span, fine, prom, set.rankSlack);
        m.ring = std::max(m.ring, ring.gate);
        m.ringBin = std::max(m.ringBin, ring.bin);
        if (span.textured) m.texture.push_back(ranked(prom, span.edges));
    }
    return m;
}

// The render against one recording, as analyze.py's score has it but for
// the ring, which is the set's.
Score scoreAgainst(const Set& set, const Reference& ref, const Rendered& m) {
    Score s;
    const int hb = set.hitBands.count, bb = set.bodyBands.count;
    s.hit = std::sqrt(
        mapDistance(ref.hitMap, m.hitMap, ref.hitMap.size(), 1, ref.hitTop, 60.0, nullptr));
    (void)hb;
    s.body = std::sqrt(mapDistance(ref.bodyMap, m.bodyMap, ref.bodyMap.size(), bb, ref.bodyTop,
                                   70.0, &ref.bodyWeight));
    s.level = std::sqrt(mapDistance(ref.level, m.level, ref.level.size(), 1, ref.levelTop,
                                    kLevelFloor, &ref.levelWeight));
    {
        const int n = static_cast<int>(0.020 * kRate), k0 = static_cast<int>(0.001 * kRate);
        const int a0 = std::max(0, ref.at - k0), b0 = std::max(0, m.at - k0);
        const int count = std::min(ref.at + n - a0, m.at + n - b0);
        double ab = 0.0, aa = 0.0, bb2 = 0.0;
        for (int i = 0; i < count; ++i) {
            const double a = at(ref.mono, a0 + i), b = at(m.mono, b0 + i);
            ab += a * b;
            aa += a * a;
            bb2 += b * b;
        }
        s.wave = 10.0 * (1.0 - ab / std::sqrt(aa * bb2 + 1e-30));
    }
    const auto fine = fineOf(m.fine, ref.fineFrames);
    s.fine = std::sqrt(mapDistance(ref.fine, fine, fine.size(), 1, ref.fineTop, 60.0, nullptr));
    if (ref.crestCount > 0) {
        const double top = *std::max_element(ref.crestLevel.begin(), ref.crestLevel.end());
        double sum = 0.0;
        int n = 0;
        for (int w = 0; w < ref.crestCount; ++w)
            if (ref.crestLevel[w] > top - 30.0) {
                const double d = ref.crest[w] - m.crest[w];
                sum += d * d;
                ++n;
            }
        s.crest = n > 0 ? std::sqrt(sum / n) : 0.0;
    }
    {
        const auto& sustain = m.sustain.at(ref.sustain);
        double sum = 0.0, count = 0.0;
        for (int k = 0; k < 6; ++k) {
            const double d0 = ref.stereo[k] - m.attack[k], d1 = ref.stereo[6 + k] - sustain[k];
            const double w0 = ref.heard[k / 2], w1 = ref.heard[3 + k / 2];
            sum += w0 * d0 * d0 + w1 * d1 * d1;
            count += w0 + w1;
        }
        s.stereo = std::sqrt(sum / std::max(count, 1e-9));
    }
    s.ring = m.ring;
    s.ringBin = m.ringBin;
    {
        double sum = 0.0;
        int count = 0, k = 0;
        for (const Span& span : set.spans) {
            if (!span.textured) continue;
            const double d = textureOf(span, ref.texture[k], m.texture[k]);
            sum += d * d;
            ++count;
            ++k;
        }
        s.texture = count > 0 ? std::sqrt(sum / count) : 0.0;
    }
    if (ref.tailFrames > 0)
        s.tail = std::sqrt(mapDistance(ref.tailMap, m.tailMap, ref.tailMap.size(), 1, ref.tailTop,
                                       kTailFloor, nullptr));
    s.attack = std::sqrt(mapDistance(ref.attackMap, m.attackMap, ref.attackMap.size(), 1,
                                     ref.attackTop, kAttackFloor, nullptr));
    if (ref.washFrames > 0)
        s.wash = std::sqrt(mapDistance(ref.washMap, m.washMap, ref.washMap.size(), 1, ref.washTop,
                                       kWashFloor, nullptr));
    if (!ref.flutter.empty()) {
        const auto& mine = m.flutter.at(ref.after);
        double sum = 0.0;
        for (size_t k = 0; k < ref.flutter.size(); ++k) {
            const double d = 6.0 * (mine[k] - ref.flutter[k]);
            sum += d * d;
        }
        s.flutter = std::sqrt(sum / ref.flutter.size());
    }
    s.total = (s.hit + s.body + s.level + s.fine + s.crest + s.stereo) / 6.0 + s.ring;
    return s;
}

}  // namespace
