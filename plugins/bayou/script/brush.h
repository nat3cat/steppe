// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// A rotating contact crosses the taps of a reactive line and comes
// back over them in reverse order. Each tap is two first-order
// allpasses. The low-frequency delay of a section is 64 microseconds.
struct Rail {
    Array<double, 36> state;
    Array<double, 19> tap;
    double loss = 0.;
    void prepare(double sr) {
        const double n = sr * .000032;
        loss = (n - 1.) / (n + 1.);
    }
    void send(double x) {
        tap[0] = x;
        for (int j = 0; j < 18; ++j) {
            const double a = state[2 * j] - loss * x;
            state[2 * j] = x + loss * a;
            const double b = state[2 * j + 1] - loss * a;
            state[2 * j + 1] = a + loss * b;
            x = b;
            tap[j + 1] = x;
        }
    }
    double collect(double centre) const {
        // The brush spans three contacts. Its weights are positive,
        // sum to one and have a continuous slope over a tap boundary.
        const int i = clamp(roundToInt(centre), 1, 17);
        const double f = centre - i;
        return .5 * (.5 - f) * (.5 - f) * tap[i - 1] + (.75 - f * f) * tap[i] +
               .5 * (.5 + f) * (.5 + f) * tap[i + 1];
    }
};

struct Scanner {
    Rail l, r;
    double dt = 0., smooth = 0., phase = 0., span = 0., wet = 0., a = 0., b = 0., left = 0.,
           right = 0.;
    bool active = false;
    void prepare(double sr) {
        dt = 1. / sr;
        smooth = 1. - exp(-1. / (.009 * sr));
        l.prepare(sr);
        r.prepare(sr);
    }
    double position(double u) const {
        const double f = sin(twoPi * u);
        return 9. + span * f * (1.22 - .22 * f * f);
    }
    void scan(double one, double two, int mode, double hz, double spread) {
        l.send(one);
        r.send(two);
        const int strength = mode == 0 ? 0 : 1 + (mode - 1) % 3;
        const double size = strength == 1 ? 2.35 : strength == 2 ? 4.75 : 7.85;
        const double mix = mode == 0 ? 0. : mode <= 3 ? 1. : .53;
        wet += (active ? smooth : 1.) * (mix - wet);
        if (wet < 1.e-10) wet = 0.;
        span += (active ? smooth : 1.) * (size - span);
        active = true;
        a = position(phase - .125 * spread);
        b = position(phase + .125 * spread);
        left = lerp(one, l.collect(a), wet);
        right = lerp(two, r.collect(b), wet);
        phase += hz * dt;
        if (phase >= 1.) phase -= 1.;
    }
};
