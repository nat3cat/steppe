// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// The plate can swing freely and twist about the cord. These are
// rigid motions, far below the flexural modes. Evolve them exactly
// over each short interval of constant pull.
struct Hinge {
    double c = 0.0, s = 0.0, position = 0.0, speed = 0.0;

    void set(double step, double hz, double loss, double impulse) {
        const double attenuation = exp(-step * loss);
        c = attenuation * cos(twoPi * hz * step);
        s = attenuation * sin(twoPi * hz * step);
        position = 0.0;
        speed = impulse;
    }

    double step(double rest) {
        const double start = position - rest;
        position = rest + c * start + s * speed;
        speed = c * speed - s * start;
        return position;
    }
};
