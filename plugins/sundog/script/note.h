// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

struct Note {
    Halo halo;
    Osc sun;
    Filter left, right;
    Contour amp, contour;
    Ramp levelL, levelR, width;
    double lastL = 0.0, lastR = 0.0, flyL = 0.0, flyR = 0.0;
    double phase = 0.0, velocity = 0.0, lfo = 0.0;
    int divider = 0, cycle = 0, seed = 0;
    bool first = false;

    void stop() {
        flyL += lastL;
        flyR += lastR;
        lastL = 0.0;
        lastR = 0.0;
        amp.kill();
        contour.kill();
    }
    void start(int value, double scatter) {
        stop();
        seed = value;
        halo.begin(scatter, seed);
        sun.start(scatter * hashUnit(seed), seed + 3817);
        amp.gate(true);
        contour.gate(true);
        divider = 0;
        first = true;
        phase = 0.0;
        cycle = 0;
    }
    void motion(double speed, double sr, int kind) {
        const double t = phase;
        if (kind == 0)
            lfo = sin(twoPi * t);
        else if (kind == 1)
            lfo = 1.0 - 4.0 * abs(t - .5);
        else if (kind == 2)
            lfo = 1.0 - 2.0 * t;
        else if (kind == 3)
            lfo = t < .5 ? -1.0 : 1.0;
        else {
            lfo = hashUnit(seed + cycle);
            if (kind == 4) lfo = lerp(lfo, hashUnit(seed + cycle + 1), ease(t));
        }
        phase += speed * kStep / sr;
        if (phase >= 1.0) {
            phase -= floor(phase);
            cycle = (cycle + 1) % 65521;
        }
    }
    void advance(const Sun& bank) {
        double l = 0.0, r = 0.0;
        halo.next(l, r);
        const double sum = .5 * (l + r) + sun.next(bank);
        const double diff = width.next() * .5 * (l - r);
        const double volume = amp.next();
        contour.next();
        lastL = left.process(sum + diff) * volume * levelL.next();
        lastR = right.process(sum - diff) * volume * levelR.next();
        divider = (divider + 1) % kStep;
    }
};
