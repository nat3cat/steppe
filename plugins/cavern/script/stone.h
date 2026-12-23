// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// A view through the cave mouth. The light is the handle, so each layer is
// projected around it and the water line follows it up and down.
constexpr int kAmber = 0xffc47e;
constexpr int kIce = 0x88e3d9;
constexpr int kParchment = 0xf0eee2;
constexpr int kAsh = 0xa3bac0;
constexpr int kShale = 0x344851;
constexpr int kAbyss = 0x071116;
constexpr double kViewWidth = 600.0;
constexpr double kViewHeight = 272.0;

double fleck(int n) {
    const double a = sin(n * 13.31479 + 8.26) * 3714.3753;
    return a - floor(a);
}

void shard(Canvas& g, double x, double y, double a, double b, double c, double d, int ink) {
    g.fillStyle(ink);
    g.beginPath();
    g.moveTo(x, y);
    g.lineTo(a, b);
    g.lineTo(c, d);
    g.closePath();
    g.fill();
}

void summits(Canvas& g, double x, double water, int layer, int ink) {
    g.fillStyle(ink);
    g.beginPath();
    g.moveTo(-5, water);
    for (int i = -16; i <= 16; ++i) {
        const double t = x + i * 11.0 + 9.0 * fleck(178 * layer + i);
        const double rough = fleck(i * 3 + 452 * layer);
        const double foot = max(0.0, abs(t - x) - 8.0 - 29.0 * layer);
        const double h = foot * (0.23 + 0.12 * sin(i * 0.9 + layer) + 0.14 * rough);
        g.lineTo(t, water - h - 1.0 - 3.8 * rough);
    }
    g.lineTo(kViewWidth + 5, water);
    g.closePath();
    g.fill();
}

void lake(Canvas& g, double x, double y, double wind, double glow) {
    const double reach = max(2.0, kViewHeight - y);
    g.linearGradient(0, y, 0, y + reach * 0.9, 0x74c4bf, 0x061622);
    g.fillRect(0, y, kViewWidth, reach + 2);
    g.globalAlpha(0.56);
    g.radialGradient(x, y - 9, 4, 124, 0xffe5a5, 0x0b3c51);
    g.fillRect(0, y, kViewWidth, reach + 2);
    g.globalAlpha(1);
    for (int i = 0; i < 128; ++i) {
        const double depth = fleck(i + 543);
        const double px = x + (fleck(i * 9) - 0.5) * 462.0;
        const double py = y + reach * depth * depth;
        const double length = (3.0 + 22.0 * depth) * (0.5 + fleck(i + 403));
        g.globalAlpha(0.23 + 0.22 * fleck(i * 13));
        g.setStroke(i % 3 == 0 ? 0xb1ece0 : 0x205766, 0.4 + depth * 1.15);
        g.strokeLine(px - length, py, px + length, py);
    }
    g.globalAlpha(1.0);
    for (int i = 0; i < 34; ++i) {
        const double t = i / 34.0;
        const double px = x + (fleck(i + 597) - 0.5) * (4.0 + 31.0 * t) * (1.0 + wind);
        const double py = y + t * t * reach;
        const double length = (0.3 + fleck(i + 23)) * (7.0 + 11.0 * t + glow * 9.0);
        g.globalAlpha((1.0 - t) * 0.94);
        g.setStroke(i % 3 == 2 ? 0xffae68 : 0xfff0b2, 0.9 + t * 1.5);
        g.strokeLine(px - length, py, px + length, py);
    }
    g.globalAlpha(1.0);
}

// Grazing light skims the surface in front of the reflected roof. It
// spreads with Motion and brightens as energy reaches the galleries.
void shallows(Canvas& g, double x, double water, double wind, double glow, bool endless) {
    const double reach = kViewHeight - water;
    if (reach < 28.0) return;
    const int light = endless ? 0x9fffe9 : 0xffca77;
    for (int i = 0; i < 83; ++i) {
        const double t = 0.12 + 0.88 * fleck(i * 27 + 93);
        const double side = 2.0 * fleck(399 - i * 11) - 1.0;
        const double px = x + side * (9.0 + t * (52.0 + 38.0 * wind));
        const double py = water + reach * t;
        const double length = (3.0 + fleck(i + 339) * 19.0) * (0.54 + t);
        const double k = 1.0 - abs(side);
        g.globalAlpha((0.12 + glow * 0.21) * (1.0 - 0.67 * t) * (0.45 + 0.55 * k));
        g.setStroke(blend(0x519aac, light, k * k), 0.5 + t * 1.05);
        g.strokeLine(px - length, py, px + length * 0.34, py);
    }
    g.globalAlpha(1.0);
}

struct Ribs {
    Array<double, 47> x, y;
    void ledge(Canvas& g, double centre, double floorY, int layer, int rock, int rim,
               double roughness, double lift) {
        const double reach = 98.0 + layer * (20.0 + 4.4 * layer);
        const double roof = (74.0 + layer * 18.2) * (1.0 + 0.41 * lift);
        const double foot = floorY + layer * (0.65 + layer * 0.82);
        const double lean = 0.095 * sin(layer * 2.73 - 0.89);
        for (int i = 0; i < 47; ++i) {
            const double a = (i / 46.0) * pi;
            const double n = fleck(218 * layer + i);
            const double fault =
                1.0 + roughness * (0.13 * (n - 0.5) + 0.08 * sin(6.0 * a + layer * 1.6) +
                                   0.06 * sin(13.0 * a + layer * 3.2));
            const double yy = sin(a);
            x[i] = centre + reach * (-cos(a) * fault + lean * yy);
            y[i] = foot - (roof + foot - floorY) * yy * fault;
        }

        // The roof is visible a second time below the water, compressed
        // by the angle of view and disturbed by short lateral waves.
        g.globalAlpha(0.61);
        g.linearGradient(centre, foot, centre, foot + roof, blend(rock, 0x4797a3, 0.13), kAbyss);
        g.beginPath();
        g.moveTo(-4, foot + roof * 2.0);
        g.lineTo(-4, foot);
        for (int i = 0; i < 47; ++i)
            g.lineTo(x[i] + 9.0 * sin(i * 2.8),
                     foot + (foot - y[i]) * (0.62 + 0.04 * sin(i * 2.0)));
        g.lineTo(kViewWidth + 4, foot);
        g.lineTo(kViewWidth + 4, foot + roof * 2.0);
        g.closePath();
        g.fill();
        g.globalAlpha(1.0);
        g.linearGradient(centre, floorY - roof, centre, foot, rock, blend(rock, rim, 0.30));
        g.beginPath();
        g.moveTo(-3, -5);
        g.lineTo(-3, foot);
        for (int i = 0; i < 47; ++i) g.lineTo(x[i], y[i]);
        g.lineTo(kViewWidth + 3, foot);
        g.lineTo(kViewWidth + 3, -5);
        g.closePath();
        g.fill();

        for (int i = 0; i < 46; ++i) {
            const double px = x[i], py = y[i], ax = x[i + 1], ay = y[i + 1];
            if (max(px, ax) < 0 || min(px, ax) > kViewWidth || max(py, ay) < -22) continue;
            const double n = fleck(layer * 413 + i);
            const double height = (13.0 + 43.0 * n) * (1.0 + 0.25 * roughness);
            const double edge = px + 0.16 * (px - centre) * n - lean * height;
            shard(g, px, py, ax, ay, edge, py - height, blend(rock, rim, 0.12 + n * 0.22));
            g.setStroke(blend(rock, rim, 0.41 + n * 0.47), 0.8);
            g.strokeLine(px, py, ax, ay);
            if (i > 4 && i < 42 && n > 0.58) {
                const double t = 0.3 + 0.48 * fleck(i + layer * 127);
                const double endX = lerp(px, ax, t);
                const double endY = lerp(py, ay, t) + (n - 0.58) * 0.92 * height;
                shard(g, px, py - 1, ax, ay - 1, endX, endY, blend(rock, rim, 0.19));
                shard(g, px, py - 1, lerp(px, ax, t), lerp(py, ay, t) - 9.0, endX, endY,
                      blend(rock, rim, 0.32));
            }
        }
        g.globalAlpha(0.4);
        g.setStroke(rock, 1.2);
        g.strokeLine(-2, foot + 1.0, x[0] + 12.0, foot + 1.0);
        g.strokeLine(x[46] - 19.0, foot + 1.0, kViewWidth + 2, foot + 1.0);
        g.globalAlpha(1.0);
    }

    void scene(Canvas& g, double cx, double cy, double scatter, double motion, double energy,
               bool endless) {
        g.save();
        g.clip(0, 0, kViewWidth, kViewHeight);
        const double water = cy + 26.0;
        g.radialGradient(cx, cy, 15, 127, endless ? 0xb2f8ff : 0xffcb82, 0x4fa4b3);
        g.fillRect(0, 0, kViewWidth, kViewHeight);
        g.globalAlpha(0.21);
        g.fillStyle(0xfff1b6);
        for (int i = 0; i < 9; ++i) {
            const double px = cx + 156.0 * (fleck(831 + i) - 0.5);
            const double py = cy - 46.0 * fleck(909 + i);
            g.fillEllipse(px, py, 12.0 + fleck(i) * 25.0, 0.6 + fleck(i) * 1.0);
        }
        g.globalAlpha(1.0);
        summits(g, cx, water, 0, 0xc67c5b);
        summits(g, cx, water, 1, 0x9c6358);
        summits(g, cx, water, 2, 0x574f54);
        lake(g, cx, water, motion, energy);
        const double detail = 1.20 - 0.57 * scatter;
        const double lift = (cy - 115.0) / 112.0;
        ledge(g, cx, water, 0, 0x456978, 0xffd3a8, detail, lift);
        ledge(g, cx, water, 1, 0x25566c, 0x9cbfba, detail, lift);
        ledge(g, cx, water, 2, 0x143e54, 0x4fa7a4, detail, lift);
        ledge(g, cx, water, 3, 0x0e2f44, 0x368c9d, detail, lift);
        ledge(g, cx, water, 4, 0x0a2537, 0x205774, detail, lift);
        ledge(g, cx, water, 5, 0x071724, 0x194458, detail, lift);
        ledge(g, cx, water, 6, 0x05101b, 0x132f41, detail, lift);
        shallows(g, cx, water, motion, energy, endless);

        for (int i = 0; i < 80; ++i) {
            const double t = fleck(941 + i * 7);
            const double u = fleck(563 + i * 3);
            const double px = cx + (t - 0.5) * 450.0;
            const double py = cy + 23.0 - 157.0 * u;
            g.globalAlpha((0.15 + 0.38 * energy) * (1.0 - abs(t - 0.5)));
            g.fillStyle(i % 3 == 0 ? kAmber : 0xa4eff1);
            g.fillCircle(px, py, 0.38 + 0.95 * fleck(i + 313));
        }
        for (int i = 0; i < 160; ++i) {
            const double px = fleck(494 + i) * kViewWidth;
            const double t = fleck(819 + i * 3);
            const double py = water + t * (kViewHeight - water);
            g.globalAlpha(0.09 + fleck(i + 1234) * 0.23);
            g.setStroke(i % 3 == 0 ? 0x6db7c5 : 0x081828, 0.55 + t * 0.42);
            g.strokeLine(px, py, px + 4.0 + (1 + t) * fleck(i - 748) * 16, py);
        }
        // Keep the scales legible wherever the sun sits.
        g.fillStyle(0x04111d);
        for (int i = 0; i < 72; ++i) {
            const double u = i / 72.0;
            g.globalAlpha(0.94 * (1.0 - u * u * u));
            g.fillRect(i, 0, 1, kViewHeight);
        }
        for (int i = 0; i < 42; ++i) {
            const double u = i / 42.0;
            g.globalAlpha(0.97 * (1.0 - u * u));
            g.fillRect(0, kViewHeight - (i + 1), kViewWidth, 1);
        }
        g.globalAlpha(1.0);
        g.restore();
    }
};
