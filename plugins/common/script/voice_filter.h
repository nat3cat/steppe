// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Interpolate exactly kStep frames between calls to aim().
constexpr int kStep = 32;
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

// A trapezoidal integrator pair. Interpolate its whole step between
// control points, so each intermediate step is also a contraction.
struct Filter {
    Ramp a, b, c, damping, low, mid, high, pass;
    double ic1 = 0.0, ic2 = 0.0;
    void set(double hz, double sr, double q, int mode, bool now) {
        if (now) {
            ic1 = 0.0;
            ic2 = 0.0;
        }
        const double g = tan(pi * clamp(hz / sr, .00005, .458));
        const double k = 1.58 - 1.465 * q;
        const double d = 1.0 / (1.0 + g * (g + k));
        a.aim(d, now);
        b.aim(g * d, now);
        c.aim(g * g * d, now);
        damping.aim(k, now);
        const double compensate = 1.0 - .44 * q * q;
        low.aim(mode == 0 ? compensate : 0.0, now);
        mid.aim(mode == 1 ? sqrt(k) : 0.0, now);
        high.aim(mode == 2 ? compensate : 0.0, now);
        pass.aim(mode == 3 ? 1.0 : 0.0, now);
    }
    double process(double x) {
        const double d = x - ic2;
        const double g = b.next();
        const double bp = a.next() * ic1 + g * d;
        const double lp = ic2 + g * ic1 + c.next() * d;
        const double hp = x - damping.next() * bp - lp;
        ic1 = 2.0 * bp - ic1;
        ic2 = 2.0 * lp - ic2;
        return pass.next() * x + low.next() * lp + mid.next() * bp + high.next() * hp;
    }
};
