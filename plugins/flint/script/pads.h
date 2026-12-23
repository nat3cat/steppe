// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void drumGlyph(Canvas& g, double x, double y, double radius, double depth, int shell) {
    const double r = radius;
    g.fillStyle(0x0c1515);
    g.fillEllipse(x + 1.2, y + depth + 1.5, r + 1.0, r * 0.47);
    g.fillStyle(shell);
    g.fillEllipse(x, y + depth, r, r * 0.47);
    g.linearGradient(x - r, y, x + r, y, shell, 0x481c0f);
    g.fillRect(x - r, y, 2.0 * r, depth);
    g.setStroke(0xd4b588, 1.4);
    for (int i = -1; i < 2; ++i) {
        const double d = i * 0.66;
        const double top = y + 0.44 * r * sqrt(1.0 - d * d);
        g.strokeLine(x + d * r, top, x + d * r, top + depth - 1.0);
    }
    g.linearGradient(x - r, y - 3, x + r, y + 3, 0xffefc6, 0xb99f79);
    g.fillEllipse(x, y, r, r * 0.49);
    g.setStroke(0x382817, 1.25);
    g.stroke();
    g.setStroke(0xf3dfb8, 0.81);
    g.beginPath();
    g.ellipse(x, y, r + 1, r * 0.49 + 0.8);
    g.stroke();
}

void cymbalGlyph(Canvas& g, double x, double y, double angle) {
    g.save();
    g.translate(x, y);
    g.rotate(angle);
    g.fillStyle(0x895325);
    g.fillEllipse(0, 1.5, 20, 6.4);
    g.linearGradient(-15, -6, 10, 6, 0xffdf8f, 0xb16e32);
    g.fillEllipse(0, 0, 20, 6.4);
    g.setStroke(0xffe0a3, 0.85);
    g.stroke();
    g.setStroke(0x905624, 0.52);
    for (int i = 0; i < 2; ++i) {
        g.beginPath();
        g.ellipse(0, 0, 11 + 5 * i, 3.2 + 1.2 * i);
        g.stroke();
    }
    g.radialGradient(-2, -4, 1, 7.3, 0xffedb3, 0xa25d25);
    g.fillEllipse(0, -1.6, 6, 3.8);
    g.fillStyle(0x492b12);
    g.fillEllipse(0, -3.8, 1.8, 1.0);
    g.restore();
}

void littleBell(Canvas& g, double x, double y, double radius) {
    g.radialGradient(x - 2, y - 2, 0.2, radius * 1.46, 0xffe8b3, 0x895524);
    g.fillCircle(x, y, radius);
    g.fillStyle(0x422a17);
    g.fillCircle(x, y + radius * 0.51, radius * 0.31);
    g.setStroke(0x654019, 0.8);
    g.strokeLine(x - radius * 0.82, y + 1, x + radius * 0.82, y + 1);
}

void sectionGlyph(Canvas& g, int k, double x, double y) {
    const int pearl = 0xe8dbc2;
    const int brass = 0xecbe74;
    const int chrome = 0xd5e5e4;
    g.lineCap(LineCap::Round);
    g.lineJoin(LineJoin::Round);
    if (k == 35 || k == 36) {
        g.fillStyle(0xa25427);
        g.fillEllipse(x + 4, y - 1, 15, 16.4);
        g.fillStyle(0x7d4a26);
        g.fillEllipse(x - 3.7, y, 15, 16.5);
        g.radialGradient(x - 9, y - 7, 3, 20, 0xfeebc7, 0xb3926b);
        g.fillEllipse(x - 3.7, y, 12.6, 14.2);
        g.setStroke(brass, 1.3);
        g.stroke();
        g.setStroke(0x80502e, 1.8);
        g.strokeLine(x - 1, y + 1, x + 15, y + 13);
        g.fillStyle(0xf7f5db);
        g.fillCircle(x - 1, y + 1, 4);
    } else if (k >= 37 && k <= 41) {
        drumGlyph(g, x, y - 6, 16.7, 11.7, k >= 40 ? 0xe6993a : 0xcc6447);
        g.setStroke(0x8f4b22, 2.3);
        g.strokeLine(x + (k == 37 ? -12 : 13), y - 3, x - 17, y - 15);
        g.setStroke(brass, 1.6);
        g.strokeLine(x + (k == 37 ? -12 : 13), y - 4, x - 17, y - 16);
        if (k != 37) {
            g.setStroke(0xb1773c, 1.8);
            g.strokeLine(x - 8, y - 1, x + 13, y - 14);
        }
    } else if (k >= 60 && k <= 65) {
        const int i = (k - 60) / 2;
        drumGlyph(g, x, y - 10, 10.0 + 2.4 * i, 20.5,
                  i == 0 ? 0xdb6842 : (i == 1 ? 0xeab063 : 0xab6537));
    } else if (k == 76 || k == 77 || k == 72) {
        const double w = k == 76 ? 28.0 : 38.0;
        g.save();
        g.translate(x, y);
        g.rotate(-0.31);
        g.fillStyle(0x763516);
        g.fillRoundRect(-0.5 * w, -6.7, w, 18.8, 3);
        g.linearGradient(-15, -9, 8, 8, 0xf8b863, 0xad5525);
        g.fillRoundRect(-0.5 * w, -10, w, 17, 3);
        g.fillStyle(0x652b14);
        if (k == 72) {
            for (int i = -5; i <= 5; ++i) g.fillRect(2.8 * i - 0.7, -8, 1.25, 13);
        } else {
            g.fillRoundRect(-0.38 * w, -2.9, 0.76 * w, 3, 1.5);
            g.fillCircle(-0.31 * w, -1.4, 3.0);
            g.fillCircle(0.31 * w, -1.4, 3.0);
        }
        g.restore();
    } else if (k == 75) {
        for (int i = 0; i < 2; ++i) {
            const int d = i == 1 ? 1 : -1;
            g.setStroke(0x803c1b, 6.4);
            g.strokeLine(x + d * 13, y - 11, x - d * 13, y + 11);
            g.setStroke(0xf8b86e, 4.2);
            g.strokeLine(x + d * 13, y - 12, x - d * 13, y + 10);
        }
    } else if (k == 69) {
        g.fillStyle(0xda8741);
        g.fillRoundRect(x - 14, y - 9, 25, 12, 1.5);
        g.fillRoundRect(x - 12, y - 15, 5.7, 31, 1.9);
        g.setStroke(0x8d421f, 2.9);
        for (int i = 0; i < 4; ++i) g.strokeLine(x - 7 + 5 * i, y - 8, x - 7 + 5 * i, y - 1);
        littleBell(g, x + 12, y - 3, 5);
    } else if (k == 49 || k == 50) {
        cymbalGlyph(g, x, y - 8, -0.28);
        cymbalGlyph(g, x, y + 6.5, pi + 0.13);
    } else if (k == 48 || k == 51 || k == 59) {
        g.setStroke(0x879e9e, 1.8);
        g.strokeLine(x - 3, y - 10, x + 3, y + 14);
        g.strokeLine(x - 6, y + 16, x + 13, y + 11);
        cymbalGlyph(g, x, y - 2, -0.23);
        g.setStroke(brass, 1.8);
        g.strokeLine(x + 9, y - 6, x + 19, y - 16);
        if (k != 59) {
            g.fillStyle(pearl);
            g.fillCircle(x + 9, y - 6, 3.9);
        }
    } else if (k == 46) {
        g.fillStyle(0x50301d);
        g.fillCircle(x, y, 16.7);
        g.setStroke(brass, 1.1);
        g.stroke();
        g.radialGradient(x - 2.5, y - 3.7, 3.1, 13.5, 0xf8c875, 0x754120);
        g.fillCircle(x, y, 13.5);
        g.fillStyle(0x51341d);
        g.fillCircle(x, y, 5.7);
        g.setStroke(0xe1b16a, 0.6);
        g.strokeCircle(x, y, 8.1);
    } else if (k == 67) {
        g.linearGradient(x - 11, y - 8, x + 13, y + 11, 0xf4e8cd, 0x829191);
        g.beginPath();
        g.moveTo(x - 19, y - 11);
        g.lineTo(x + 18, y - 11);
        g.lineTo(x + 18, y - 3);
        g.bezierCurveTo(x + 5, y - 1, x + 5, y + 6, x + 14, y + 11);
        g.lineTo(x - 10, y + 11);
        g.bezierCurveTo(x - 2, y + 6, x, y, x - 11, y - 3);
        g.closePath();
        g.fill();
        g.fillStyle(0x879494);
        g.fillRect(x - 11, y + 10, 26, 3);
    } else if (k == 68) {
        drumGlyph(g, x, y - 5, 17, 10.5, 0xbec5c6);
        g.fillStyle(0x354345);
        g.fillEllipse(x, y - 5, 8.7, 4.4);
        g.setStroke(0x8b9694, 2.0);
        g.stroke();
    } else if (k == 56) {
        g.setStroke(chrome, 1.8);
        g.strokeCircle(x, y - 11, 5.3);
        g.linearGradient(x - 12, y, x + 12, y, 0xda8953, 0x784a23);
        g.beginPath();
        g.moveTo(x - 8, y - 10);
        g.lineTo(x - 15, y + 11);
        g.lineTo(x + 15, y + 11);
        g.lineTo(x + 8, y - 10);
        g.closePath();
        g.fill();
        g.fillStyle(0x3b2916);
        g.fillEllipse(x, y + 11, 14.3, 3.6);
        g.setStroke(brass, 1.0);
        g.stroke();
    } else if (k >= 53 && k <= 55) {
        g.setStroke(0xd98144, 4.8);
        g.strokeCircle(x, y, 12.7);
        if (k == 54) {
            g.fillStyle(pearl);
            g.fillCircle(x, y, 11.6);
        }
        for (int i = 0; i < 6; ++i) {
            const double a = i * pi / 3.0;
            littleBell(g, x + 13.1 * cos(a), y + 13.1 * sin(a), 3.4);
        }
    } else if (k <= 81) {
        const double d = k < 80 ? 11.0 : 15.7;
        g.setStroke(chrome, 2.9);
        g.beginPath();
        g.moveTo(x + 0.22 * d, y - 0.64 * d);
        g.lineTo(x + d, y + d * 0.8);
        g.lineTo(x - d, y + d * 0.8);
        g.lineTo(x, y - d);
        g.stroke();
        g.setStroke(brass, 1.7);
        g.strokeLine(x + 1, y + 0.31 * d, x + 19, y - 6.4);
    } else if (k == 82) {
        g.setStroke(0xb36933, 4.9);
        g.strokeLine(x - 16, y + 14, x + 14, y - 11);
        for (int i = 0; i < 3; ++i) {
            littleBell(g, x - 9 + 8 * i, y + 1 - 7 * i, 5.6);
            littleBell(g, x - 1 + 8 * i, y + 10 - 7 * i, 5.6);
        }
    } else {
        g.setStroke(brass, 2.0);
        g.strokeLine(x - 18, y - 14, x + 18, y - 14);
        for (int i = 0; i < 8; ++i) {
            const double xx = x - 16 + i * 4.6;
            g.setStroke(i % 2 == 0 ? brass : pearl, 2.3);
            g.strokeLine(xx, y - 11, xx, y + 14.5 - i * 2);
        }
    }
}

void padFace(Canvas& g, const PlayingSurface& b, int key, const char* name, double light,
             bool hover) {
    const double x = b.x - 0.5 * b.w;
    const double y = b.y - 0.5 * b.h + light * 2.8;
    const double amount = min(0.8, (hover ? 0.22 : 0.0) + 0.71 * light);
    g.fillStyle(0x080e0f);
    g.fillRoundRect(x - 1.2, y - 0.5, b.w + 2.4, b.h + 3, 5);
    g.fillStyle(0x0e1b1a);
    g.fillRoundRect(x, y + 3, b.w, b.h - 1, 4);
    g.linearGradient(x, y, x, y + b.h, blend(0x354541, 0xd89a42, amount),
                     blend(0x152523, 0x904719, amount));
    g.fillRoundRect(x, y, b.w, b.h - 1, 4);
    g.setStroke(hover || light > 0.13 ? 0xf1cb80 : 0x546259, 0.92);
    g.stroke();
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.monoFont(9.3);
    g.fillStyle(0xcfcbc0);
    fillNote(g, key, x + 5.4, y + 9.3);
    g.setStroke(0xfcce84, 1.2);
    if (rollKey(key)) {
        for (int j = 0; j < 3; ++j)
            g.strokeLine(x + 54, y + 8.3 + j * 2.8, x + 62, y + 5.4 + j * 2.8);
    } else if (key == 35 || key == 50 || key == 78 || key == 80) {
        g.strokeLine(x + 55, y + 6, x + 61, y + 12);
        g.strokeLine(x + 55, y + 12, x + 61, y + 6);
    }
    sectionGlyph(g, key, b.x, y + 37);
    g.fillStyle(0xf6ebd9);
    g.align(TextAlign::Center, TextBaseline::Middle);
    g.boldFont(10.5);
    if (g.measureText(name) > b.w - 5.9) g.boldFont(9.5);
    g.fillText(name, b.x, y + 66.4);
}
