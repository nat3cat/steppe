// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// What Meridian and Kestrel measure loudness with: true peaks, K-weighting and
// gated blocks, as BS.1770 and EBU 3342 say. Included in a script's
// namespace, after kTaps (even, 48 at most) and kHalf, half of it.

double besselI0(double x) {
    double sum = 1.0, term = 1.0;
    for (int k = 1; k < 32; ++k) {
        const double q = x / (2.0 * k);
        term *= q * q;
        sum += term;
    }
    return sum;
}

// The true-peak interpolators: a sinc under a Kaiser window for each sample
// and the three points after it, kTaps taps long, each summing to 1.
void designTruePeak(Array<Array<double, 4>, 48>& fir) {
    const double beta = 8.0;
    for (int k = 0; k < 4; ++k) {
        double sum = 0.0;
        for (int j = 0; j < kTaps; ++j) {
            const double u = j - kHalf + k / 4.0;
            const double s = u == 0.0 ? 1.0 : sin(pi * u) / (pi * u);
            const double r = 1.0 - (u / kHalf) * (u / kHalf);
            const double w = r > 0.0 ? besselI0(beta * sqrt(r)) / besselI0(beta) : 0.0;
            fir[j][k] = s * w;
            sum += s * w;
        }
        for (int j = 0; j < kTaps; ++j) fir[j][k] /= sum;
    }
}

// The top of a peak through three neighbouring points: the vertex of the
// parabola through them, when b is the highest.
double vertex(double a, double b, double c) {
    const double bend = a - 2.0 * b + c;
    if (bend >= 0.0) return b;
    return b - 0.125 * (a - c) * (a - c) / bend;
}

// One channel's true peak: the signal at three points between each pair of
// samples, each local top refined by a parabola. push() returns the peak
// around sample n - kHalf: its own value and the highest point on either side
// of it. Where the samples there are all below `gate` it returns the sample
// alone: a peak between samples of real audio rises at most about 3 dB above
// its neighbours.
struct TruePeak {
    Array<double, 96> hist;  // the last kTaps inputs, twice over, read as one run
    int at = 0;
    double before = 0.0;     // the highest point between the previous pair
    double lastPoint = 0.0;  // the last interpolated point of the previous pair

    void clear() {
        hist.fill(0.0);
        at = 0;
        before = 0.0;
        lastPoint = 0.0;
    }

    double push(double x, const Array<Array<double, 4>, 48>& h, double gate = 0.0) {
        at = at == 0 ? kTaps - 1 : at - 1;
        hist[at] = x;
        hist[at + kTaps] = x;
        // hist[at + j] is x[n - j]; the pair is x[n - kHalf] and x[n - kHalf + 1].
        const double a = abs(hist[at + kHalf]), b = abs(hist[at + kHalf - 1]);
        const double around =
            max(max(a, b), max(abs(hist[at + kHalf + 1]), abs(hist[at + kHalf - 2])));
        if (around < gate) {
            lastPoint = b;
            before = 0.0;
            return a;
        }
        Array<double, 6> s;
        s[0] = lastPoint;
        s[1] = a;
        // Read the history once for all phases, keeping each sum's tap order.
        double y1 = 0.0, y2 = 0.0, y3 = 0.0;
        for (int j = 0; j < kTaps; ++j) {
            const double v = hist[at + j];
            y1 += h[j][1] * v;
            y2 += h[j][2] * v;
            y3 += h[j][3] * v;
        }
        s[2] = abs(y1);
        s[3] = abs(y2);
        s[4] = abs(y3);
        s[5] = b;
        double top = 0.0;
        for (int k = 1; k <= 4; ++k)
            if (s[k] >= s[k - 1] && s[k] >= s[k + 1])
                top = max(top, vertex(s[k - 1], s[k], s[k + 1]));
        top = max(top, max(s[2], max(s[3], s[4])));
        lastPoint = s[4];
        const double peak = max(s[1], max(top, before));
        before = top;
        return peak;
    }
};

// A second-order section, transposed direct form II, with its coefficients given.
struct Section {
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
    double z1 = 0.0, z2 = 0.0;
    void clear() {
        z1 = 0.0;
        z2 = 0.0;
    }
    double process(double x) {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};

// BS.1770's K-weighting at any sample rate: its high shelf and its
// high-pass, each the analogue prototype behind the standard's 48 kHz
// coefficients, through the bilinear transform.
struct KWeighting {
    Section shelf, high;
    void design(double fs) {
        double k = tan(pi * 1681.974450955533 / fs);
        double q = 0.7071752369554196;
        const double vh = pow(10.0, 3.999843853973347 / 20.0);
        const double vb = pow(vh, 0.4996667741545416);
        double a0 = 1.0 + k / q + k * k;
        shelf.b0 = (vh + vb * k / q + k * k) / a0;
        shelf.b1 = 2.0 * (k * k - vh) / a0;
        shelf.b2 = (vh - vb * k / q + k * k) / a0;
        shelf.a1 = 2.0 * (k * k - 1.0) / a0;
        shelf.a2 = (1.0 - k / q + k * k) / a0;
        k = tan(pi * 38.13547087602444 / fs);
        q = 0.5003270373238773;
        a0 = 1.0 + k / q + k * k;
        high.b0 = 1.0;
        high.b1 = -2.0;
        high.b2 = 1.0;
        high.a1 = 2.0 * (k * k - 1.0) / a0;
        high.a2 = (1.0 - k / q + k * k) / a0;
    }
    void clear() {
        shelf.clear();
        high.clear();
    }
    double process(double x) { return high.process(shelf.process(x)); }
};

// Loudness in LUFS of a mean square (K-weighted, summed over channels).
double lufs(double meanSquare) {
    return meanSquare > 1e-12 ? -0.691 + 10.0 * log10(meanSquare) : -120.0;
}

// The blocks over -70 LUFS, by loudness in tenths up to +20: what a whole
// programme's gates need of them, however long it runs.
struct GatedBlocks {
    Array<double, 900> energy;
    Array<int, 900> count;
    double total = 0.0;
    int blocks = 0;
    double low = -120.0;  // the loudness range's ends, as range() left them
    double high = -120.0;

    void clear() {
        energy.fill(0.0);
        count.fill(0);
        total = 0.0;
        blocks = 0;
        low = -120.0;
        high = -120.0;
    }

    void add(double level, double meanSquare) {
        if (level <= -70.0) return;
        const int bin = clamp(floorToInt((level + 70.0) * 10.0), 0, 899);
        energy[bin] += meanSquare;
        count[bin] += 1;
        total += meanSquare;
        blocks += 1;
    }

    double levelOf(int bin) const { return -70.0 + (bin + 0.5) * 0.1; }

    // The loudness of the blocks at most 10 LU under the mean of all.
    double integrated() const {
        if (blocks == 0) return -120.0;
        const double gate = lufs(total / blocks) - 10.0;
        double e = 0.0;
        int n = 0;
        for (int b = 0; b < 900; ++b) {
            if (count[b] == 0 || levelOf(b) <= gate) continue;
            e += energy[b];
            n += count[b];
        }
        return n > 0 ? lufs(e / n) : -120.0;
    }

    // From the 10th to the 95th percentile of the blocks at most 20 LU under
    // the mean of all; as it was while fewer than two pass.
    double range() {
        if (blocks == 0) return max(0.0, high - low);
        const double gate = lufs(total / blocks) - 20.0;
        int n = 0;
        for (int b = 0; b < 900; ++b)
            if (levelOf(b) > gate) n += count[b];
        if (n < 2) return max(0.0, high - low);
        int seen = 0;
        double tenth = 0.0;
        bool found = false;
        for (int b = 0; b < 900; ++b) {
            if (levelOf(b) <= gate) continue;
            seen += count[b];
            if (!found && seen >= 0.10 * n) {
                tenth = levelOf(b);
                found = true;
            }
            if (seen >= 0.95 * n) {
                high = levelOf(b);
                break;
            }
        }
        low = tenth;
        return max(0.0, high - low);
    }
};
