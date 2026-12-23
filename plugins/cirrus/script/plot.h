// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// One column of the frequency-dependent transfer matrix. Left/right and
// mid/side filters mixed in a chain do not commute. Follow two orthogonal
// test inputs in order instead of adding dB curves.

struct Column {
    Phasor left, right;
    void set(bool ms, bool second) {
        left.re = ms ? 0.7071067811865476 : second ? 0.0 : 1.0;
        right.re = ms ? (second ? -0.7071067811865476 : 0.7071067811865476) : second ? 1.0 : 0.0;
        left.im = 0.0;
        right.im = 0.0;
    }
    void apply(const Phasor& h, int channel) {
        if (channel == kStereo) {
            left.times(h.re, h.im);
            right.times(h.re, h.im);
        } else {
            Phasor delta;
            delta.re = projected(left.re, right.re, channel);
            delta.im = projected(left.im, right.im, channel);
            delta.times(h.re - 1.0, h.im);
            addProjection(left.re, right.re, channel, delta.re);
            addProjection(left.im, right.im, channel, delta.im);
        }
    }
    double db() const { return 10.0 * log10(max(1e-14, left.power() + right.power())); }
};

constexpr int kCurve = 936;

struct Plot {
    Array<Shape, kBands> filters;
    Array<int, kBands> positions;
    Array<double, 937> primary, secondary, node;
    int active = 0, highlight = -1;
    bool split = false, ms = false;

    void compute(double low, double high, double rate) {
        Column a, b;
        Phasor h;
        for (int i = 0; i <= kCurve; ++i) {
            const double w = xToHz(i, low, high, 0, kCurve) / rate;
            const double t = tan(min(0.4999999, w) * pi);
            a.set(ms, false);
            b.set(ms, true);
            for (int j = 0; j < active; ++j) {
                filters[j].response(h, t);
                a.apply(h, positions[j]);
                if (split) b.apply(h, positions[j]);
                if (highlight == j) node[i] = 10.0 * log10(max(1e-14, h.power()));
            }
            primary[i] = a.db();
            if (split) secondary[i] = b.db();
        }
    }
};
