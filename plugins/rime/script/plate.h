// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Light reflected from fine turning marks is concentrated in a few
// directions. Change the tone at the bell, where the slope reverses.
struct Face {
    int material = 0;
    int shadow = 0, patina = 0, sun = 0;

    void select(int body) {
        material = body;
        shadow = body == 0 ? 0x2c1b1b : (body == 1 ? 0x190f1d : (body == 2 ? 0x17151f : 0x172436));
        patina = body == 0 ? 0x954625 : (body == 1 ? 0x6f4034 : (body == 2 ? 0x443137 : 0x8299b6));
        sun = body == 0 ? 0xf4c275 : (body == 1 ? 0xe5a256 : (body == 2 ? 0x845a4c : 0xecffff));
    }

    void brushed(Canvas& g, double radius, double turn, double shine) {
        const int steps = radius > 87.0 ? 204 : 94;
        const double jump = twoPi / steps;
        for (int i = 0; i < steps; ++i) {
            const double a = jump * i;
            const double f = a + turn;
            const double flake = 0.09 * grainAt(i + 751);
            const double light = 0.33 + 0.32 * cos(4.0 * f) + 0.17 * sin(2.0 * f - 0.45) +
                                 0.076 * cos(7.0 * f + 0.5) + flake;
            const double value = shine * (light + 0.23 * sq(sq(sq(cos(f - 0.23)))));
            const int colour = value < 0.5 ? blend(shadow, patina, 2.0 * value)
                                           : blend(patina, sun, 2.0 * value - 1.0);
            g.fillStyle(colour);
            g.beginPath();
            g.moveTo(0, 0);
            g.arc(0, 0, radius, a, a + 1.33 * jump);
            g.closePath();
            g.fill();
        }
        g.radialGradient(0, 0, 0.28 * radius, radius, shadow, patina);
        g.globalAlpha(0.27);
        g.fillCircle(0, 0, radius);
        g.globalAlpha(1);
    }

    void lathing(Canvas& g, double r, int lines) {
        for (int i = 0; i < lines; ++i) {
            const double radius = (0.193 + 0.798 * i / lines) * r;
            const double depth = grainAt(i + 102);
            g.setStroke(i % 3 == 1 ? sun : shadow, 0.33 + 1.2 * depth * depth);
            g.globalAlpha(0.11 + 0.36 * grainAt(43 + i));
            g.strokeCircle(0, 0, radius);
        }
        g.globalAlpha(1);
    }

    void hammer(Canvas& g, int total, double length) {
        for (int i = 0; i < total; ++i) {
            const double a = grainAt(i + 5100) * twoPi;
            const double r = sqrt(0.043 + 0.903 * grainAt(i + 271)) * length;
            const double x = r * cos(a), y = r * sin(a);
            const double size =
                (material == 0 ? 0.0041 : 0.0081) * length * (0.71 + 2.51 * grainAt(i + 7716));
            const bool lit = sin(a * 2 + 0.2) > 0;
            g.linearGradient(x - size, y - size, x + size, y + size, lit ? sun : shadow,
                             lit ? shadow : sun);
            g.globalAlpha(0.081 + 0.34 * grainAt(i + 1878));
            g.fillEllipse(x, y, 1.27 * size, size);
        }
        g.globalAlpha(1.0);
    }

    void bell(Canvas& g, double radius) {
        const double hub = material == 0 ? 0.227 * radius : 0.303 * radius;
        g.radialGradient(0.0, 0.0, hub * 0.818, hub * 1.33, shadow, patina);
        g.globalAlpha(0.46);
        g.fillCircle(0.0, 0.0, hub * 1.33);
        g.globalAlpha(1.0);
        brushed(g, hub, 0.46, 1.12);
        g.radialGradient(-0.34 * hub, -0.42 * hub, 2, 1.29 * hub, sun, shadow);
        g.globalAlpha(material == 0 ? 0.43 : 0.68);
        g.fillCircle(0, 0, hub);
        g.globalAlpha(1.0);
        g.setStroke(shadow, 1.47);
        g.strokeCircle(0, 0, hub);
        g.setStroke(sun, 0.91);
        g.strokeArc(0, 0, hub + 1.1, 0.93 * pi, 1.64 * pi);
        if (material == 0) {
            for (int i = 1; i < 9; ++i) {
                g.globalAlpha(0.22);
                g.strokeCircle(0, 0, hub * i / 9.0);
            }
            g.globalAlpha(1.0);
            g.fillStyle(0x10131c);
            g.fillCircle(0, 0, 8);
            g.setStroke(0xefca8e, 0.8);
            g.strokeArc(0, 0, 8.2, 0.0, pi);
            screw(g, 0.0, 0.0, 4.3, 54, 0.91, 1.3);
        }
    }

    void drum(Canvas& g, double radius) {
        g.radialGradient(-37, -59, 38, radius * 1.31, sun, patina);
        g.fillCircle(0, 0, radius);
        g.radialGradient(0, 0, radius * 0.68, radius, sun, shadow);
        g.globalAlpha(0.43);
        g.fillCircle(0, 0, radius);
        for (int i = 0; i < 630; ++i) {
            const double r = radius * 0.962 * sqrt(grainAt(1960 + i)), a = i * 2.39996;
            g.fillStyle(i % 2 == 0 ? shadow : sun);
            g.globalAlpha(grainAt(i) * 0.12);
            g.fillEllipse(r * cos(a), r * sin(a), 2.1 + grainAt(i + 229) * 3.0,
                          1.06 + grainAt(i + 847) * 2.2);
        }
        g.globalAlpha(1);
        g.setStroke(0x4a3d42, 3.3);
        g.strokeCircle(0, 0, radius - 7.8);
        g.setStroke(0xcedee6, 1.1);
        g.strokeCircle(0, 0, radius - 6.5);
        for (int i = 0; i < 10; ++i) {
            const double a = twoPi * i / 10.0;
            const double x = (radius - 1.6) * cos(a), y = (radius - 1.6) * sin(a);
            g.fillStyle(0x1c242c);
            g.fillCircle(x, y, 6.0);
            screw(g, x, y, 4.51, i, 0.7, 1.1);
        }
    }

    void body(Canvas& g) {
        const double r = 178.0;
        g.radialGradient(0, 4, r - 1, r + 15, 0x000107, 0x0d1521);
        g.fillCircle(0, 4, r + 15);
        g.linearGradient(-110, -146, 38, 159, sun, shadow);
        g.fillCircle(0, 0, r + 1.8);
        if (material == 2)
            drum(g, r);
        else {
            brushed(g, r, 0.963, material == 1 ? 0.69 : 1.08);
            lathing(g, r, material == 1 ? 43 : 123);
            if (material < 2) {
                hammer(g, material == 1 ? 1050 : 317, r);
                bell(g, r);
            } else {
                g.fillStyle(0x03070e);
                g.fillCircle(0, 0, r - 32);
                g.radialGradient(0, 0, 0, r - 32, 0x263b53, 0x080f19);
                g.fillCircle(0, 0, r - 34);
                g.setStroke(sun, 1.5);
                g.strokeArc(0, 0, r - 31.8, 0, pi);
                g.strokeArc(0, 0, r - 3.5, pi, 1.82 * pi);
                for (int i = 0; i < 183; ++i) {
                    const double a = twoPi * i / 183;
                    g.setStroke(shadow, 0.92);
                    g.strokeLine(150 * cos(a), 150 * sin(a), 174 * cos(a + .023),
                                 174 * sin(a + .023));
                }
            }
        }
    }
};

// A Chladni figure. Trace sign changes in a superposition of two
// standing waves, then scatter grains on either side of each node.
// The mode and relative amplitudes come from the sounding surface.
struct Frost {
    double level = 0.0, phase = 0.0, imbalance = 0.0, swirl = 0.0;
    int order = 4, radial = 3;
    void dots(Canvas& g, int index, double x, double y, double strength, int colour) {
        const double s = grainAt(index + 92318);
        const double h = grainAt(index) - 0.5;
        const double v = grainAt(index + 13) - 0.5;
        g.fillStyle(colour);
        g.globalAlpha(strength * (0.49 + 0.51 * s));
        g.fillCircle(x + h * 1.86, y + v * 1.86, 0.59 + 0.54 * s);
        g.globalAlpha(strength * (0.19 + 0.74 * s));
        g.fillCircle(x + v * 6.63, y + h * 6.63, 0.68);
        if (s > 0.42) {
            g.globalAlpha(strength * 0.67);
            g.fillCircle(x - h * 13.91, y - v * 13.91, 0.53);
        }
    }

    void draw(Canvas& g, int material) {
        const int ink = material == 2 ? 0xffe6ba : 0xebfdff;
        const double strength = material == 3 ? 0.89 : 0.59 + 0.391 * level;
        Array<double, 74> last, sine, other;
        const double jump = twoPi / 308.0;
        const double extent = material == 3 ? 0.801 : (material == 2 ? 0.919 : 0.976);
        for (int j = 0; j < 74; ++j) {
            const double z = extent * j * radial * pi / 73.0;
            sine[j] = sin(z + phase);
            other[j] = sin(z * 0.61 - 0.295 * phase);
        }
        for (int i = 0; i <= 308; ++i) {
            const double angle = jump * i;
            const double x = cos(angle), y = sin(angle);
            const double u = cos(order * angle + swirl);
            const double v =
                (0.584 + imbalance * 0.392) * cos((order + 2) * angle - 1.7 * swirl + 0.96);
            double old = 0.0;
            for (int j = 1; j < 74; ++j) {
                const double e = u * sine[j] + v * other[j];
                const int seed = 5 + 717 * i + j;
                if (i > 0 && j > 3) {
                    if (e * old <= 0.0) {
                        const double r =
                            extent * 178.0 * (j - abs(e) / (abs(old) + abs(e) + 1.e-9)) / 73.0;
                        dots(g, seed, r * x, r * y, strength, ink);
                    }
                    if (e * last[j] < 0.0) {
                        const double r = extent * 178.0 * j / 73.0;
                        const double a = angle - jump * abs(e) / (abs(e) + abs(last[j]) + 1.e-9);
                        dots(g, seed + 23822, r * cos(a), r * sin(a), strength, ink);
                    }
                }
                last[j] = e;
                old = e;
            }
        }
        g.globalAlpha(1.0);
    }
};
