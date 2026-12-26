// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

constexpr int kIvory = 0xf4efdf, kInk = 0xe3f0e8, kBrass = 0xe6b974;
constexpr int kPale = 0x9dc3b4, kPine = 0x123833, kMoss = 0x85d2b7;
constexpr int kStrings = 44;
constexpr double kSpacing = 14.0;
double column(int i) { return 38.0 + i * kSpacing; }
double neck(double x) {
    const double t = (x - 38.0) / (43.0 * kSpacing);
    return 90.0 + 69.0 * t + 26.0 * sin(twoPi * (t - .072));
}
double bridge(double x) {
    const double t = (x - 38.0) / (43.0 * kSpacing);
    return 391.0 - 110.0 * t + 5.0 * sin(pi * t);
}
double stopX(int i) { return 223.0 + i * 61.0 + (i > 2 ? 21.0 : 0.0); }
double slideY(int i) {
    return 56.0 + 45.0 * i + (i >= 3 ? 32.0 : 0.0) + (i >= 5 ? 32.0 : 0.0) + (i == 9 ? 17.0 : 0.0);
}

void type(Canvas& pen, const char* words, double x, double y, double size, int ink,
          TextAlign edge) {
    pen.align(edge, TextBaseline::Middle);
    pen.fillStyle(ink);
    pen.boldFont(size);
    pen.fillText(words, x, y);
}

void dialText(Canvas& pen, const char* words, double x, double y, double size, int ink,
              TextAlign edge) {
    pen.align(edge, TextBaseline::Middle);
    pen.fillStyle(ink);
    pen.monoFont(size);
    pen.fillText(words, x, y);
}

void line(Canvas& pen, double x1, double y1, double x2, double y2, int color, double weight) {
    pen.setStroke(color, weight);
    pen.strokeLine(x1, y1, x2, y2);
}

void drop(Canvas& pen, double x, double y, double radius, int color) {
    pen.beginPath();
    pen.moveTo(x, y - 1.96 * radius);
    pen.bezierCurveTo(x + .44 * radius, y - 1.11 * radius, x + radius, y - .76 * radius, x + radius,
                      y);
    pen.arc(x, y, radius, 0, pi);
    pen.bezierCurveTo(x - radius, y - .76 * radius, x - .44 * radius, y - 1.11 * radius, x,
                      y - 1.96 * radius);
    pen.closePath();
    pen.fillStyle(color);
    pen.fill();
    pen.setStroke(kPine, radius * .12);
    pen.strokeArc(x, y, radius * .65, .52 * pi, .94 * pi);
}

void mountains(Canvas& pen) {
    pen.linearGradient(0, 0, 0, 421, 0x102929, 0x266159);
    pen.fillRect(0, 0, 678, 424);
    pen.fillStyle(0xefcd88);
    pen.globalAlpha(.24);
    pen.fillCircle(522, 228, 64);
    pen.globalAlpha(.07);
    for (int i = 0; i < 7; ++i) pen.fillCircle(522, 228, 68 + i * 8);
    pen.globalAlpha(1.0);
    const Array<int, 4> colors = {0x2e635b, 0x23534e, 0x173f3d, 0x113532};
    for (int j = 0; j < 4; ++j) {
        pen.fillStyle(colors[j]);
        pen.beginPath();
        pen.moveTo(0, 424);
        for (int i = 0; i <= 340; ++i) {
            const double x = 2.0 * i;
            const double u = .012 * x + 10.6 * j;
            const double y = 294 + j * 39 - .140 * x + 21 * sin(u) + 12 * sin(u * 1.88) +
                             6.5 * sin(u * 4.8) + 3.6 * sin(u * 10.6) + 1.6 * sin(u * 45.2) +
                             1.2 * cos(u * 70.5);
            pen.lineTo(x, y);
        }
        pen.lineTo(678, 424);
        pen.closePath();
        pen.fill();
    }
    for (int i = 1; i <= 142; ++i) {
        const double x = (sin(i * 73.13) * .49 + .5) * 678;
        const double y = 56 + (sin(i * 11.37) * .5 + .5) * 295;
        pen.fillStyle(kIvory);
        pen.globalAlpha(.19 + .15 * sin(i * 71.72));
        pen.fillCircle(x, y, .38 + .28 * cos(i * 46.2));
    }
    pen.globalAlpha(1.0);
    for (int j = 0; j < 6; ++j) {
        const double shift = (j < 3 ? -1 : 1) * ((imod(j, 3)) * 1.7 + 4.0);
        pen.setStroke(j == 0 || j == 3 ? kBrass : 0x8e835f, j == 0 || j == 3 ? 1.35 : .6);
        pen.beginPath();
        for (int i = 0; i <= 164; ++i) {
            const double x = 24.0 + 3.84 * i;
            const double y = (j < 3 ? neck(x) : bridge(x)) + shift;
            if (i == 0)
                pen.moveTo(x, y);
            else
                pen.lineTo(x, y);
        }
        pen.stroke();
    }
}

void switchFace(Canvas& pen, const char* text, double x, double y, double w, bool active) {
    pen.fillStyle(active ? kBrass : 0x214340);
    pen.fillRoundRect(x, y, w, 30, 5);
    type(pen, text, x + .5 * w, y + 15, 12, active ? 0x102e28 : kIvory, TextAlign::Center);
}
