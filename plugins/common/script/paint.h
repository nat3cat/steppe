// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// What the drawn instruments' editors are painted with. Included in a
// script's namespace.

// A fixed scatter, 0..1, for textures.
double grainAt(int i) {
    const double v = sin(i * 12.9898 + 78.233) * 43758.5453;
    return v - floor(v);
}

// Soft light: stacked faint discs, so it fades out with no edge.
void glow(Canvas& g, double x, double y, double radius, int colour, double strength, int steps) {
    g.fillStyle(colour);
    for (int i = 0; i < steps; ++i) {
        const double t = 1.0 - static_cast<double>(i) / steps;
        g.globalAlpha(clamp(strength, 0.0, 1.0) / steps * 2.2);
        g.fillCircle(x, y, radius * t * t + 1.0);
    }
    g.globalAlpha(1.0);
}

// A thin rule of metal.
void hairline(Canvas& g, double x0, double x1, double y, int colour, double alpha) {
    g.fillStyle(colour);
    g.globalAlpha(alpha);
    g.fillRect(min(x0, x1), y - 0.35, abs(x1 - x0), 0.7);
    g.globalAlpha(1.0);
}

// A small slotted chrome screw, turned by its seed; `shade` is its shadow and
// `slot` the least width of its slot.
void screw(Canvas& g, double x, double y, double r, int seed, double shade, double slot) {
    g.fillStyle(0x000000);
    g.globalAlpha(shade);
    g.fillCircle(x + 0.5, y + 0.8, r + 0.6);
    g.globalAlpha(1.0);
    g.radialGradient(x - r * 0.35, y - r * 0.4, 0.2, r * 1.4, 0xfbfcfd, 0x7d838b);
    g.fillCircle(x, y, r);
    g.setStroke(0x4d5359, 0.6);
    g.stroke();
    const double a = grainAt(seed) * pi;
    g.setStroke(0x3a3f45, max(slot, r * 0.28));
    g.lineCap(LineCap::Butt);
    g.strokeLine(x - cos(a) * r * 0.75, y - sin(a) * r * 0.75, x + cos(a) * r * 0.75,
                 y + sin(a) * r * 0.75);
}
