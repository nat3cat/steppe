// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// A source at the centre and a pair at each harmonic. The centre can
// have hundreds of partials on a bass key, so it reads octave tables.
// The two side sources build their spectra one line at a time.
constexpr int kRays = 24, kVoices = 16, kStep = 32;
constexpr int kPeriod = 8192, kRow = kPeriod + 5, kLevels = 11;

double ease(double x) {
    const double t = clamp(x, 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

struct Sun {
    Fft fft;
    Buffer<double> waves;
    void build() {
        waves.resize(2 * kRow * kLevels);
        fft.prepare(kPeriod);
        int count = 1;
        for (int level = 0; level < kLevels; ++level) {
            for (int kind = 0; kind < 2; ++kind) {
                fft.clear();
                for (int h = 1; h <= count; ++h) {
                    if (kind == 1 && h % 2 == 0) continue;
                    const double a = kind == 0 ? .64 / h : .81 * (h % 4 == 1 ? 1 : -1) / (h * h);
                    fft.set(h, 0.0, -a * .5 * kPeriod);
                }
                fft.inverse();
                const int start = (level + kind * kLevels) * kRow;
                for (int n = 0; n < kRow; ++n)
                    waves[start + n] = fft.sample((n + kPeriod - 2) % kPeriod);
            }
            count *= 2;
        }
    }
    double at(int row, double phase) const {
        const double x = kPeriod * (phase - floor(phase));
        const int n = min(kPeriod - 1, floorToInt(x));
        const double f = x - n;
        const int i = row + n;
        // Newton interpolation through six neighbours, nearest first.
        // The longer stencil matters on a saw with hundreds of harmonics.
        const double a = waves[i], b = waves[i + 1], c = waves[i + 2];
        const double d = waves[i + 3], e = waves[i + 4], h = waves[i + 5];
        const double q = d - c;
        const double r = .5 * (b - c + q);
        const double s = (e - b - 3.0 * q) / 6.0;
        const double t = (a - 4.0 * (b + d) + 6.0 * c + e) / 24.0;
        const double u = (h - a + 5.0 * (b - e) + 10.0 * q) / 120.0;
        return c + f * (q + (f - 1.0) * (r + (f + 1.0) * (s + (f - 2.0) * (t + (f + 2.0) * u))));
    }
    double mix(int row, double amount, double phase) const {
        return lerp(at(row - kRow, phase), at(row, phase), amount);
    }
};

struct Ramp {
    double at = 0.0, inc = 0.0;
    void aim(double value, bool now) {
        if (now) at = value;
        inc = (value - at) / kStep;
    }
    double next() {
        at += inc;
        return at;
    }
};

struct Osc {
    double phase = 0.0, level = 0.0;
    Ramp step, width, sub, saw, pulse, triangle, sine, hiss;
    Random noise;
    void start(double initial, int seed) {
        phase = .5 * initial;
        noise.seed(seed);
    }
    void set(double hz, double sr, int kind, double gain, double duty, double bottom, bool now) {
        const double speed = min(.96, hz / sr);
        step.aim(.5 * speed, now);
        width.aim(duty, now);
        // A new table starts to sound only once all its harmonics fit.
        level = clamp(log2(.47 / speed), 0.0, 11.0);
        const double a = gain * ease((.48 - hz / sr) * 16.0);
        sine.aim(kind == 0 ? a * .82 : 0.0, now);
        triangle.aim(kind == 1 ? a : 0.0, now);
        saw.aim(kind == 2 ? a : 0.0, now);
        pulse.aim(kind == 3 ? a * .58 : 0.0, now);
        hiss.aim(kind == 4 ? gain * .68 : 0.0, now);
        sub.aim(bottom * .86 * ease((.96 - hz / sr) * 8.0), now);
    }
    double next(const Sun& bank) {
        const double ph = phase * 2.0;
        const double a = saw.next(), b = pulse.next(), c = triangle.next(), d = sine.next();
        const double w = width.next();
        const int octave = clamp(floorToInt(level), 1, kLevels - 1);
        const int row = octave * kRow;
        const double f = ease(level - octave);
        double y = 0.0;
        if (abs(a) + abs(b) > 1.e-10) y = (a + b) * bank.mix(row, f, ph);
        if (abs(b) > 1.e-10) y -= b * bank.mix(row, f, ph - w);
        if (abs(c) > 1.e-10) y += c * bank.mix(row + kLevels * kRow, f, ph);
        if (abs(d) > 1.e-10) y += d * sin(twoPi * ph);
        const double bottom = sub.next();
        if (abs(bottom) > 1.e-10) y += bottom * sin(twoPi * phase);
        const double h = hiss.next();
        if (abs(h) > 1.e-10) y += h * noise.bipolar();
        phase += step.next();
        phase -= floor(phase);
        return y;
    }
};
