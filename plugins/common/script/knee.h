// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// A soft ceiling. Included in a script's namespace.

// x as it is up to +-from; beyond that it bends smoothly and never passes
// +-(from + reach).
double knee(double x, double from, double reach) {
    const double a = abs(x);
    if (a <= from) return x;
    return sign(x) * (from + reach * tanh((a - from) / reach));
}

// An instrument's last word: nothing changes up to +6 dBFS, and the rare
// pile-up beyond it bends smoothly towards +12 dBFS.
double ceiling(double x) { return knee(x, 2.0, 2.0); }
