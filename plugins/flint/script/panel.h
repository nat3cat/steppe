// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

constexpr int kInk = 0x173532;
constexpr int kJade = 0x99cfb3;
constexpr int kGold = 0xf5c577;
constexpr int kShell = 0xfbf0d5;
constexpr int kMarker = 0xffa264;

void cabinet(Canvas& g) {
    g.linearGradient(0, 0, 0, 81, 0x2b443e, 0x122724);
    g.fillRect(0, 0, 944, 82);
    g.fillStyle(0x3a5148);
    g.fillRect(0, 1, 944, 1);
    hairline(g, 0, 944, 79, 0xad7d45, 1);
    g.save();
    g.translate(39, 34);
    g.scale(1.29, 1.29);
    pairOfMallets(g, 0, 0, kGold);
    g.restore();
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.serifFont(40);
    g.fillStyle(0x081c19);
    g.fillText("Flint", 67.5, 33.4);
    g.fillStyle(kShell);
    g.fillText("Flint", 67.5, 32);
    g.boldFont(10);
    g.fillStyle(0xd2bf99);
    g.fillText("ORCHESTRAL PERCUSSION", 21, 62.5);
    g.fillStyle(0x080e0d);
    g.fillRoundRect(185, 10, 739, 60, 7.5);
    g.setStroke(0x4b6459, 0.9);
    g.stroke();
    g.linearGradient(0, 358, 0, 395, 0x152926, 0x0b1a19);
    g.fillRect(0, 358, 944, 37);
    g.fillStyle(0xa47440);
    g.fillRect(0, 358, 944, 1);
    g.linearGradient(0, 395, 0, 606, 0x343d38, 0x202723);
    g.fillRect(0, 395, 944, 211);
    hairline(g, 0, 944, 396, 0x63695b, 1);
    hairline(g, 0, 944, 601, 0x4e5143, 1);
    g.fillStyle(0x141b17);
    g.fillRect(0, 603, 944, 3);
    for (int i = 0; i < 3; ++i) {
        const double x = 249.0 + 224 * i;
        g.fillStyle(0x141e1b);
        g.fillRect(x, 412, 1, 174);
        g.fillStyle(0x515a4f);
        g.fillRect(x + 1, 412, 1, 174);
    }
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.boldFont(11.1);
    g.fillStyle(kJade);
    g.fillText("PERFORMANCE", 23, 416.5);
    g.fillText("CONTACT", 270, 416.5);
    g.fillText("RESONANCE", 494, 416.5);
    g.fillText("STAGE", 721, 416.5);
    hairline(g, 116, 230, 416, 0xa58f67, 0.60);
    hairline(g, 339, 454, 416, 0xa58f67, 0.60);
    hairline(g, 581, 678, 416, 0xa58f67, 0.60);
    hairline(g, 769, 793, 416, 0xa58f67, 0.60);
    for (int i = 0; i < 4; ++i)
        screw(g, i % 2 == 0 ? 9.8 : 934.2, i / 2 == 0 ? 405.1 : 592.5, 3.2, i + 24, 0.28, 0.7);
}

void deskSwitch(Canvas& g, int i, const char* name, bool chosen, bool hover) {
    const double x = 188.5 + i * 122.0;
    const double y = chosen ? 14.3 : 12.6;
    const int colour = chosen ? kInk : (hover ? 0xffdda3 : 0xece8d9);
    g.linearGradient(x, y, x, y + 53, chosen ? 0xb57b36 : 0x21312c, chosen ? 0xe1b46b : 0x0f1917);
    g.fillRoundRect(x, y, 120.3, 54.4, 4.4);
    g.linearGradient(x, y + 1, x, y + 51, chosen ? 0xf1c47e : (hover ? 0x476056 : 0x354c45),
                     chosen ? 0xcc934f : (hover ? 0x29463e : 0x1b322d));
    g.fillRoundRect(x + 0.3, y + 0.7, 119.7, chosen ? 51.2 : 50.9, 4.2);
    hairline(g, x + 4, x + 116, y + 1.5, chosen ? 0xfff4d0 : 0x73897a, 0.78);
    deskIcon(g, i, x + 60, y + 16.8, chosen ? kInk : (hover ? 0xffdc96 : 0xc3b38d));
    g.align(TextAlign::Center, TextBaseline::Middle);
    g.boldFont(12.3);
    g.fillStyle(colour);
    g.fillText(name, x + 60, y + 39);
}

void rocker(Canvas& g, double x, double y, double w, double h, const char* title, bool on,
            bool hover) {
    g.fillStyle(on ? 0x0c1715 : 0x0a1513);
    g.fillRoundRect(x, y, w, h, 3.5);
    const double yy = y + (on ? 1.9 : 0.1);
    const int face = on ? 0xc5914b : (hover ? 0x4f685c : 0x374e46);
    g.linearGradient(x, yy, x, yy + h, face, on ? 0xf3c27b : 0x1a2d28);
    g.fillRoundRect(x + 0.4, yy, w - 0.8, h - 2.8, 3.2);
    g.fillStyle(on ? 0x192825 : kShell);
    g.boldFont(11.7);
    g.align(TextAlign::Center, TextBaseline::Middle);
    g.fillText(title, x + 0.5 * w, yy + h * 0.5 - 1.1);
}

double dialX(int i) { return 307.0 + (i / 2) * 224 + (i % 2) * 108 + (i > 3 ? 6 : 0); }

double trackX(int i) { return i < 3 ? 23.0 : 270.0 + (i - 3) * 224 + (i == 5 ? 3.0 : 0.0); }

double trackY(int i) { return i < 3 ? 487.5 + i * 41 : 569.5; }

double trackStart(int i) { return trackX(i) + (i < 3 ? 64 : 57); }

double trackLength(int i) { return i < 3 ? 78 : (i == 5 ? 80 : 68); }

void dial(Canvas& g, int i, const Param& p, bool focus) {
    const double x = dialX(i);
    const double y = 487;
    const double value = p.normalized();
    const int active = focus ? kMarker : kJade;
    g.align(TextAlign::Center, TextBaseline::Middle);
    g.boldFont(12.6);
    g.fillStyle(kShell);
    g.fillText(p.name(), x, 437.2);
    for (int j = 0; j <= 10; ++j) {
        const double a = (0.75 + 0.15 * j) * pi;
        const double r = j % 5 == 0 ? 39.4 : 37.6;
        g.setStroke(j % 5 == 0 ? 0xcdae7c : 0x8f937e, 0.92);
        g.strokeLine(x + 35.1 * cos(a), y + 35.1 * sin(a), x + r * cos(a), y + r * sin(a));
    }
    g.lineCap(LineCap::Round);
    g.setStroke(0x536058, 2.4);
    g.strokeArc(x, y, 33.6, 0.75 * pi, 2.25 * pi);
    g.setStroke(active, 2.6);
    const double theta = g.dialArc(x, y, 33.6, value, 0.0);
    g.fillStyle(0x050b09);
    g.globalAlpha(0.19);
    g.fillCircle(x + 1.9, y + 5.5, 29.7);
    g.fillCircle(x + 1.6, y + 3.9, 28.8);
    g.globalAlpha(1.0);
    g.fillStyle(0x121e1a);
    g.fillCircle(x, y + 1.8, 29.6);
    g.linearGradient(x - 14, y - 27, x + 18, y + 26, 0x577469, 0x0f2421);
    g.fillCircle(x, y, 29.1);
    for (int j = 0; j < 44; ++j) {
        const double a = theta + j * twoPi / 44.0;
        g.setStroke(j % 2 == 0 ? 0x152620 : 0x608174, 0.99);
        g.strokeLine(x + 25.1 * cos(a), y + 25.1 * sin(a), x + 28.8 * cos(a), y + 28.8 * sin(a));
    }
    g.fillStyle(0x0b1918);
    g.fillCircle(x, y, 25.4);
    g.linearGradient(x - 11, y - 25, x + 9, y + 20, 0x719287, 0x1d332d);
    g.fillCircle(x, y - 0.65, 24.7);
    g.radialGradient(x - 9, y - 13, 3, 33, 0x3a5b52, 0x1c3732);
    g.fillCircle(x, y - 0.36, 23.4);
    g.setStroke(0x223932, 1.15);
    g.strokeCircle(x, y, 16.2);
    g.setStroke(0x0b1c19, 4.3);
    g.strokeLine(x + 14 * cos(theta), y + 14 * sin(theta), x + 28 * cos(theta),
                 y + 28 * sin(theta));
    g.setStroke(focus ? 0xffbd63 : 0xffd887, 2.6);
    g.strokeLine(x + 14 * cos(theta), y + 14 * sin(theta), x + 28 * cos(theta),
                 y + 28 * sin(theta));
    g.fillStyle(focus ? kMarker : kJade);
    g.monoFont(12.1);
    g.fillText(p.text(), x, 531.2);
}

void rail(Canvas& g, int i, const Param& p, bool focus, bool enabled) {
    const double x = trackX(i);
    const double y = trackY(i);
    const double a = trackStart(i);
    const double w = trackLength(i);
    const double value = p.normalized();
    const double px = a + value * w;
    const int ink = enabled ? kShell : 0x939a8d;
    const int tint = focus ? kMarker : (enabled ? kJade : ink);
    g.fillStyle(ink);
    g.boldFont(11.4);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.fillText(p.name(), x, y);
    g.align(TextAlign::Right, TextBaseline::Middle);
    g.monoFont(11.4);
    g.fillStyle(tint);
    g.fillText(p.text(), x + (i < 3 ? 205 : (i == 5 ? 200 : 185)), y);
    g.fillStyle(0x4a574e);
    g.fillRoundRect(a - 3.2, y - 1.8, w + 6.4, 6.3, 3.1);
    g.fillStyle(enabled ? 0x121e1b : 0x242d27);
    g.fillRoundRect(a - 3.1, y - 2.6, w + 6.2, 5.9, 2.9);
    g.fillStyle(enabled ? 0x0c1513 : 0x1b2522);
    g.fillRoundRect(a - 2.9, y - 2.8, w + 5.8, 4.7, 2.35);
    g.setStroke(enabled ? 0xf6b457 : 0x817b60, 2.04);
    g.strokeLine(i == 4 ? a + w * 0.5 : a, y, px, y);
    g.fillStyle(0x0a0d0c);
    g.globalAlpha(0.21);
    g.fillRoundRect(px - 5.4, y - 7.1, 13, 19.6, 2.6);
    g.globalAlpha(1.0);
    g.fillStyle(enabled ? 0x1a2b27 : 0x1c241e);
    g.fillRoundRect(px - 6.0, y - 9.5, 12, 19.9, 2.9);
    g.linearGradient(px - 5.4, y - 7.1, px + 5.4, y + 5, enabled ? 0xf6deac : 0x978d71,
                     enabled ? 0xb98646 : 0x524d3d);
    g.fillRoundRect(px - 5.2, y - 9, 10.4, 17.5, 2.5);
    g.fillStyle(kInk);
    g.fillRoundRect(px - 0.86, y - 5.4, 1.72, 10.8, 0.8);
}

void peakStrips(Canvas& g, double left, double right) {
    g.fillStyle(0x152723);
    g.fillRoundRect(804, 408.6, 117, 16.6, 3.6);
    for (int c = 0; c < 2; ++c) {
        const double v = c == 0 ? left : right;
        for (int i = 0; i < 21; ++i) {
            const int colour = i >= 19 ? 0xef7748 : (i >= 16 ? 0xf4bf53 : 0x80c997);
            g.fillStyle(v >= (i - 20) * 2.6 - 0.3 ? colour : 0x3c5148);
            g.fillRoundRect(807.7 + 5.26 * i, 411.7 + 5.8 * c, 4.0, 4.6, 0.7);
        }
    }
}
