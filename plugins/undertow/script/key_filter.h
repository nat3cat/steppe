// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

struct KeySettings {
    double hp = 0.0, lp = 0.0, bass = 1.0, air = 1.0;
    bool high = false, low = false;
    void read(double rate, double lo, double hi, double tone) {
        hp = warp(lo, rate);
        lp = warp(hi, rate);
        air = dbToGain(0.5 * tone);
        bass = 1.0 / air;
        high = lo > 20.0;
        low = hi < 22000.0;
    }

    double response(double rate, double f) const {
        const double w = warp(f, rate);
        const double u = w / warp(1500.0, rate);
        double power = (bass * bass + air * air * u * u) / (1.0 + u * u);
        if (high) {
            const double d = hp / w;
            power /= 1.0 + d * d * d * d;
        }
        if (low) {
            const double d = w / lp;
            power /= 1.0 + d * d * d * d;
        }
        return 10.0 * log10(power);
    }
};

struct Colour {
    Integrators bass, air;
    double tilt = 0.0;
    double filter(double x, const Corner& hp, const Corner& lp, const KeySettings& k,
                  double pivot) {
        const double y = air.pass(bass.pass(x, hp, true), lp, false);
        const double step = (y - tilt) * pivot;
        const double low = tilt + step;
        tilt += 2.0 * step;
        return k.air * y + (k.bass - k.air) * low;
    }
};

struct KeyFilter {
    KeySettings want, now;
    Corner hp, lp;
    double pivot = 0.0, high = 0.0, low = 0.0, slew = 0.0, step = 0.0;
    Colour left, right;

    void prepare(double rate) {
        const double g = warp(1500.0, rate);
        pivot = g / (1.0 + g);
        slew = 1.0 - exp(-8.0 / (0.005 * rate));
        step = 8.0 / (0.004 * rate);
    }
    double next(double from, double to, double amount) const {
        return abs(to - from) < 1e-9 ? to : from + (to - from) * amount;
    }
    void tune(bool first) {
        const double a = first ? 1.0 : slew;
        high = fade(high, want.high, first ? 1.0 : step);
        low = fade(low, want.low, first ? 1.0 : step);
        now.hp = next(now.hp, want.hp, a);
        now.lp = next(now.lp, want.lp, a);
        now.bass = next(now.bass, want.bass, a);
        now.air = next(now.air, want.air, a);
        hp.set(now.hp, high);
        lp.set(now.lp, low);
    }
};
