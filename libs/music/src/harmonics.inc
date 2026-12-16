// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio

// This function runs in the score renderer and the exported instrument.
// The frequency step is signed, in cycles per sample.
double harmonics(double phase, double step, const Array<double, 128>& weights, int count) {
    const double f = abs(step);
    const double c = cos(phase);
    const double s = sin(phase);
    double u = s;
    double v = c;
    double y = 0.0;
    for (int i = 0; i < 64; ++i) {
        if (i >= count) break;
        const double at = (i + 1) * f;
        if (at >= 0.49) break;
        const double amplitude = weights[2 * i] * u + weights[2 * i + 1] * v;
        y += amplitude * min(1.0, (0.49 - at) * 25.0);
        // Rotate by one fundamental to get the next harmonic.
        const double next = u * c + v * s;
        v = v * c - u * s;
        u = next;
    }
    return y;
}
