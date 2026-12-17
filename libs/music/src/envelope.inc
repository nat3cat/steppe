// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The ADSR as the exported instrument runs it, in seconds since the strike
// with the release time `gate` (negative until the key is released). The
// score renderer runs the same function with no release for the attack,
// decay and the level held at the release, and computes the release ramp
// in frames because it knows the release frame in advance.
double envelope(double t, double gate, double a, double d, double sustain, double r) {
    const double held = gate < 0.0 ? t : gate;
    double y = sustain;
    if (held < a) y = held / a;
    else if (held < a + d) y = 1.0 - (1.0 - sustain) * ((held - a) / d);
    if (gate < 0.0) return y;
    return r > 0.0 ? y * max(0.0, 1.0 - (t - gate) / r) : 0.0;
}
