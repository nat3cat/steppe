// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The band-limiting step, run by the score renderer and by every exported
// instrument. Subtract it from a rising saw and add it to the rising edge
// of a pulse. A negative frequency runs backwards.
double edge(double p, double w) {
    if (p < w) {
        const double u = 1.0 - p / w;
        return -u * u;
    }
    if (p > 1.0 - w) {
        const double u = 1.0 + (p - 1.0) / w;
        return u * u;
    }
    return 0.0;
}
