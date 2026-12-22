// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// A straight line between two points. Included in a script's namespace.

// y0 up to m0, y1 from m1 on, and straight between them.
double ramp(double m, double m0, double y0, double m1, double y1) {
    if (m <= m0) return y0;
    if (m >= m1) return y1;
    return y0 + (y1 - y0) * (m - m0) / (m1 - m0);
}
