// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// The same dimensions locate a stroke and paint the surface it lands on.

bool accidental(int key) {
    const int p = key % 12;
    return p == 1 || p == 3 || p == 6 || p == 8 || p == 10;
}

struct PlayingSurface {
    double x = 0.0, y = 0.0, w = 0.0, h = 0.0;

    void bar(int desk, int key, int whites) {
        const double f = (key - lowNote(desk)) * 1.0 / (highNote(desk) - lowNote(desk));
        const bool sharp = accidental(key);
        const double space = 864.0 / (desk == 0 ? 36 : (desk == 1 ? 25 : 18));
        w = space - (desk == 0 ? 3.8 : 5.0);
        h = sharp ? 100.0 - 38.0 * f : 135.0 - 53.0 * f;
        x = 40.0 + space * (whites + (sharp ? 0.0 : 0.5));
        y = (sharp ? 194.0 - 0.5 * h : 204.0 + 0.5 * h) + 7.0 * f;
    }

    void tube(int key) {
        w = 35.5;
        h = 217.0 - 4.63 * (key - 60) - (accidental(key) ? 16.0 : 0.0);
        x = 64.0 + 48.0 * (key - 60);
        y = 118.0 + 0.5 * h;
    }

    void skin(int i) {
        w = 170.0 - 8.0 * i;
        h = w * 0.74;
        x = 124.0 + i * 174.0;
        y = 157.0 + 5.7 * square(i - 2.0);
    }

    void pedal(int key) {
        w = 30.0;
        h = 40.0;
        x = 124.0 + (key - 36) / 5 * 174.0 + ((key - 36) % 5 - 2) * 32.0;
        y = 318.0;
    }

    void pad(int i) {
        w = 68.5;
        h = 79.0;
        x = 76.0 + i % 12 * 72.0;
        y = 134.0 + i / 12 * 84.0;
    }

    bool hit(const Pointer& p) const {
        return abs(p.x() - x) <= w * 0.5 + 1.0 && abs(p.y() - y) <= h * 0.5 + 1.0;
    }
    bool overSkin(const Pointer& p) const {
        return square((p.x() - x) / (w * 0.5)) + square((p.y() - y) / (h * 0.5)) <= 1.0;
    }
    double velocity(double at) const { return clamp(0.70 + 0.77 * (at - y) / h, 0.24, 1.0); }
};

void frame(Canvas& g) {
    g.fillStyle(0x090d0e);
    g.fillRect(0, 80, 944, 278);
    g.radialGradient(467, 295, 85, 491, 0x274339, 0x0c1a19);
    g.fillRect(20, 83, 904, 273);
    g.setStroke(0x081414, 0.7);
    g.globalAlpha(0.21);
    for (int i = -53; i < 247; ++i) {
        const int x = 4 * i;
        g.strokeLine(x, 83, x + 202, 356);
    }
    g.globalAlpha(1.0);
    for (int i = 0; i < 2; ++i) {
        const int x = i * 909;
        g.linearGradient(x, 0, x + 35, 0, 0x26130c, 0x130d09);
        g.fillRect(x, 80, 35, 278);
        g.linearGradient(x + 3, 0, x + 29, 0, 0x904b2d, 0x482413);
        g.fillRoundRect(x + 2, 82, 30, 272, 3);
        g.linearGradient(x + 4, 82, x + 6, 354, 0x543120, 0x311508);
        g.fillRoundRect(x + 5, 83, 25, 270, 2);
        for (int k = 0; k < 15; ++k) {
            const double start = x + 6.0 + 22.0 * grainAt(i * 15 + k);
            g.setStroke(k % 3 == 0 ? 0x1c0f08 : 0xb67c47, 0.6);
            g.globalAlpha(0.32);
            g.beginPath();
            g.moveTo(start, 85);
            g.bezierCurveTo(start - 7, 138, start + 6, 280, start, 352);
            g.stroke();
        }
        g.globalAlpha(1.0);
        g.linearGradient(x + 13, 0, x + 19, 0, 0x694217, 0xe4bc7c);
        g.fillRoundRect(x + 16, 92, 2.0, 254, 1.0);
        for (int k = 0; k < 2; ++k) {
            const double y = 103.0 + k * 232.0;
            g.fillStyle(0x1f130d);
            g.fillCircle(x + 17, y, 8.7);
            g.radialGradient(x + 14, y - 5, 1, 10, 0xf9da99, 0x92581e);
            g.fillCircle(x + 17, y, 7);
            g.fillStyle(0x352417);
            g.fillCircle(x + 17, y, 4.7);
            screw(g, x + 17, y, 3.7, i + k * 2 + 8, 0.37, 0.75);
        }
    }
}

void rackRail(Canvas& g, double y0, double y1) {
    g.lineCap(LineCap::Butt);
    g.setStroke(0x070909, 16);
    g.strokeLine(35, y0 + 1, 909, y1 + 1);
    g.setStroke(0x533822, 12);
    g.strokeLine(35, y0, 909, y1);
    g.setStroke(0xa4723e, 1.2);
    g.strokeLine(35, y0 - 5, 909, y1 - 5);
    g.setStroke(0x281b12, 4.6);
    g.strokeLine(35, y0, 909, y1);
    g.setStroke(0xecbd70, 2);
    g.strokeLine(35, y0 - 0.7, 909, y1 - 0.7);
}

void pipeMouth(Canvas& g, const PlayingSurface& b) {
    const double radius = 0.59 * b.w;
    const double top = b.y - b.h * 0.15;
    const double depth = 0.66 * b.h + 6.0;
    const int lit = 0xc5944e;
    const int dark = 0x331e0e;
    g.linearGradient(b.x - radius, 0, b.x + radius, 0, dark, lit);
    g.fillRoundRect(b.x - radius, top, 2 * radius, depth, 5);
    g.linearGradient(b.x, 0, b.x + radius, 0, lit, dark);
    g.fillRect(b.x - 0.15 * radius, top, 1.15 * radius, depth - 6);
    g.fillStyle(lit);
    g.fillEllipse(b.x, top, radius, radius * 0.86);
    g.radialGradient(b.x + 0.21 * radius, top + 0.3 * radius, 1, radius, 0x060805, dark);
    g.fillEllipse(b.x, top, radius - 1.8, radius * 0.86 - 1.8);
    g.globalAlpha(0.33);
    g.fillStyle(0x040604);
    g.fillRoundRect(b.x - radius, top - radius, 2 * radius, depth + radius, 5);
    g.globalAlpha(1.0);
}

void barFace(Canvas& g, const PlayingSurface& b, int key, int desk, double light, bool hover) {
    const bool sharp = accidental(key);
    const bool metal = desk == 2;
    const double x = b.x - b.w * 0.5;
    const double y = b.y - b.h * 0.5 + 1.9 * light;
    const double seed = grainAt(key * 5);
    const double shine = clamp(light * 0.85 + (hover ? 0.31 : 0.0), 0.0, 1.0);
    const int timber =
        desk == 0 ? blend(0x8a3523, 0xbd6835, seed) : blend(0xb66129, 0xde9842, seed);
    const int bark = sharp ? blend(timber, 0x371717, 0.46) : timber;
    const int material = metal ? (sharp ? 0x283a3e : 0x475e65) : bark;
    const int base = blend(material, 0xffcc57, shine);
    const int shade = metal ? 0x152020 : 0x30120c;
    const int top = blend(base, metal ? 0xc3d5d4 : 0xffcf85, metal ? 0.35 : 0.28);
    g.fillStyle(0x080909);
    g.globalAlpha(0.65);
    g.fillRoundRect(x - 0.3, y + 4, b.w + 3, b.h + 4, 3.5);
    g.globalAlpha(1.0);
    g.linearGradient(x, 0, x + b.w, 0, blend(base, shade, 0.48), shade);
    g.fillRoundRect(x, y + 2, b.w + 0.9, b.h + 3, 2.3);
    g.linearGradient(x, y, x + b.w, y + b.h, top, blend(base, shade, 0.16));
    g.fillRoundRect(x, y, b.w, b.h, 2.1);
    g.linearGradient(x, 0, x + b.w, 0, top, blend(base, shade, metal ? 0.24 : 0.34));
    g.fillRoundRect(x + 0.9, y + 1.4, b.w - 1.8, b.h - 2.5, 1.6);
    const int strands = desk == 0 ? 10 : 15;
    for (int i = 0; i < strands; ++i) {
        const int random = key * 577 + 17 * i;
        const double x0 = x + 1.1 + grainAt(random) * (b.w - 2.2);
        const double y0 = y + 1.4 + grainAt(random + 2) * b.h * 0.38;
        const double y1 = y + b.h - 1.9 - grainAt(random + 3) * b.h * 0.28;
        const double drift = metal ? 0.0 : 3.0 * grainAt(random + 1) - 1.5;
        g.globalAlpha((metal ? 0.08 : 0.21) * (0.54 + grainAt(random + 4)));
        g.setStroke(i % 3 == 1 ? 0xffdaa4 : shade, 0.41 + 0.91 * grainAt(random + 5));
        g.beginPath();
        g.moveTo(x0, y0);
        g.bezierCurveTo(x0 - drift * 0.5, y0 + 0.35 * b.h, x0 + drift, y1 - 0.19 * b.h, x0, y1);
        g.stroke();
    }
    g.globalAlpha(1.0);
    g.setStroke(blend(top, 0xffebc7, 0.44), 0.7);
    g.strokeLine(x + 1.7, y + 0.6, x + b.w - 1.7, y + 0.6);
    g.setStroke(blend(base, shade, 0.51), 0.95);
    g.strokeLine(x + 1.4, y + b.h - 0.7, x + b.w - 1.3, y + b.h - 0.7);
    for (int i = 0; i < 2; ++i) {
        const double yy = y + b.h * (i == 0 ? 0.224 : 0.776);
        const double xx = metal ? b.x : x - 1.5;
        g.fillStyle(shade);
        g.fillCircle(xx + 0.5, yy + 0.7, metal ? 4.0 : 1.7);
        g.radialGradient(xx - 1, yy - 1, 0.25, 2.5, 0xf6d794, 0x73491d);
        g.fillCircle(xx, yy, metal ? 2.9 : 1.6);
        if (metal) {
            g.fillStyle(0x2e2317);
            g.fillCircle(xx, yy, 1.25);
        }
    }
    if (!sharp || desk > 0) {
        g.boldFont(desk == 0 ? 9.7 : 10.8);
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.fillStyle(metal ? 0x112124 : 0x351a0b);
        g.globalAlpha(0.94);
        fillNote(g, key, b.x, y + b.h * 0.5 + 0.9);
        g.fillStyle(metal ? 0xe7eff4 : 0xffeabc);
        if (shine < 0.38) fillNote(g, key, b.x, y + b.h * 0.5);
        g.globalAlpha(1.0);
    }
    if (shine > 0.07) {
        g.setStroke(0xffdfa1, 1.27);
        g.strokeRoundRect(x + 0.75, y + 0.64, b.w - 1.5, b.h - 1.3, 2.1);
        glow(g, b.x, b.y, b.w * 1.4, 0xffc351, light * 0.33, 7);
    }
}

void mallet(Canvas& g, double x, double y, double angle, int desk, double hardness) {
    const bool metal = desk == 2;
    const bool hammer = desk == 3;
    const int soft = desk == 0 ? 0xedbd73 : 0xfff3d9;
    const int hard = metal ? 0x9ab4b9 : (desk == 4 ? 0xc99e5a : 0x6b3325);
    const int tint = blend(soft, hard, metal ? min(1.0, hardness + 0.45) : square(hardness));
    const double size = (metal ? 0.91 : 1.23) - 0.48 * hardness;
    g.save();
    g.translate(x, y);
    g.rotate(angle);
    g.fillStyle(0x020505);
    g.globalAlpha(0.4);
    g.fillRoundRect(2, 5, 6, 171, 3);
    if (hammer)
        g.fillRoundRect(-12, -7, 34, 22, 3.5);
    else
        g.fillCircle(4, 5, 14 * size);
    g.globalAlpha(1.0);
    g.linearGradient(-2.4, 0, 2.6, 0, 0xffdc9f, 0x8c4923);
    g.fillRoundRect(-2.6, 0, 5.2, 172, 2.6);
    g.fillStyle(0xffdc9f);
    g.fillRect(-2, 15, 1.45, 151);
    g.fillStyle(0xac8643);
    g.fillRoundRect(-4.3, 7, 8.6, 10, 2);
    g.fillStyle(0x36271d);
    g.fillRect(-4, 13, 8, 1.4);
    if (hammer) {
        g.linearGradient(0, -11, 0, 11, 0xe8bf7b, 0x643513);
        g.fillRoundRect(-16, -10, 33, 20, 3);
        for (int i = 0; i < 2; ++i) {
            const double dx = i == 0 ? -17 : 13;
            g.linearGradient(0, -11, 0, 11, 0xfff3bd, 0x92562b);
            g.fillRoundRect(dx, -11, 5, 22, 1.8);
        }
        g.fillStyle(0x442011);
        g.fillRect(-8, -9, 1.7, 18);
        g.fillStyle(0xf2ca86);
        g.fillRect(-6, -9, 0.65, 18);
        g.restore();
        return;
    }
    g.scale(size, size);
    g.radialGradient(-4.8, -6.1, 0.2, 19, blend(tint, 0xffffff, 0.66), blend(tint, 0x171d1c, 0.74));
    g.fillCircle(0, 0, 13.1);
    if (metal || hardness > 0.81) {
        g.fillStyle(0xfff3df);
        g.globalAlpha(0.64);
        g.fillEllipse(-4, -6, 3.9, 1.9);
        g.restore();
        return;
    }
    g.setStroke(0xffffff, 0.58);
    for (int i = 0; i < 13; ++i) {
        const double a = -1.18 + 0.181 * i;
        const double x0 = 12.9 * sin(a);
        const double y0 = 12.9 * cos(a);
        g.globalAlpha(i % 3 == 0 ? 0.33 : 0.19);
        g.beginPath();
        g.moveTo(x0, -y0);
        g.quadraticCurveTo(x0 + y0 * 0.97, -2.3, x0, y0);
        g.stroke();
    }
    g.restore();
}

void chimeFace(Canvas& g, const PlayingSurface& b, int key, double light, bool hover) {
    const double x = b.x - b.w * 0.5;
    const double y = b.y - b.h * 0.5 + light * 2.3;
    const double tip = y + b.h;
    const bool sharp = accidental(key);
    const double shine = min(1.0, 0.72 * light + (hover ? 0.28 : 0.0));
    const int copper = blend(sharp ? 0x834828 : 0xbe762b, 0xffc95b, shine);
    const int dark = blend(copper, 0x281905, 0.76);
    const int bright = blend(copper, 0xf6d696, 0.61 + shine * 0.37);
    g.setStroke(0x987648, 1.4);
    g.strokeLine(b.x - 7, 99, b.x - 16, y + 12);
    g.strokeLine(b.x + 7, 99, b.x + 16, y + 12);
    g.fillStyle(0x030908);
    g.globalAlpha(0.48);
    g.fillRoundRect(x + 4, y + 3, b.w, b.h + 6, 5);
    g.globalAlpha(1.0);
    g.fillStyle(dark);
    g.fillEllipse(b.x, tip, b.w * 0.5, 4.8);
    g.linearGradient(x, 0, x + 9, 0, dark, bright);
    g.fillRect(x, y, 9.5, b.h);
    g.linearGradient(x + 9, 0, x + 27, 0, bright, blend(dark, copper, 0.31));
    g.fillRect(x + 9, y, 18, b.h);
    g.linearGradient(x + 27, 0, x + b.w, 0, dark, copper);
    g.fillRect(x + 27, y, b.w - 27, b.h);
    g.fillStyle(0xffe8b4);
    g.globalAlpha(0.75);
    g.fillRect(x + 7.2, y, 1.1, b.h);
    g.fillRect(x + 32.8, y, 0.85, b.h);
    g.globalAlpha(1.0);
    for (int i = 0; i < 2; ++i) {
        const double yy = i == 0 ? y : y + 15;
        g.fillStyle(dark);
        g.fillEllipse(b.x, yy + 1.8, 18.2, 4.3);
        g.linearGradient(x, 0, x + b.w, 0, bright, dark);
        g.fillEllipse(b.x, yy, 18.4, 4.2);
        if (i == 1) {
            g.fillStyle(0x473016);
            g.fillRect(x - 1, y, b.w + 2, 15);
            g.linearGradient(x, 0, x + b.w, 0, bright, dark);
            g.fillRect(x - 1, y, b.w + 2, 14);
            g.fillEllipse(b.x, y, 18.7, 4.2);
            g.fillStyle(0xffefc7);
            g.fillEllipse(b.x, y - 1, 17.9, 2.9);
            g.fillStyle(sharp ? 0x1c2624 : 0x846235);
            g.fillRoundRect(x - 0.8, y + 7.5, b.w + 1.6, 5, 1.5);
        }
    }
    g.linearGradient(x, 0, x + b.w, 0, sharp ? 0x192423 : 0x4b3217, 0x241608);
    g.fillRect(x, y + 29.5, b.w, 18.5);
    g.fillStyle(0xffe3ab);
    g.align(TextAlign::Center, TextBaseline::Middle);
    g.boldFont(11.1);
    fillNote(g, key, b.x, y + 39);
    g.setStroke(dark, 1);
    for (int i = 0; i < 2; ++i) g.strokeLine(x, tip - 8.0 - i * 2.6, x + b.w, tip - 8.0 - i * 2.6);
    g.fillStyle(bright);
    g.fillEllipse(b.x, tip, 17.82, 3.9);
    g.fillStyle(0x271602);
    g.fillEllipse(b.x, tip, 16.1, 2.5);
    if (hover || light > 0.02) glow(g, b.x, y + 11, 38, 0xffdd8d, 0.27 + 0.4 * light, 11);
}

void copperBowl(Canvas& g, const PlayingSurface& b, int key, double light, bool hover) {
    const double x = b.x;
    const double y = b.y;
    const double w = b.w * 0.5;
    const double h = b.h * 0.5;
    const double base = y + 1.67 * h;
    const double angle = -0.75 * pi;
    g.fillStyle(0x07100e);
    g.globalAlpha(0.73);
    g.fillEllipse(x + 3, y + 0.66 * h, w + 1.7, h * 1.14);
    g.globalAlpha(1.0);
    g.lineCap(LineCap::Round);
    for (int i = 0; i < 2; ++i) {
        const double leg = x + (i == 0 ? -0.76 : 0.76) * w;
        g.setStroke(0x0a0d0d, 6.5);
        g.strokeLine(leg, y + 16, leg, base - 4);
        g.setStroke(0xa1a196, 2.1);
        g.strokeLine(leg - 1.2, y + 16, leg - 1.2, base - 6);
        g.fillStyle(0x0b1110);
        g.fillRoundRect(leg - 6, base - 7, 12, 8, 2);
    }
    g.radialGradient(x - w * 0.39, y + h, 6, w * 1.21, 0xffbe7b, 0x341407);
    g.beginPath();
    g.moveTo(x - w + 4, y);
    g.bezierCurveTo(x - w + 1, base - 30, x - w * 0.54, base, x, base);
    g.bezierCurveTo(x + w * 0.54, base, x + w - 1, base - 30, x + w - 4, y);
    g.closePath();
    g.fill();
    g.setStroke(0x6b3517, 1.2);
    g.stroke();
    for (int i = 0; i < 83; ++i) {
        const double offset = grainAt(i * 7) * 1.49 - 0.745;
        const double depth = 0.6 + 0.99 * grainAt(i * 7 + 3);
        g.fillStyle(i % 3 == 0 ? 0xffda91 : 0xa04412);
        g.globalAlpha(0.19);
        g.fillEllipse(x + offset * w, y + h * depth * sqrt(1.0 - square(offset)), 2.6, 1.6);
    }
    g.globalAlpha(1.0);
    g.fillStyle(0x070a09);
    g.fillEllipse(x, y + 13, w, h + 1);
    g.fillStyle(0x625044);
    g.fillEllipse(x, y + 8.7, w - 1, h + 0.7);
    g.fillStyle(0x17201c);
    g.fillEllipse(x, y + 6.5, w, h);
    g.linearGradient(x - w, y - h, x + w, y + h, 0xeee4cd, 0x63584c);
    g.fillEllipse(x, y + 2, w, h);
    g.fillStyle(0x37291d);
    g.fillEllipse(x, y + 2, w - 2.2, h - 2);
    g.fillStyle(0x141f1c);
    g.fillEllipse(x, y, w - 3.1, h - 2.5);
    g.radialGradient(x - w * 0.18, y - 0.37 * h, 9, w * 1.12,
                     blend(0x917052, 0xedbe6e, 0.9 * light), blend(0x483327, 0xb5753c, light));
    g.fillEllipse(x, y + light * 1.75, w - 7, h - 6.7);
    g.setStroke(hover ? 0xffdc7d : 0xc3a07c, hover ? 2.0 : 0.88);
    g.stroke();
    g.setStroke(0x9e8257, 0.57);
    g.globalAlpha(0.5);
    g.beginPath();
    g.ellipse(x, y, w - 10.0, h - 9.5);
    g.stroke();
    g.globalAlpha(1.0);
    g.radialGradient(x + w * 0.27, y + h * 0.29, 5.0, w * 0.34, 0x80553a, 0xbe945f);
    g.globalAlpha(0.18);
    g.fillEllipse(x + w * 0.27, y + h * 0.29, 0.36 * w, 0.4 * h);
    g.globalAlpha(1.0);
    for (int j = 0; j < 8; ++j) {
        const double a = angle + j * pi * 0.25;
        const double xx = x + (w - 2.5) * cos(a);
        const double yy = y + (h - 2) * sin(a);
        if (sin(a) > 0.01) {
            g.setStroke(0x181914, 5.6);
            g.strokeLine(xx, yy, xx, yy + 17);
            g.setStroke(0xd0be93, 2.1);
            g.strokeLine(xx - 1.1, yy, xx - 1.1, yy + 15);
            g.fillStyle(0x2c2d27);
            g.fillRoundRect(xx - 4.5, yy + 12, 9, 7, 1.5);
        }
        g.fillStyle(0x171c17);
        g.fillCircle(xx, yy, 5.6);
        g.radialGradient(xx - 2, yy - 2, 0.0, 5.5, 0xffefb9, 0x825131);
        g.fillCircle(xx, yy, 3.8);
        g.fillStyle(0x383229);
        g.fillCircle(xx, yy, 1.7);
    }
    g.fillStyle(light < 0.38 ? 0xffecd5 : 0x39210f);
    g.align(TextAlign::Center, TextBaseline::Middle);
    g.serifFont(16);
    fillNote(g, key, x, y - 0.5);
    if (hover || light > 0.02)
        glow(g, x + w * 0.27, y + h * 0.29, 0.6 * w, 0xffcd6d, 0.24 + 0.44 * light, 9);
}

void pedalFace(Canvas& g, const PlayingSurface& b, int key, double light, bool hover) {
    const bool black = accidental(key);
    const double x = b.x - b.w * 0.5;
    const double y = b.y - b.h * 0.5 + light * 1.8;
    const int face =
        blend(black ? 0x23302e : 0x566660, 0xffc454, light * 0.85 + (hover ? 0.61 : 0.0));
    g.fillStyle(0x080f0d);
    g.fillRoundRect(x - 1, y - 1.3, b.w + 2, b.h + 6, 3.1);
    g.fillStyle(black ? 0x101716 : 0x303e39);
    g.fillRoundRect(x, y + 3, b.w, b.h, 2.5);
    g.linearGradient(x, y, x, y + b.h, blend(face, 0xc1bba5, 0.23), face);
    g.fillRoundRect(x, y, b.w, b.h, 2.5);
    g.setStroke(black ? 0x727665 : 0xb6c1af, 0.7);
    g.strokeLine(x + 2.4, y + 1, x + b.w - 2.4, y + 1);
    g.fillStyle(light < 0.31 && !hover ? 0xfff0d9 : 0x11221e);
    g.align(TextAlign::Center, TextBaseline::Middle);
    g.boldFont(10.5);
    fillNote(g, key, b.x, b.y + 1);
}

void pairOfMallets(Canvas& g, double x, double y, int ink) {
    g.setStroke(ink, 2.5);
    g.lineCap(LineCap::Round);
    for (int i = 0; i < 2; ++i) {
        const double d = i == 0 ? 1.0 : -1.0;
        g.strokeLine(x + d * 8.8, y + 11, x - d * 9, y - 9);
        g.fillStyle(ink);
        g.fillCircle(x - d * 9, y - 9, 4.7);
    }
    g.setStroke(ink, 1.5);
    for (int i = -1; i < 2; ++i)
        g.strokeLine(x + i * 2.7, y - 6.5, x + i * 4.3, y - 12 + 2 * abs(i));
}

void deskIcon(Canvas& g, int desk, double x, double y, int ink) {
    g.fillStyle(ink);
    g.setStroke(ink, 1.6);
    g.lineCap(LineCap::Round);
    if (desk <= 2) {
        for (int i = 0; i < 5; ++i) {
            const double xx = x - 12.0 + i * 6.0;
            const double yy = 8.0 - 0.85 * i;
            if (desk == 2) {
                g.strokeRoundRect(xx - 1.7, y - yy, 3.4, yy * 2, 0.7);
            } else {
                g.fillRoundRect(xx - 2.0, y - yy, 4.0, yy * 2, 1);
                if (desk == 0) g.fillRoundRect(xx - 1.4, y + yy + 1.5, 2.8, 2.2, 0.65);
            }
        }
        if (desk == 1) g.strokeLine(x - 11, y + 10.4, x + 13, y + 6.8);
    } else if (desk == 3) {
        g.strokeLine(x - 13, y - 8.5, x + 13, y - 8.5);
        for (int i = 0; i < 5; ++i)
            g.fillRoundRect(x - 11.6 + 5 * i, y - 6, 3.1, 16 - 1.8 * i, 0.8);
    } else if (desk == 4) {
        g.beginPath();
        g.ellipse(x, y - 3.5, 12.1, 4.8);
        g.stroke();
        g.beginPath();
        g.moveTo(x - 12, y - 3);
        g.bezierCurveTo(x - 11, y + 12, x + 11, y + 12, x + 12, y - 3);
        g.stroke();
        g.strokeLine(x - 7, y + 1, x - 7, y + 3.4);
        g.strokeLine(x + 7, y + 1, x + 7, y + 3.4);
        g.strokeLine(x, y + 2, x, y + 4.5);
    } else {
        g.strokeLine(x - 12, y - 4, x + 10, y - 9);
        g.strokeLine(x - 11, y - 1, x + 11, y - 6);
        g.fillCircle(x - 2.5, y - 7.4, 2.4);
        g.strokeLine(x - 1, y - 2.5, x + 1.5, y + 8);
        g.strokeLine(x - 6.5, y + 10, x + 9, y + 5.8);
    }
}
