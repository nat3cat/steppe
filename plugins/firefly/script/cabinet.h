// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

constexpr int kSizeX = 1000;
constexpr int kSizeY = 492;
constexpr int kIvory = 0xfff2d1;
constexpr int kHoney = 0xffbe57;
constexpr int kInk = 0x292721;
constexpr int kFirst = 24;
constexpr int kKeys = 73;

void centre(Canvas& g) { g.align(TextAlign::Center, TextBaseline::Middle); }

void graduation(Canvas& g, double x, double y, double angle, double inner, double outer) {
    const double c = cos(angle);
    const double s = sin(angle);
    g.strokeLine(x + c * inner, y + s * inner, x + c * outer, y + s * outer);
}

void caseEnd(Canvas& g, double x, int seed) {
    g.save();
    g.translate(x, 0.0);
    g.fillStyle(0x1e110d);
    g.fillRoundRect(0, 0, 30, kSizeY, 5);
    g.linearGradient(0, 0, 28, 0, 0x6a3621, 0x984924);
    g.fillRoundRect(1.0, 1.0, 28, kSizeY - 3.0, 4.5);
    g.linearGradient(4, 0, 25, 0, 0x974523, 0x562916);
    g.fillRoundRect(3.0, 2.0, 24, kSizeY - 8.0, 4.0);
    g.save();
    g.clip(2.0, 5.0, 26.0, kSizeY - 12.0);
    for (int n = 0; n < 90; ++n) {
        const double u = grainAt(seed + n * 19);
        const double base = (n - 13.0) * 0.448 + 0.83 * u;
        const double tilt = 1.4 + 2.5 * u;
        g.globalAlpha(0.058 + 0.19 * u);
        g.setStroke(n % 3 == 0 ? 0xffb471 : 0x310e06, 0.22 + 0.8 * u);
        g.beginPath();
        for (int i = 0; i <= 25; ++i) {
            const double y = i * 20.0;
            const double a = base * 0.133 + seed;
            const double bend = tilt * sin(a + y * 0.018) + sin(a + y * 0.034) * 0.7;
            const double v = base + bend + 0.55 * grainAt(i * 117 + n);
            if (i == 0)
                g.moveTo(v, y);
            else
                g.lineTo(v, y);
        }
        g.stroke();
    }
    g.restore();
    g.globalAlpha(0.34);
    g.setStroke(0xffcd89, 1.1);
    g.strokeRoundRect(2.7, 2.4, 23.5, kSizeY - 9.0, 4.0);
    g.globalAlpha(0.44);
    g.setStroke(0x301306, 1.25);
    g.strokeLine(27.8, 4.0, 27.8, kSizeY - 5.0);
    g.restore();
}

void chassis(Canvas& g) {
    g.fillStyle(0x141410);
    g.fillRect(0, 0, kSizeX, kSizeY);
    g.linearGradient(0, 0, 0, 12, 0x656457, 0x1b1d19);
    g.fillRect(26, 0, 948, 12);
    g.linearGradient(0, 12, 0, 175, 0x26534f, 0x0e302f);
    g.fillRect(26, 12, 948, 163);
    g.linearGradient(0, 177, 0, 337, 0x323430, 0x1b1b19);
    g.fillRect(26, 177, 948, 160);
    for (int j = 0; j < 320; ++j) {
        g.globalAlpha(0.006 + 0.015 * grainAt(j + 41));
        g.fillStyle(j % 2 == 0 ? 0xffebb3 : 0x080904);
        g.fillRect(26, 12 + j, 948, 0.47);
    }
    for (int n = 0; n < 1060; ++n) {
        g.globalAlpha(0.033 + 0.04 * grainAt(n + 14));
        g.fillStyle(n % 3 == 0 ? 0xffebb3 : 0x070b05);
        g.fillRect(30.0 + 940.0 * grainAt(n), 15.0 + 315.0 * grainAt(n + 81), 0.85, 0.9);
    }
    g.globalAlpha(1.0);
    hairline(g, 28, 972, 1.4, 0xbab090, 0.8);
    hairline(g, 28, 972, 12.5, 0xfcf6cf, 0.45);
    hairline(g, 28, 972, 15.0, 0x051d19, 0.6);
    hairline(g, 28, 972, 170.0, 0x07201e, 0.8);
    g.fillStyle(0x151815);
    g.fillRect(28, 171, 944, 7);
    g.linearGradient(0, 172.0, 0, 176.2, 0xeaca86, 0x8e6938);
    g.fillRect(28, 172, 944, 4);
    hairline(g, 28, 972, 173.0, 0xffefc0, 0.95);
    hairline(g, 28, 972, 178.6, 0xdfbf82, 0.22);
    g.linearGradient(0, 334, 0, 344, 0x4d4d42, 0x131510);
    g.fillRect(28, 334, 944, 10);
    hairline(g, 28, 972, 334, 0xaea992, 0.59);
    g.linearGradient(0, 344, 0, 351, 0x551e17, 0xb1402e);
    g.fillRect(28, 344, 944, 8);
    g.linearGradient(0, 484, 0, 492, 0x3a362d, 0x110f0d);
    g.fillRect(28, 484, 944, 8);
    for (int j = 0; j < 2; ++j) {
        const double x = j == 0 ? 41.5 : 958.5;
        for (int i = 0; i < 4; ++i) {
            const double y = i == 0 ? 25.0 : i == 1 ? 158.0 : i == 2 ? 190.0 : 322.0;
            g.fillStyle(0x131712);
            g.fillCircle(x, y + 0.7, 4.0);
            screw(g, x, y, 3.2, 23 + i + 5 * j, 0.4, 1.2);
        }
    }
}

// A single bent wire forms the script badge. Its shadow falls onto the
// enamel independently of the little metal wings.
void signature(Canvas& g, int ink) {
    g.setStroke(ink, 6.25);
    g.lineCap(LineCap::Round);
    g.lineJoin(LineJoin::Round);
    g.beginPath();
    g.moveTo(7, 20);
    g.bezierCurveTo(4, -1, 48, 16, 72, 4);
    g.moveTo(40, 11);
    g.bezierCurveTo(32, 20, 25, 60, 11, 60);
    g.bezierCurveTo(2, 60, 2, 52, 7, 49);
    g.moveTo(17, 37);
    g.quadraticCurveTo(29, 31, 43, 32);
    g.moveTo(54, 30);
    g.bezierCurveTo(48, 43, 43, 57, 50, 55);
    g.bezierCurveTo(59, 54, 68, 33, 66, 29);
    g.bezierCurveTo(65, 35, 72, 35, 78, 29);
    g.moveTo(79, 29);
    g.bezierCurveTo(70, 48, 70, 59, 85, 46);
    g.bezierCurveTo(111, 24, 94, 20, 84, 37);
    g.bezierCurveTo(73, 60, 96, 59, 114, 33);
    g.bezierCurveTo(145, -12, 121, -2, 113, 27);
    g.bezierCurveTo(106, 52, 103, 76, 94, 72);
    g.bezierCurveTo(85, 68, 112, 49, 120, 46);
    g.bezierCurveTo(129, 39, 151, 10, 145, 7);
    g.bezierCurveTo(138, 3, 112, 58, 127, 52);
    g.bezierCurveTo(133, 50, 140, 40, 145, 28);
    g.bezierCurveTo(129, 62, 149, 56, 163, 27);
    g.bezierCurveTo(151, 64, 142, 80, 134, 72);
    g.bezierCurveTo(125, 61, 160, 56, 176, 39);
    g.stroke();
    g.setStroke(ink, 3.2);
    g.strokeLine(102, 32, 123, 29);
}

void spark(Canvas& g, double x, double y, double r) {
    g.beginPath();
    g.moveTo(x, y - r);
    g.quadraticCurveTo(x + 0.08 * r, y - 0.09 * r, x + 0.76 * r, y);
    g.quadraticCurveTo(x + 0.08 * r, y + 0.09 * r, x, y + r);
    g.quadraticCurveTo(x - 0.08 * r, y + 0.09 * r, x - 0.76 * r, y);
    g.quadraticCurveTo(x - 0.08 * r, y - 0.09 * r, x, y - r);
    g.fill();
}

void badge(Canvas& g, double strength) {
    g.save();
    g.translate(59, 37);
    g.rotate(-0.059);
    g.translate(0.9, 2.7);
    signature(g, 0x10201b);
    g.translate(-0.9, -2.7);
    signature(g, 0xebc782);
    g.fillStyle(kHoney);
    g.fillCircle(57, 21.5, 4.45);
    glow(g, 57, 21.5, 10, 0xffac32, 0.29 + 0.40 * strength, 13);
    g.fillStyle(kHoney);
    spark(g, 88.0, 13.6, 8.6);
    spark(g, 99.0, 8.0, 4.8);
    g.globalAlpha(0.81 * strength);
    g.fillStyle(0xfff8d8);
    spark(g, 88.0, 13.6, 8.3);
    spark(g, 99.0, 8.0, 4.6);
    g.fillCircle(57, 21.5, 3.2);
    g.restore();
    centre(g);
    g.fillStyle(0xe9d5a9);
    g.boldFont(10.5);
    g.fillText("E L E C T R I C    P I A N O", 146, 136);
    hairline(g, 85, 207, 148.4, 0xe4d6a5, 0.5);
}

void panelMeter(Canvas& g, double level) {
    g.save();
    g.translate(852, 153);
    g.fillStyle(0x0b201f);
    g.fillRoundRect(-96, -123, 192, 124, 11);
    g.linearGradient(0, -125, 0, -2, 0xb9ab81, 0x5c523c);
    g.fillRoundRect(-95, -125, 190, 124, 10);
    g.linearGradient(0, -121, 0, -4, 0x413f34, 0x131410);
    g.fillRoundRect(-92, -122, 184, 118, 8);
    g.fillStyle(0x080907);
    g.fillRoundRect(-85, -116, 170, 104, 5);
    g.radialGradient(0.0, -60.0, 15, 105, 0x684724, 0x2f2116);
    g.fillRoundRect(-82, -113, 164, 98, 3);
    g.save();
    g.clip(-82, -113, 164, 98);
    const double start = -0.5 * pi - 0.78;
    const double sweep = 1.56;
    const double hot = start + 0.75 * sweep;
    g.setStroke(0xffdd9b, 1.25);
    g.strokeArc(0, 0, 78, start, hot);
    g.setStroke(0xff6948, 3.0);
    g.strokeArc(0, 0, 77.2, hot, start + sweep);
    centre(g);
    for (int n = 0; n <= 32; ++n) {
        const double a = start + sweep * n / 32.0;
        const bool mark = n % 4 == 0;
        const int colour = n >= 24 ? 0xff8e70 : 0xffdd9b;
        g.setStroke(colour, mark ? 1.45 : 0.85);
        graduation(g, 0, 0, a, 78, mark ? 87 : 82);
        if (mark) {
            g.fillStyle(colour);
            g.boldFont(10.0);
            g.fillText(n == 32 ? "+6" : format("%d", n * 3 / 2 - 42), cos(a) * 97, sin(a) * 97);
        }
    }
    g.fillStyle(0xffdd9b);
    g.boldFont(10);
    g.fillText("P E A K", 0, -54);
    g.monoFont(10.5);
    g.fillText("dBFS", 0, -40.0);
    const double line = start + sweep * clamp((level + 42.0) / 48.0, 0.0, 1.0);
    g.setStroke(0x25150e, 1.9);
    g.globalAlpha(0.31);
    graduation(g, 2.5, 2.5, line, 3, 88.0);
    g.globalAlpha(1.0);
    g.setStroke(0x25180f, 3.4);
    graduation(g, 0, 0, line, 3, 91.0);
    g.setStroke(0xffd27a, 1.7);
    graduation(g, 0, 0, line, 3, 91.0);
    g.setStroke(0xff8549, 1.0);
    graduation(g, 0, 0, line, 52, 91.0);
    g.fillStyle(0x222019);
    g.fillCircle(0, 2.0, 29);
    g.setStroke(0x896c46, 1.2);
    g.strokeArc(0.0, 2.0, 26.5, -2.27, -0.88);
    g.radialGradient(-3.0, -20.0, 1.0, 6.7, 0xdbb770, 0x4e391c);
    g.fillCircle(0.0, -16.5, 5.0);
    g.linearGradient(0, -113, 0, -100, 0x47321e, 0xc78c49);
    g.globalAlpha(0.32);
    g.fillRect(-82, -113, 164, 13);
    g.fillStyle(0xfff9da);
    g.globalAlpha(0.07);
    g.beginPath();
    g.moveTo(-82, -113);
    g.lineTo(82, -113);
    g.lineTo(82, -97);
    g.lineTo(-82, -46);
    g.closePath();
    g.fill();
    g.restore();
    g.setStroke(0x615a44, 1.0);
    g.strokeRoundRect(-85, -116, 170, 104, 5);
    g.restore();
}
