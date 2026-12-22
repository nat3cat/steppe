// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// Colours between colours. Included in a script's namespace.

// From colour a to b, t of the way. Both are 0xRRGGBB: a name such as
// Theme::raised is not a colour yet.
int blend(int a, int b, double t) {
    const double u = clamp(t, 0.0, 1.0);
    const int red = roundToInt(((a >> 16) & 255) * (1.0 - u) + ((b >> 16) & 255) * u);
    const int green = roundToInt(((a >> 8) & 255) * (1.0 - u) + ((b >> 8) & 255) * u);
    const int blue = roundToInt((a & 255) * (1.0 - u) + (b & 255) * u);
    return (red << 16) | (green << 8) | blue;
}
