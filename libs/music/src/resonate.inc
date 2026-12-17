// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// One damped rotating mode, run by the score renderer and by every exported
// instrument. Its radius is the stored level; varying the angle retunes it
// without changing that level. The coefficients are cached on the mode and
// recomputed only when the clamped pitch or ring time changes, so a steady
// pitch costs no trigonometry per sample while a bend still moves every one.
struct Mode {
    double re = 0.0, im = 0.0;
    double hz = 0.0, ring = 0.0;
    double c = 0.0, s = 0.0, edge = 0.0, r = 0.0;
};

double resonate(Mode& m, double input, double frequency, double seconds60,
                double strike, bool first, double rate) {
    const double hz = clamp(frequency, 10.0, 0.49 * rate);
    const double ring = clamp(seconds60, 0.005, 60.0);
    if (first || hz != m.hz) {
        const double cycles = hz / rate;
        m.c = cos(twoPi * cycles);
        m.s = sin(twoPi * cycles);
        m.edge = clamp((0.49 - cycles) * 25.0, 0.0, 1.0);
        m.hz = hz;
    }
    if (first || ring != m.ring) {
        m.r = exp(-6.907755278982137 / (ring * rate));
        m.ring = ring;
    }
    if (first) {
        m.re = 0.0;
        m.im = -strike * m.edge;
    } else {
        const double x = m.re;
        m.re = m.r * (m.c * x - m.s * m.im);
        m.im = m.r * (m.s * x + m.c * m.im);
    }
    m.re += 2.0 * (1.0 - m.r) * m.edge * input;
    if (abs(m.re) < 1e-30) m.re = 0.0;
    if (abs(m.im) < 1e-30) m.im = 0.0;
    return m.re;
}
