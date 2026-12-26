// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// The sky is also a two-dimensional control. The sun's elevation
// gives the amount of motion, its bearing the scattering angle.
void ridge(Canvas& g, int layer, int pigment) {
    const double base = 190.0 + 15 * layer;
    g.beginPath();
    g.moveTo(688, 257);
    for (int i = 0; i <= 140; ++i) {
        const double x = 688 + i * 3;
        const double a = layer * .84 + x * .017;
        const double y = base - 19.0 * abs(sin(a) + .4 * sin(2.54 * a) - .24 * cos(a * 6.17)) -
                         5.0 * sin(.184 * x + .83 * layer) - 1.3 * hashUnit(138 * layer + i);
        g.lineTo(x, y);
    }
    g.lineTo(1106, 257);
    g.closePath();
    g.fillStyle(pigment);
    g.fill();
}
void skyMap(Canvas& g, double x, double y, double force, bool hot) {
    g.save();
    g.clip(692, 0, 412, 257);
    g.linearGradient(0, 8, 0, 218, 0x232043, 0x935369);
    g.fillRect(692, 0, 412, 256);
    g.radialGradient(x, y, 12, 210, 0xe57046, 0x553f63);
    g.globalAlpha(.76);
    g.fillRect(692, 0, 412, 256);
    g.globalAlpha(1);
    for (int j = 0; j < 62; ++j) {
        const double cx = 899 + 204 * hashUnit(21 + 39 * j);
        const double cy = 64 + 61 * hashUnit(274 + j);
        g.globalAlpha(.45 * ease((156 - cy) / 126.0));
        g.fillStyle(paper);
        g.fillCircle(cx, cy, .35 + .7 * (.5 + .5 * hashUnit(181 - j)));
    }
    g.globalAlpha(.24);
    for (int i = 1; i <= 3; ++i) {
        g.setStroke(gold, i == 2 ? 1.3 : .65);
        g.strokeCircle(x, y, 43 * i);
    }
    for (int i = 0; i < 5; ++i) {
        g.globalAlpha(.04 + i * .024);
        line(g, 705, y + (i - 2) * 1.65, 1090, y + (i - 2) * 1.65, 1, gold);
    }
    g.globalAlpha(.45);
    line(g, 894, 52, 894, 202, .8, gold);
    for (int i = -10; i <= 10; ++i) {
        const double xx = 894 + 16.9 * i;
        line(g, xx, 49, xx, i % 5 == 0 ? 58 : 52.5, 1, paper);
    }
    for (int i = 0; i <= 10; ++i) {
        const double yy = north + (south - north) * i / 10;
        line(g, 708, yy, i % 5 == 0 ? 716 : 712, yy, 1, paper);
    }
    g.globalAlpha(1);
    ridge(g, 0, 0x64405B);
    ridge(g, 1, 0x452E4C);
    ridge(g, 2, 0x31243E);
    ridge(g, 3, 0x241D36);
    for (int side = -1; side <= 1; ++side) {
        const double cx = x + 87 * side;
        const double r = side == 0 ? 12 + force * 4 : 3.0 + force * 1.2;
        g.globalAlpha(.22);
        g.fillStyle(side == -1 ? blue : gold);
        for (int k = 0; k < 6; ++k) {
            const double s = 1.0 + .52 * k;
            g.fillEllipse(cx, y, r * s, r * s * (side == 0 ? 1.0 : 1.48));
            g.globalAlpha(.12 - .019 * k);
        }
        g.globalAlpha(1);
        if (side == 0) {
            g.fillStyle(0xffe39e);
            g.fillCircle(x, y, r);
            g.setStroke(hot ? paper : gold, 1.15);
            g.strokeCircle(x, y, r + 4);
            for (int k = 0; k < 4; ++k) {
                const double a = .5 * pi * k;
                line(g, x + (r + 7) * cos(a), y + (r + 7) * sin(a), x + (r + 12) * cos(a),
                     y + (r + 12) * sin(a), 1.15, paper);
            }
        } else {
            g.fillStyle(side == -1 ? 0xD1FFFF : 0xFFE4AA);
            g.fillEllipse(cx, y, r * .77, r * 1.8);
            line(g, cx - 13, y, cx + 13, y, 1.2, paper);
        }
    }
    g.linearGradient(0, 0, 0, 73, 0x18152C, 0x302440);
    g.globalAlpha(.78);
    g.fillRect(692, 0, 412, 45);
    g.restore();
}

void emblem(Canvas& g) {
    g.save();
    g.clip(18, 5, 58, 43);
    g.fillStyle(gold);
    g.fillCircle(45, 31, 9.5);
    g.setStroke(gold, 1.2);
    g.strokeArc(45, 31, 16, pi, twoPi);
    g.strokeArc(45, 31, 23, pi, twoPi);
    g.fillCircle(22, 31, 2.8);
    g.fillCircle(68, 31, 2.8);
    line(g, 19, 36, 71, 36, 1.2, rose);
    line(g, 28, 40, 62, 40, 1.2, rose);
    g.restore();
    g.serifItalicFont(34);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.fillStyle(paper);
    g.fillText("Sundog", 82, 27);
}
