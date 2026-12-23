// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// The instrument drawing and the playing surface use the same seat,
// radii and overlap order. Index 7, a stick laid across the first snare,
// has a rectangular hit area in its own tilted coordinates.
struct Stage {
    Array<double, 19> x = {339, 242, 102, 468, 429, 326, 211, 242, 289, 88,
                           514, 579, 165, 508, 401, 601, 71,  247, 307};
    Array<double, 19> y = {222, 306, 312, 296, 186, 151, 183, 306, 223, 209,
                           151, 235, 97,  78,  72,  79,  84,  61,  56};
    Array<double, 19> radius = {97, 73, 60, 78, 65, 59, 54, 70, 26, 66,
                                77, 68, 76, 75, 57, 49, 51, 42, 31};
    Array<double, 19> depth = {0.48, 0.88, 0.89, 0.89, 0.85, 0.83, 0.83, 0.88, 1.0, 0.86,
                               0.79, 0.84, 0.78, 0.74, 0.77, 0.77, 0.81, 0.79, 0.79};
    Array<int, 19> order = {0, 3, 4, 5, 6, 2, 1, 7, 8, 16, 13, 15, 12, 14, 17, 18, 11, 9, 10};
    Array<int, 19> note = {36, 38, 40, 41, 45, 47, 50, 37, 56, 42,
                           51, 59, 49, 57, 32, 52, 33, 55, 34};

    int hit(double u, double v) const {
        for (int z = 18; z >= 0; --z) {
            const int i = order[z];
            const double a = u - x[i], b = v - y[i];
            if (i == 7) {
                if (abs(a * 0.929 + b * 0.371) <= 69.0 && abs(b * 0.929 - a * 0.371 - 23.5) < 8.1)
                    return i;
            } else if (i == 8) {
                if (abs(a * 0.952 + b * 0.305) <= 18.0 && abs(b * 0.952 - a * 0.305 - 2.0) < 25.0)
                    return i;
            } else if (i == 0 && b >= -116 && b <= 145 && abs(a - 0.084 * b) < 26)
                return i;
            else if (square(a) + square(b / depth[i]) <= square(radius[i]))
                return i;
        }
        return -1;
    }

    int playing(int i, double u, double v, bool shift, bool alt) const {
        const double a = (u - x[i]) / radius[i];
        const double b = (v - y[i]) / (depth[i] * radius[i]);
        const double d = square(a) + square(b);
        if (i == 0) return a < 0.0 || shift ? 35 : 36;
        if (i == 1 || i == 2) {
            if (alt) return i == 1 ? 27 : 29;
            if (shift) return i == 1 ? 25 : 28;
            if (d > 0.74) return 18 + i;
        }
        if (i == 9) {
            if (alt) return shift ? 24 : 44;
            if (shift) return 26;
            if (d < 0.067) return 54;
            if (d > 0.65) return 46;
        }
        if (i >= 10 && alt) return i <= 11 ? 21 : ((i == 15 || i == 16) ? 23 : 22);
        if (i == 10 || i == 11) {
            if (shift || d < 0.12) return i == 10 ? 53 : 30;
            if (i == 11 && d > 0.69) return 31;
        }
        return note[i];
    }

    double speed(int i, double v) const {
        const double fraction = (v - y[i]) / (depth[i] * radius[i]);
        return clamp(0.71 + 0.41 * fraction, 0.19, 1.0);
    }

    void cloth(Canvas& g) const {
        g.fillStyle(0x182B2B);
        g.fillRect(0, 0, 668, 391);
        g.radialGradient(291, 116, 0, 434, 0x445453, 0x1B3335);
        g.fillRoundRect(6, 6, 656, 379, 3);
        g.setStroke(0x81523F, 6.0);
        g.strokeRect(12, 12, 644, 367);
        g.setStroke(0xBF9462, 1.2);
        g.strokeRect(8, 8, 652, 375);
        g.strokeRect(16, 16, 636, 359);
        g.save();
        g.globalAlpha(0.64);
        for (int n = 0; n < 36; ++n) {
            const double u = 19 + 18 * n;
            g.fillStyle(0xDEAE75);
            diamond(g, u, 12, 6.8, 3.8);
            diamond(g, u, 379, 6.8, 3.8);
            g.fillStyle(0x733C30);
            diamond(g, u, 12, 1.9, 1.6);
            diamond(g, u, 379, 1.9, 1.6);
        }
        for (int n = 0; n < 20; ++n) {
            const double v = 24 + 18 * n;
            g.fillStyle(0xD9A471);
            diamond(g, 12, v, 3.8, 6.8);
            diamond(g, 656, v, 3.8, 6.8);
        }
        g.globalAlpha(0.23);
        g.setStroke(0xB69F74, 1.3);
        g.clip(19, 19, 630, 353);
        for (int n = -7; n < 13; ++n) {
            const double u = n * 64;
            g.strokeLine(u, 0, u + 391, 391);
            g.strokeLine(u + 391, 0, u, 391);
        }
        for (int j = 0; j < 6; ++j) {
            for (int i = 0; i < 11; ++i) {
                const double u = (i + 0.5) * 64;
                const double v = (j + 0.5) * 64;
                g.fillStyle(0xC8754E);
                diamond(g, u, v, 19, 19);
                g.fillStyle(0x143233);
                diamond(g, u, v, 12, 12);
                g.fillStyle(0xF0C77F);
                diamond(g, u, v, 6, 6);
            }
        }
        g.globalAlpha(0.13);
        g.setStroke(0xD3BD92, 0.72);
        for (int i = 0; i < 145; ++i) g.strokeLine(4.0, 3.4 + 2.71 * i, 666.0, 2.1 + 2.71 * i);
        g.restore();
    }

    void pole(Canvas& g, double a, double b, double c, double d) const {
        g.setStroke(0x122227, 5.1);
        g.strokeLine(a, b + 2, c, d + 2);
        g.setStroke(0x687875, 3.4);
        g.strokeLine(a, b, c, d);
        g.setStroke(0xCCC8B2, 1.05);
        g.strokeLine(a - 0.6, b - 0.55, c - 0.6, d - 0.55);
    }

    void stands(Canvas& g) const {
        g.save();
        g.lineCap(LineCap::Round);
        for (int i = 1; i < 19; ++i) {
            if (i == 7 || i == 8) continue;
            const double u = x[i], v = y[i];
            const double tilt = i % 2 == 0 ? 0.34 : -0.57;
            const double length = radius[i] * 1.19;
            for (int j = 0; j < 3; ++j) {
                const double a = tilt + j * twoPi / 3.0;
                const double tip = clamp(u + length * cos(a), 23.0, 645.0);
                const double toe = clamp(v + 16.0 + length * sin(a) * 0.81, 23.0, 367.0);
                pole(g, u, v + 16, tip, toe);
                g.setStroke(0x102122, 6.8);
                g.strokeLine(tip, toe, tip - 4.2 * cos(a), toe - 4.2 * sin(a));
            }
            pole(g, u, v + 16, 329 + 0.75 * (u - 329), v + 0.46 * (194 - v));
        }
        g.restore();
    }

    void selection(Canvas& g, double r, bool lit, bool hot, double pulse) const {
        if (!lit && !hot && pulse < 0.04) return;
        g.save();
        g.globalAlpha(min(1.0, (lit ? 0.8 : 0.0) + (hot ? 1.0 : 0.0) + pulse));
        g.setStroke(hot ? kPaper : (lit ? kFlame : kGold), hot ? 2.1 : 1.5 + 1.38 * pulse);
        g.strokeCircle(0, 0, r + 3.2);
        g.restore();
    }

    void head(Canvas& g, int i, double r, double pulse) const {
        const bool snare = i == 1 || i == 2;
        const double drop = snare ? 6.0 : 12.0;
        g.linearGradient(-r, 0, r, 0, snare ? 0x815732 : 0x40615E, 0x0C2327);
        g.fillCircle(0, drop, r);
        g.fillStyle(0x0F2021);
        g.fillCircle(0, 0.8, r + 1.2);
        g.linearGradient(-0.48 * r, -r, 0.23 * r, r, 0xFCF1D0, 0x57635D);
        g.fillCircle(0, 0, r - 0.5);
        g.fillStyle(0x34403B);
        g.fillCircle(0, 0, r - 3.3);
        g.linearGradient(-r, r, r, -r, 0xD3C4AA, 0x655B49);
        g.fillCircle(0, 0, r - 5);
        g.radialGradient(-r * 0.33, -r * 0.37, 0, r * 1.29, snare ? 0xFFF6DF : 0xE4D5AE,
                         snare ? 0xC4B595 : 0x978465);
        g.fillCircle(0, 0, r - 6);
        g.setStroke(0x756D57, 0.82);
        g.strokeCircle(0, 0, r - 6);
        g.setStroke(0xF5EAD4, 1.1);
        g.strokeArc(0, 0, r - 1.5, 0.17, 1.85);
        g.strokeArc(0, 0, r - 2.1, 2.85, 4.15);
        g.save();
        g.globalAlpha(0.18);
        g.setStroke(0x614F36, 0.76);
        g.strokeCircle(0, 0, r - 10);
        g.strokeCircle(0, 0, r - 12.4);
        for (int j = 0; j < 26; ++j) {
            const double a = 1.137 * j + 0.711 * i;
            const double distance = r * (0.1 + 0.29 * sin(1.79 * j + i));
            const double u = cos(a) * distance;
            const double v = sin(a) * distance;
            g.strokeLine(u, v, u + 3.0 + cos(a) * 4.71, v + 1.96 * sin(3.1 * a));
        }
        g.globalAlpha(0.46);
        stones(g, 0, -0.58 * r, 0.269, 0x4C4333);
        g.globalAlpha(0.2 * pulse);
        g.fillStyle(0xFFF1BB);
        g.fillCircle(0, 0, r - 7.0);
        g.restore();
        const int bolts = snare ? 10 : 8;
        for (int j = 0; j < bolts; ++j) {
            g.save();
            g.rotate((j + 0.5) * twoPi / bolts);
            g.fillStyle(0x1B2829);
            g.fillRoundRect(-4.45, r - 4.35, 8.9, 9.35, 2.68);
            g.linearGradient(-3.3, 0, 3.3, 0, 0xE0DABB, 0x7E8981);
            g.fillRoundRect(-3.38, r - 3.91, 6.76, 7.51, 1.39);
            screw(g, 0, r - 0.43, 1.78);
            g.restore();
        }
    }

    void bronze(Canvas& g, int i, double r, double pulse) const {
        const bool copper = i == 13 || i == 15 || i == 17;
        const bool pale = i == 9 || i == 11 || i == 14 || i == 18;
        const bool lip = i == 15 || i == 16;
        const int warm = copper ? 0xDA8952 : (pale ? 0xE1BE7E : 0xDAA354);
        const int deep = copper ? 0x703521 : (pale ? 0x785A35 : 0x714523);
        g.fillStyle(0x332316);
        g.fillCircle(0, i == 9 ? 4.7 : 1.75, r);
        g.radialGradient(0, 0, 1, r, deep, warm);
        g.fillCircle(0, 0, r);
        g.save();
        const double offset = 0.29 * sin(1.71 * i) + 0.41;
        // Short overlapping sectors follow the direction of the grooves.
        for (int j = 0; j < 56; ++j) {
            const double a = j * twoPi / 56.0;
            const double light = cos(2.0 * (a - offset));
            const double sparkle = pow(abs(cos(a + 0.58 - offset)), 36.0);
            g.globalAlpha(min(0.66, 0.31 * abs(light) + 0.32 * sparkle));
            g.fillStyle(light > 0.0 || sparkle > 0.39 ? 0xFFF0AC : 0x4A2C18);
            g.beginPath();
            g.moveTo(0, 0);
            g.arc(0, 0, r - 0.3, a, a + 0.125);
            g.closePath();
            g.fill();
        }
        for (int j = 0; j < 19; ++j) {
            const double radiusAt = r * (0.26 + 0.037 * j);
            g.globalAlpha(0.14 + 0.065 * sin(5.7 * j));
            g.setStroke(j % 3 == 0 ? 0xFFF3BB : 0x2C1B12, j % 4 == 0 ? 1.11 : 0.66);
            g.strokeCircle(0, 0, radiusAt);
        }
        for (int n = 0; n < 33; ++n) {
            const double a = n * 4.763 + 0.184 * i;
            const double d = r * (0.623 + 0.267 * sin(1.91 * n));
            const double u = d * cos(a), v = d * sin(a);
            g.globalAlpha(0.22);
            g.fillStyle(0x51280F);
            g.fillEllipse(u, v, r * 0.022, r * 0.016);
            g.globalAlpha(0.34);
            g.fillStyle(0xFFF2BD);
            g.fillEllipse(u + 0.68, v + 0.77, r * 0.018, r * 0.009);
        }
        g.globalAlpha(0.79);
        g.setStroke(0xFFEBB0, 1.2);
        g.strokeArc(0, 0, r - 0.73, 2.71, 5.71);
        g.setStroke(0x68411F, 0.9);
        g.strokeArc(0, 0, r - 0.91, 0.12, 2.57);
        if (lip) {
            g.setStroke(0x6A3E24, 4.1);
            g.strokeCircle(0, 0, r * 0.83);
            g.setStroke(0xFAD184, 1.3);
            g.strokeCircle(0, 0, r * 0.79);
        }
        g.rotate(0.29 * sin(2.03 * i));
        g.globalAlpha(0.63);
        stones(g, 0, r * 0.58, r * 0.0056, 0x3D271A);
        g.globalAlpha(0.41 * pulse);
        g.fillStyle(0xFFF9CC);
        g.fillCircle(0, 0, r);
        g.restore();
        const double dome = r * (i == 18 ? 0.41 : 0.226);
        g.fillStyle(deep);
        g.fillCircle(1, 1.52, dome + 1.0);
        g.radialGradient(-0.41 * dome, -0.38 * dome, 1.0, dome * 1.36, 0xFFE3A4, deep);
        g.fillCircle(0, 0, dome);
        g.setStroke(warm, 1.3);
        g.strokeCircle(0, 0, dome - 0.81);
        g.fillStyle(0x352D23);
        g.fillCircle(0, 0, min(6.82, dome * 0.62));
        g.linearGradient(0, -3, 0, 2, 0xF5F0D6, 0x465454);
        g.fillRoundRect(-7.55, -1.81, 15.1, 3.62, 1.61);
        screw(g, 0, 0, 2.82);
    }

    void pedal(Canvas& g, double u, double v, double angle, double scale) const {
        g.save();
        g.translate(u, v);
        g.rotate(angle);
        g.scale(scale, scale);
        g.fillStyle(0x101D1F);
        g.fillRoundRect(-16.0, 0, 32.0, 74, 9.1);
        g.linearGradient(-18, 0, 18, 0, 0xCCC9AD, 0x505855);
        g.fillRoundRect(-13.0, 0, 26.0, 70, 8.0);
        g.fillStyle(0x263333);
        g.fillRoundRect(-9, 5, 18, 57, 7.2);
        g.setStroke(0x8C9183, 1.45);
        for (int j = 0; j < 7; ++j) g.strokeLine(-5, 13 + j * 6, 5, 13 + j * 6);
        screw(g, 0, 63, 2.23);
        g.restore();
    }

    void kick(Canvas& g, double pulse, bool lit, bool hot) const {
        shadow(g, 0, -19, 102, 94, 21);
        g.fillStyle(0x142021);
        g.fillRoundRect(-99, -143, 198, 145, 49);
        g.linearGradient(-97, 0, 97, 0, 0x387675, 0x152B2C);
        g.fillRoundRect(-95, -137, 190, 138, 41);
        g.save();
        g.scale(1, 0.48);
        g.fillStyle(0x162627);
        g.fillCircle(0, 0, 100);
        g.linearGradient(-64, -74, 64, 96, 0xBA855B, 0x453226);
        g.fillCircle(0, 0, 96);
        g.radialGradient(-29, -39, 12, 134, 0x536865, 0x142426);
        g.fillCircle(0, 0, 89);
        g.setStroke(0xCBC6AA, 1.3);
        g.strokeCircle(0, 0, 92);
        g.setStroke(0x647872, 1.16);
        g.strokeCircle(0, 0, 78);
        g.fillStyle(0x152425);
        g.fillCircle(0, 22, 22);
        g.setStroke(0x8B8C74, 1.1);
        g.strokeCircle(0, 22, 20);
        selection(g, 100, lit, hot, pulse);
        g.restore();
        for (int j = 0; j < 2; ++j) {
            const double u = j == 0 ? -1.0 : 1.0;
            pole(g, 12 * u, 64, 9.7 * u, 10 - pulse * 8.2);
            g.fillStyle(0x141F1D);
            g.fillRoundRect(9.7 * u - 7.3, 3.3 - pulse * 8.2, 14.6, 18.4, 4.3);
            g.linearGradient(0, 7.2, 0, 20, j == 0 ? kPaper : 0xDAB684, 0x7A6F56);
            g.fillRoundRect(9.7 * u - 6.51, 4.1 - pulse * 8.2, 13.03, 14.58, 4.07);
        }
        pole(g, -21, 58, 21, 58);
        pedal(g, 3.0, 55, -0.13, 1.14);
    }

    void crossStick(Canvas& g) const {
        g.save();
        g.rotate(0.38);
        shadow(g, -3, 28, 63, 5, 3.8);
        g.linearGradient(0, 20, 0, 27.0, 0xFFDA91, 0x9F5C36);
        g.fillRoundRect(-66, 20, 117, 7.32, 3.58);
        g.beginPath();
        g.moveTo(47, 20);
        g.lineTo(67, 22);
        g.lineTo(67, 25);
        g.lineTo(47, 27.32);
        g.fill();
        g.fillEllipse(69, 23.45, 4, 2.67);
        g.setStroke(0xFFE6B5, 0.94);
        g.strokeLine(-62, 21.8, 44, 21.8);
        g.restore();
    }

    void cowbell(Canvas& g) const {
        g.save();
        g.rotate(0.31);
        shadow(g, 3.5, 6.5, 18, 26, 5.3);
        g.linearGradient(-17, 0, 18, 0, 0x314242, 0xA7A997);
        g.beginPath();
        g.moveTo(-9, -22);
        g.lineTo(9, -22);
        g.lineTo(19, 23);
        g.lineTo(-19, 23);
        g.closePath();
        g.fill();
        g.fillStyle(0x101D1C);
        g.fillEllipse(0, 23, 19.4, 4.31);
        g.setStroke(0xCABB8E, 1.28);
        g.strokeLine(-7.0, -19, -15, 18);
        g.setStroke(0x14292B, 2.1);
        g.strokeLine(-9.0, -13, 9, -13);
        g.setStroke(0xD78958, 3.9);
        g.strokeLine(-9.0, -10, 9.0, -10);
        screw(g, 0, -19, 2.71);
        g.restore();
    }

    void paint(Canvas& g, int i, double pulse, bool lit, bool hot) const {
        const double r = radius[i];
        g.save();
        g.translate(x[i], y[i]);
        if (i == 0)
            kick(g, pulse, lit, hot);
        else if (i == 7 || i == 8) {
            if (i == 7)
                crossStick(g);
            else
                cowbell(g);
            if (hot || lit || pulse > 0.12) {
                g.rotate(i == 7 ? 0.38 : 0.31);
                g.setStroke(hot ? kPaper : kFlame, 1.51);
                if (i == 7)
                    g.strokeRoundRect(-68, 17, 143, 12.7, 6);
                else
                    g.strokeRoundRect(-20.5, -24, 41, 54, 5);
            }
        } else {
            shadow(g, 4.06, 10.2, r, r * depth[i], r * 0.16);
            g.scale(1.0, depth[i] + (i > 8 ? 0.041 * pulse : 0.0));
            if (i > 8)
                bronze(g, i, r, pulse);
            else
                head(g, i, r, pulse);
            selection(g, r, lit, hot, pulse);
        }
        g.restore();
    }
};
