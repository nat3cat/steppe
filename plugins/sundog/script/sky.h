// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Four modulated taps take both signs of each stereo input. The short
// paths make an ensemble. A second set of lines sends their reflections
// round a lossless junction with a specified loss per second.
struct Sky {
    Array<DelayLine, 4> direct, late;
    Array<double, 4> phase, step, length, feedback, low;
    double sr = 0.0, a = 0.0, left = 0.0, right = 0.0;
    void prepare(double rate) {
        sr = rate;
        a = 1.0 - exp(-twoPi * 7600.0 / sr);
        const Array<double, 4> seconds = {.04633, .05759, .07241, .08563};
        const Array<double, 4> spin = {.237, .361, .537, .194};
        for (int i = 0; i < 4; ++i) {
            phase[i] = .07 + i * .23;
            step[i] = spin[i] / sr;
            length[i] = round(sr * seconds[i]);
            direct[i].prepare(ceilToInt(.034 * sr));
            late[i].prepare(ceilToInt(length[i]) + 6);
        }
    }
    void decay(double seconds) {
        for (int i = 0; i < 4; ++i) feedback[i] = exp(-6.90775528 * length[i] / (sr * seconds));
    }
    void next(double l, double r, double ensemble, double space) {
        direct[0].push(l);
        direct[1].push(r);
        direct[2].push(.71 * (l + r));
        direct[3].push(.71 * (l - r));
        Array<double, 4> x;
        double twice = 0.0;
        for (int i = 0; i < 4; ++i) {
            const double wave = sin(twoPi * phase[i]);
            phase[i] += step[i];
            if (phase[i] >= 1.0) phase[i] -= 1.0;
            x[i] = direct[i].read(sr * (.0096 + .0064 * i + .0023 * wave));
            const double y = late[i].read(length[i] - 1.0 - .00049 * sr * (wave + 1.0));
            low[i] += a * (y - low[i]);
            twice += .5 * low[i];
        }
        for (int i = 0; i < 4; ++i) late[i].push((low[i] - twice) * feedback[i] + x[i]);
        const double dry = 1.0 - .31 * ensemble - .15 * space;
        left = l * dry + ensemble * (.52 * x[1] + .38 * x[2] + .30 * x[3]) +
               space * .46 * (low[0] - low[2] + low[1]);
        right = r * dry + ensemble * (.52 * x[0] + .38 * x[2] - .30 * x[3]) +
                space * .46 * (low[1] - low[3] - low[0]);
    }
};
