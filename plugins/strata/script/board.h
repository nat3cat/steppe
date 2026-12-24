// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// The board uses the pickup and plucking distances from the model. Its
// taper only changes the separation of the strings on screen.
constexpr double scaleLength = 800.0;
constexpr double saddleX = 866.0;
constexpr double centreY = 193.0;
constexpr double pluckTravel = scaleLength * pointSpan;

double crownX(double fret) { return saddleX - scaleLength / stoppedRatio(fret); }

double stopX(double fret) {
    if (fret < 1.0) return lerp(44.0, (crownX(0.0) + crownX(1.0)) * 0.5, max(fret, 0.0));
    return (crownX(fret) + crownX(fret - 1.0)) * 0.5;
}

double spacingAt(double x) { return 21.6 + 0.016 * x; }

double stringY(double x, int c) { return centreY + (1.5 - c) * spacingAt(x); }

void screw(Canvas& g, double x, double y, double r) {
    g.fillStyle(0x48382d);
    g.fillCircle(x, y + 0.8, r + 0.5);
    g.linearGradient(x - r, y - r, x + 0.6 * r, y + r, 0xfff9ea, 0x5f6c67);
    g.fillCircle(x, y, r);
    g.setStroke(0x493c2f, 1.2);
    g.strokeLine(x - r * 0.60, y + r * 0.35, x + r * 0.60, y - r * 0.35);
}

void bezel(Canvas& g, double x, double y, double w, double h, double r) {
    g.fillStyle(0x2b211e);
    g.fillRoundRect(x - 1.5, y + 1.0, w + 3.0, h + 3.0, r + 1.5);
    g.linearGradient(x, y, x + w, y + h * 0.55, 0xf7e7cc, 0x636e70);
    g.fillRoundRect(x, y, w, h, r);
    g.setStroke(0xf3f2dc, 1.3);
    g.strokeRoundRect(x + 1.3, y + 1.0, w - 2.6, h - 3.0, r - 1.0);
    g.linearGradient(x, y, x - w * 0.85, y + h * 0.1, 0xb4c0bb, 0x515a5a);
    g.fillRoundRect(x + 3.0, y + 2.5, w - 6.0, h - 6.5, r - 2.5);
    g.setStroke(0x525958, 1.1);
    g.strokeLine(x + r, y + h - 3.6, x + w - r, y + h - 3.6);
    g.setStroke(0xfffff6, 1.1);
    g.strokeLine(x + r, y + 3.1, x + w - r, y + 3.1);
}

void coil(Canvas& g, double x, bool black) {
    double w = black ? 68.0 : 44.0;
    double y = black ? 113.0 : 118.0;
    double h = (centreY - y) * 2.0;
    bezel(g, x - w * 0.5, y, w, h, 8.0);
    if (black) {
        g.fillStyle(0x141b1d);
        g.fillRoundRect(x - 27.0, y + 5.5, 54.0, h - 11.0, 7.0);
        g.linearGradient(x - 20.0, y, x + 22.0, y + h, 0x45443e, 0x151714);
        g.fillRoundRect(x - 21.0, y + 12.0, 42.0, h - 24.0, 10.0);
        g.setStroke(0x65665a, 1.0);
        g.strokeRoundRect(x - 21.0, y + 12.0, 42.0, h - 24.0, 10.0);
        for (int i = 0; i < 4; ++i) {
            double cy = stringY(x, i);
            g.fillStyle(0x151817);
            g.fillCircle(x, cy + 1.0, 9.0);
            g.radialGradient(x - 2.5, cy - 4.0, 1.0, 10.0, 0xe0ddcd, 0x736d61);
            g.fillCircle(x, cy, 8.5);
        }
    } else {
        g.fillStyle(0x252827);
        g.fillRoundRect(x - 16.0, y + 11.0, 32.0, h - 22.0, 7.0);
        g.linearGradient(x - 12.0, y, x + 9.0, y, 0xe5e3d6, 0x717b7b);
        g.fillRoundRect(x - 10.5, y + 13.5, 21.0, h - 27.0, 4.0);
        for (int i = 0; i < 4; ++i) screw(g, x, stringY(x, i), 6.0);
    }
    screw(g, x, y + 6.5, 3.0);
    screw(g, x, y + h - 7.0, 3.0);
}

void tailpiece(Canvas& g) {
    bezel(g, 832.0, 120.0, 100.0, 146.0, 17.0);
    g.setStroke(0xebe6d1, 1.7);
    g.strokeLine(928.0, 138.0, 928.0, 251.0);
    g.fillStyle(0x423e36);
    g.fillRoundRect(839.0, 127.0, 76.0, 132.0, 11.0);
    for (int c = 0; c < 4; ++c) {
        double y = stringY(saddleX, c);
        double x = saddleX + 1.25 * (3 - c);
        g.linearGradient(x - 6.0, y, x + 7.0, y, 0x646c6a, 0xd8d8ca);
        g.fillRoundRect(x - 20.0, y - 12.0, 58.0, 24.0, 4.0);
        g.setStroke(0x4d4d45, 1.2);
        for (int i = 0; i < 9; ++i) {
            double d = x + 13.0 + 2.8 * i;
            g.strokeLine(d, y - 8.0, d - 3.0, y + 7.0);
        }
        bezel(g, x - 11.0, y - 11.0, 21.0, 21.0, 4.0);
        g.setStroke(0xfbf4dd, 2.2);
        g.strokeLine(x, y - 9.0, x, y + 9.0);
        screw(g, x - 5.0, y - 5.5, 2.1);
        screw(g, x - 5.0, y + 5.0, 2.1);
        g.fillStyle(0x162023);
        g.fillCircle(921.0, stringY(921.0, c), 5.2);
    }
}

void body(Canvas& g) {
    g.radialGradient(801.0, 187.0, 29.0, 288.0, 0xed9c3f, 0x6d1717);
    g.beginPath();
    g.moveTo(494.0, 69.0);
    g.bezierCurveTo(426.0, 149.0, 581.0, 74.0, 582.0, 148.0);
    g.lineTo(594.0, 230.0);
    g.bezierCurveTo(638.0, 288.0, 505.0, 241.0, 521.0, 322.0);
    g.lineTo(978.0, 322.0);
    g.lineTo(978.0, 68.0);
    g.closePath();
    g.setStroke(0x2e1610, 13.0);
    g.stroke();
    g.setStroke(0xfbe0b2, 8.0);
    g.stroke();
    g.setStroke(0x712f23, 2.8);
    g.stroke();
    g.fill();
    for (int j = 0; j < 68; ++j) {
        double y = 83.0 + j * 3.3;
        g.globalAlpha(0.145 + 0.072 * sin(1.72 * j));
        g.setStroke(j % 4 == 1 ? 0xffce7a : 0x601916, 0.9 + 0.48 * sin(1.31 * j));
        g.beginPath();
        g.moveTo(622.0, y);
        g.bezierCurveTo(777.0, y + 3.6 * sin(0.9 * j), 833.0, y + 13.0 * cos(1.19 * j), 966.0,
                        y - 2.0);
        g.stroke();
    }
    // Catch-light along the curved edge of the finish.
    g.globalAlpha(0.32);
    g.setStroke(0xffdfab, 2.5);
    g.beginPath();
    g.moveTo(490.0, 84.0);
    g.bezierCurveTo(462.0, 128.0, 571.0, 84.0, 589.0, 134.0);
    g.stroke();
    g.globalAlpha(1.0);
    // The guard ends under the bridge pickup. Its dark lamination and
    // separate bevel keep the two pieces distinct under the strings.
    g.linearGradient(550.0, 121.0, 784.0, 293.0, 0xf9ebce, 0xd7bf94);
    g.beginPath();
    g.moveTo(614.0, 82.0);
    g.bezierCurveTo(670.0, 93.0, 706.0, 104.0, 751.0, 104.0);
    g.lineTo(752.0, 271.0);
    g.bezierCurveTo(705.0, 279.0, 668.0, 286.0, 657.0, 313.0);
    g.lineTo(560.0, 313.0);
    g.bezierCurveTo(565.0, 287.0, 664.0, 289.0, 625.0, 235.0);
    g.lineTo(617.0, 154.0);
    g.bezierCurveTo(643.0, 139.0, 608.0, 110.0, 602.0, 89.0);
    g.closePath();
    g.setStroke(0x572516, 5.0);
    g.stroke();
    g.setStroke(0xffedcf, 2.2);
    g.stroke();
    g.fill();
    screw(g, 640.0, 112.0, 3.0);
    screw(g, 645.0, 271.0, 3.0);
    screw(g, 699.0, 130.0, 3.0);
    screw(g, 699.0, 254.0, 3.0);
    coil(g, saddleX - scaleLength * neckCoil, false);
    coil(g, saddleX - scaleLength * bridgeCoil, true);
    tailpiece(g);
}

void fretwood(Canvas& g) {
    double end = crownX(21) + 6.5;
    double half = 2.0 * spacingAt(0.0) + 2.0;
    double wide = 2.0 * spacingAt(end) + 1.0;
    g.beginPath();
    g.moveTo(-4.0, centreY - half);
    g.lineTo(end, centreY - wide);
    g.lineTo(end, centreY + wide);
    g.lineTo(-4.0, centreY + half);
    g.closePath();
    g.setStroke(0x281a12, 10.0);
    g.stroke();
    g.setStroke(0xe6c894, 6.0);
    g.stroke();
    g.linearGradient(0.0, 140.0, 2.0, 252.0, 0x70412a, 0x311e19);
    g.fill();
    // Long, fine streaks follow the taper of the board.
    for (int i = 0; i < 48; ++i) {
        double k = (i + 0.5) / 24.0 - 1.0;
        g.globalAlpha(0.17 + 0.10 * sin(2.3 * i));
        g.setStroke(i % 3 == 1 ? 0xf8b577 : 0x130609, 0.65 + 0.35 * cos(1.8 * i));
        g.beginPath();
        g.moveTo(0.0, centreY + half * k);
        g.bezierCurveTo(262.0, centreY + 51.0 * k + sin(0.7 * i), 411.0,
                        centreY + 58.0 * k + 7.0 * cos(1.1 * i), end, centreY + wide * k);
        g.stroke();
    }
    g.globalAlpha(1.0);
    g.fillStyle(0x251a15);
    g.fillRect(0.0, centreY - half, 62.0, half * 2.0);
    g.align(TextAlign::Center, TextBaseline::Middle);
    g.monoFont(12.0);
    for (int i = 0; i <= 21; ++i) {
        double x = crownX(i);
        double h = 2.0 * spacingAt(x) + 1.0;
        double w = i == 0 ? 7.5 : 3.2;
        if (i == 3 || i == 5 || i == 7 || i == 9 || i == 12 || i == 15 || i == 17 || i == 19 ||
            i == 21) {
            double a = crownX(i - 1) + 3.0;
            double b = x - 3.1;
            int count = i == 12 ? 2 : 1;
            for (int j = 0; j < count; ++j) {
                double y = centreY - h + 3.8 + j * h;
                g.linearGradient(a, y, b, y + h, 0xfff3d6, 0x99a9a4);
                g.beginPath();
                g.moveTo(a, y + 1.1);
                g.lineTo(b, y);
                g.lineTo(b, y + h * 0.89);
                g.closePath();
                g.fill();
            }
            if (i < 17) {
                g.fillStyle(0xc4d8cd);
                g.fillText(format("%d", i), stopX(i), centreY + h + 17.0);
            }
        }
        g.fillStyle(0x1b100c);
        g.fillRect(x - w * 0.5 - 0.7, centreY - h, w + 1.5, 2.0 * h);
        g.linearGradient(x - w * 0.5, centreY, x + w * 0.5, centreY, i == 0 ? 0xfef1c9 : 0xf5ecd4,
                         i == 0 ? 0xb8945b : 0x737679);
        g.fillRect(x - w * 0.5, centreY - h, w, 2.0 * h);
    }
}

void winding(Canvas& g, int course, double fret, double vigour) {
    double y = stringY(0.0, course);
    double end = stringY(921.0, course);
    double w = 4.9 - 0.86 * course;
    g.setStroke(0x231e1c, w + 1.5);
    g.globalAlpha(0.48);
    g.strokeLine(24.0, y + 2.3, 921.0, end + 2.6);
    g.globalAlpha(1.0);
    g.setStroke(0x464845, w + 0.75);
    g.strokeLine(24.0, y, 921.0, end);
    g.setStroke(0xc1b8a8, w);
    g.strokeLine(24.0, y - 0.33, 921.0, end - 0.33);
    g.setStroke(0xf4f5e8, w * 0.36);
    g.strokeLine(24.0, y - 0.22 * w, 921.0, end - 0.22 * w);
    if (course < 3) {
        g.beginPath();
        for (double x = 28.0; x < 918.0; x += 3.9 - 0.6 * course) {
            double v = stringY(x, course);
            g.moveTo(x, v - w * 0.53);
            g.lineTo(x + 1.1, v + w * 0.41);
        }
        g.setStroke(0x625e56, 0.68);
        g.globalAlpha(0.56 - course * 0.12);
        g.stroke();
        g.globalAlpha(1.0);
    }
    if (vigour > 0.002) {
        g.globalAlpha(min(0.83, vigour));
        g.setStroke(0xffc050, w + 1.8 * vigour);
        double start = crownX(fret);
        g.strokeLine(start, stringY(start, course), saddleX, stringY(saddleX, course));
        g.globalAlpha(1.0);
    }
    g.fillStyle(0x251a16);
    g.fillCircle(25.0, y, 9.8);
    g.boldFont(12.5);
    g.align(TextAlign::Center, TextBaseline::Middle);
    g.fillStyle(0xf3e8cf);
    g.fillText(course == 0 ? "E" : (course == 1 ? "A" : (course == 2 ? "D" : "G")), 25.0, y);
}
