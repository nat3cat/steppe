// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// The filter runs only in the sidechain. Keep its integrators moving even
// at the two open ends so a corner can come back without a burst.
struct Corner {
    double a = 0.0, b = 0.0, c = 0.0, wet = 0.0;
    void set(double g, double amount) {
        a = 1.0 / (1.0 + g * (1.4142135623730951 + g));
        b = g * a;
        c = g * b;
        wet = amount;
    }
};

struct Integrators {
    double s = 0.0, t = 0.0;
    double pass(double x, const Corner& f, bool high) {
        const double v = x - t;
        const double band = f.a * s + f.b * v;
        const double low = t + f.b * s + f.c * v;
        s = 2.0 * band - s;
        t = 2.0 * low - t;
        return x + f.wet * (high ? -low - 1.4142135623730951 * band : low - x);
    }
};

double warp(double hz, double rate) { return tan(pi * min(0.45, hz / rate)); }
