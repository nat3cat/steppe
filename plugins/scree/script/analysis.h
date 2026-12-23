// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

constexpr int kMaxBin = 4096;
double powerDb(double value) { return value > 1e-12 ? 10.0 * log10(value) : -120.0; }
double ease(double t) {
    const double x = clamp(t, 0.0, 1.0);
    return x * x * (3.0 - 2.0 * x);
}
double climb(double above) { return ease((above + 6.0) / 12.0); }
double lineHz(int i) { return 20.0 * exp2(.25 * i); }
double slopeAt(double f) { return clamp(4.0 * log2(max(20.0, f) / 20.0), 0.0, 40.0); }
double follow(double seconds, double timeMs) {
    return timeMs > 0.0 ? 1.0 - exp(-seconds * 1000.0 / timeMs) : 1.0;
}

// A stationary sinusoid rotates through the same angle on successive
// hops, even between bins. Compare the two rotations without unwrapping
// either angle or taking a derivative across a phase discontinuity.
struct Turn {
    double x = 0.0, y = 0.0, dx = 0.0, dy = 0.0;
    double change(double a, double b, double square) {
        const double h = square > 1e-24 ? 1.0 / sqrt(square) : 0.0;
        const double u = a * h, v = b * h;
        const double p = u * x + v * y, q = v * x - u * y;
        const double agreement = p * dx + q * dy;
        x = u;
        y = v;
        dx = p;
        dy = q;
        return clamp(1.0 - agreement, 0.0, 1.0);
    }
};
struct Line {
    Turn l, r;
    double p = 0.0, key = 0.0, motion = 0.0, mean = 0.0, noise = 0.0;
    double weight = 0.0, floorDb = 0.0, reach = 0.0, desired = 0.0, reduction = 0.0;
    double held = 0.0, flux = 0.0;
    double at = 0.0, hiss = 0.0, aligned = 0.0;
    // A Hann-windowed partial has opposite phase in its adjacent
    // lines. Only carry a narrow decision across this same partial.
    double same(const Line& b) const {
        const double u = l.x * b.l.x + l.y * b.l.y;
        const double v = r.x * b.r.x + r.y * b.r.y;
        const double common = (l.x * l.x + l.y * l.y) * (b.l.x * b.l.x + b.l.y * b.l.y) +
                              (r.x * r.x + r.y * r.y) * (b.r.x * b.r.x + b.r.y * b.r.y);
        return ease((-(u + v) / max(1.0, common) - .68) / .30);
    }
    int width = 1, radius = 1;
    void prepare(int j, double spacing) {
        const double f = j * spacing;
        at = slopeAt(f);
        width = max(4, roundToInt(.31 * (j + 140.0 / spacing)));
        radius = max(1, roundToInt(.029 * j));
    }
    void observe(double a, double b, double c, double d, double scale) {
        const double u = a * a + b * b, v = c * c + d * d;
        const double loss = u * l.change(a, b, u) + v * r.change(c, d, v);
        motion = u + v > 1e-20 ? loss / (u + v) : 0.0;
        p = (u + v) * scale;
    }
};
struct Bands {
    Array<double, kMaxBin + 2> prefix;
    int n = 0;
    void clear() {
        n = 0;
        prefix[0] = 0.0;
    }
    void add(double p) {
        prefix[n + 1] = prefix[n] + p;
        ++n;
    }
    double average(int a, int b) const {
        const int lo = max(0, a), hi = min(n, b + 1);
        return hi > lo ? max(0.0, prefix[hi] - prefix[lo]) / (hi - lo) : 0.0;
    }
    double shoulders(int k, int w) const {
        // Leave a gap for the three-bin main lobe. Taking the louder
        // side keeps an abrupt spectral edge from looking like a whistle.
        return max(average(k - w, k - 2), average(k + 2, k + w));
    }
};
struct Voice {
    double body = 0.0, air = 0.0, unsteady = 0.0, tallest = 0.0;
    double random = 0.0, drive = 0.0, level = -120.0;
    void clear() {
        body = 0.0;
        air = 0.0;
        unsteady = 0.0;
        tallest = 0.0;
    }
    void hear(const Line& x, double hz) {
        if (hz < 240.0) return;
        const double high = x.hiss * x.p;
        const double low = x.p - high;
        body += low;
        air += high;
        unsteady += high * x.motion;
        tallest = max(tallest, high);
    }
    void decide(double threshold, double excess) {
        const double density = air > 1e-12 ? ease((air / tallest - 1.6) / 6.0) : 0.0;
        random = air > 1e-12 ? density * ease(unsteady / air * 3.5) : 0.0;
        level = powerDb(air / 3.0);
        const double balance = level - powerDb(body / 3.0);
        drive = random * climb(level - threshold) * ease((balance - excess + 4.0) / 12.0);
    }
};
