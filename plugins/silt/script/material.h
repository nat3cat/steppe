// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

struct Material {
    Array<double, 12> scale;
    double hard = -1.0, symmetry = 0.0, grip = 0.0, hold = 0.0, sag = 0.0;
    double previous = -1.0;
    double priorD = -1.0, priorA = 0.0, priorH = 0.0, priorB = 0.0, factor = 1.0;
    double up = 0.0, down = 0.0;
    void prepare(double rate) { up = 1.0 - exp(-1.0 / (rate * .018)); }
    void tune(double firmness, double lean, double depth, double ms, double amount, double rate) {
        if (firmness != hard) {
            hard = firmness;
            for (int i = 0; i < 12; ++i) scale[i] = radius(i, hard);
        }
        symmetry = .63 * lean;
        grip = .95 * depth * (1.0 - abs(symmetry));
        sag = .73 * amount;
        if (ms != previous) {
            previous = ms;
            hold = exp(-1000.0 / (rate * ms));
            down = 1.0 - exp(-1000.0 / (rate * (58.0 + 2.8 * ms)));
        }
    }

    // First-harmonic gain of one clipped half-cycle at a reference
    // amplitude. Calibrate without tracking the level of the music.
    double harmonic(double u) const {
        if (u >= 1.0) return 1.0;
        return (2.0 / pi) * (asin(u) + u * sqrt(1.0 - u * u));
    }
    double recover(double drive, double amount) {
        if (amount <= 0.0) return 1.0;
        if (priorD == drive && priorA == amount && priorH == hard && priorB == symmetry)
            return factor;
        priorD = drive;
        priorA = amount;
        priorH = hard;
        priorB = symmetry;
        double sum = 0.0;
        for (int j = 0; j < 12; ++j) {
            const double relative = scale[j] / (.25 * drive);
            sum += harmonic(relative * (1.0 - symmetry)) + harmonic(relative * (1.0 + symmetry));
        }
        factor = pow(clamp(24.0 / sum, 1.0, 15.848932), amount);
        return factor;
    }
};

struct Reservoir {
    double temperature = 0.0;
    void charge(double a, double b, const Material& block) {
        const double peak = max(abs(a), abs(b));
        const double target = peak * peak / (.85 + peak * peak);
        const double k = target > temperature ? block.up : block.down;
        temperature += k * (target - temperature);
    }
};

struct Shelves {
    double bottom = 1.0, top = 1.0, forward = .5, back = .5;
    double lastHz = -1.0, lastTone = -99.0;
    void tune(double emphasis, double corner, double rate) {
        if (corner == lastHz && emphasis == lastTone) return;
        lastHz = corner;
        lastTone = emphasis;
        top = dbToGain(.5 * emphasis);
        bottom = 1.0 / top;
        const double k = tan(pi * min(.42, corner / rate));
        forward = k / (1.0 + k);
        const double reverse = k * bottom / top;
        back = reverse / (1.0 + reverse);
    }
};

// A bilinear pole and zero exchange places on the way out. Only the
// nonlinear residual has to go through the reciprocal shelf.
struct Shelf {
    double state = 0.0;
    double feed(double x, double k, double lo, double hi) {
        const double d = k * (x - state);
        const double low = state + d;
        state = low + d;
        return hi * x + (lo - hi) * low;
    }
};

struct Slab {
    Oversampler os;
    Deposit map;
    Array<Spring, 12> layer;
    Shelf emphasis, restore;
    double dc = 0.0, dcRate = 0.0;

    void prepare(int factor, double rate) {
        os.prepare(factor, Oversampler::Phase::Linear);
        dcRate = 1.0 - exp(-twoPi * 5.0 / rate);
    }
    void load(double x, double drive, const Shelves& tone) {
        const double field = emphasis.feed(x, tone.forward, tone.bottom, tone.top) * drive;
        os.up(field);
    }
    void push(int k, double x, double compliance, const Material& block) {
        double loss = 0.0;
        for (int j = 0; j < 12; ++j) {
            const double limit = block.scale[j] * compliance;
            loss += layer[j].bend(map, x, limit * (1.0 - block.symmetry),
                                  limit * (1.0 + block.symmetry), limit * block.grip, block.hold);
        }
        os.set(k, map.step(loss));
    }
    double discharge(double dry, double inverse, double makeup, double remove,
                     const Shelves& tone) {
        const double loss = restore.feed(os.down() * inverse, tone.back, tone.top, tone.bottom);
        const double wet = dry + loss;
        dc += dcRate * (wet - dc);
        return (wet - dc * remove) * makeup - dry;
    }
};
