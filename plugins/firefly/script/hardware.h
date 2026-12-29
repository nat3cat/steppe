// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

double dialX(int id) {
    if (id < 6) return 281.5 + 83.0 * id;
    return 386.0 + 98.0 * (id - 6) + 8.0 * ((id - 6) / 2);
}

double dialY(int id) { return id < 6 ? 92.0 : 257.0; }

void ribs(Canvas& g, double r, double turn, int count, bool dark) {
    g.save();
    g.lineCap(LineCap::Butt);
    g.globalAlpha(0.56);
    for (int j = 0; j < count; ++j) {
        const double a = twoPi * j / count + turn;
        g.setStroke(dark ? 0x030403 : 0x694723, 1.3);
        graduation(g, 0, 0, a, r - 5.0, r - 0.4);
        g.setStroke(dark ? 0x68685d : 0xfff6d8, 0.9);
        graduation(g, 0, 0, a + 0.046, r - 4.5, r - 0.4);
    }
    g.restore();
}

void knob(Canvas& g, int id, const Param& param, bool hover, bool enabled) {
    const bool trimDial = id < 6;
    const bool master = id == 11;
    const double radius = trimDial ? 22.5 : 30.5;
    const double turn = pi * (0.74 + 1.52 * param.normalized());
    g.save();
    g.translate(dialX(id), dialY(id));
    centre(g);
    const int ink = !enabled ? 0xa9a58b : hover ? kHoney : kIvory;
    g.fillStyle(ink);
    g.boldFont(trimDial ? 13.0 : 13.5);
    g.fillText(param.name(), trimDial ? -0.5 : 0.0, trimDial ? -51.0 : -58.0);
    const int ticks = trimDial ? 20 : 30;
    for (int j = 0; j <= ticks; ++j) {
        const double a = pi * (0.74 + 1.52 * j / ticks);
        const bool large = j % 5 == 0;
        g.setStroke(large ? ink : trimDial ? 0xb2cdbc : 0xb5ae93, large ? 1.55 : 0.95);
        graduation(g, 0, 0, a, radius + 5.8, radius + (large ? 11.2 : 8.5));
    }
    g.fillStyle(0x060805);
    g.globalAlpha(0.25);
    g.fillCircle(1.6, 5.5, radius + 3.9);
    g.globalAlpha(0.5);
    g.fillCircle(0.9, 3.0, radius + 2.5);
    g.globalAlpha(1);
    g.fillCircle(0.0, 0.5, radius + 1.9);
    g.setStroke(hover ? 0xf2bc69 : 0x6d6855, 1.1);
    g.strokeCircle(0, 0, radius + 1.7);
    g.linearGradient(0, -radius, 0, radius,
                     trimDial ? 0x454944
                     : master ? 0xf89845
                              : 0xd9b174,
                     trimDial ? 0x121311
                     : master ? 0x92421d
                              : 0x876843);
    g.fillCircle(0, 0, radius);
    ribs(g, radius, turn, trimDial ? 35 : 43, trimDial);
    if (trimDial) {
        g.radialGradient(-6, -6, 4.0, radius, 0x4b4c43, 0x151915);
        g.fillCircle(0, -1.0, radius - 3);
        g.setStroke(0x070906, 0.85);
        g.strokeCircle(0.0, -1.0, radius - 4.8);
        g.linearGradient(-8, -12, 6, 11, 0xc9ad75, 0x8d754c);
        g.fillCircle(0, -1.2, radius - 6.5);
        g.setStroke(0xd6b77c, 0.9);
        g.strokeCircle(0, -1.2, radius - 7.0);
        g.linearGradient(-12.0, -10.0, 10.0, 12.0, 0xd7bb82, 0x93764a);
        g.fillCircle(0, -1.2, radius - 8.4);
    } else {
        g.linearGradient(0, -radius, 0, radius, master ? 0xffb655 : 0xdbbc83,
                         master ? 0xd4642a : 0x947042);
        g.fillCircle(0.0, -1.7, radius - 3.8);
        g.setStroke(master ? 0xffd586 : 0xdbbc83, 1.3);
        g.strokeArc(0, -1.7, radius - 4.5, -2.85, -0.44);
        g.setStroke(master ? 0xb85527 : 0x886437, 0.9);
        g.strokeCircle(0, -1.7, radius - 6.3);
        g.radialGradient(-9.0, -11.0, 3, 33, master ? 0xfdaa50 : 0xe3c58b,
                         master ? 0xdf6c2d : 0xb19260);
        g.fillCircle(0, -1.7, radius - 7.0);
    }
    g.lineCap(LineCap::Round);
    g.setStroke(trimDial ? 0xffffdf : 0x8b6e44, trimDial ? 3.0 : 4.1);
    graduation(g, 0.0, -1.45, turn, radius * 0.35, radius - 2.5);
    g.setStroke(0x25251e, trimDial ? 2.1 : 3.1);
    graduation(g, 0.0, -1.1, turn, radius * 0.34, radius - 2.25);
    if (trimDial) {
        g.setStroke(0xfff0bd, 2.25);
        graduation(g, 0.0, -1.1, turn, radius - 5.8, radius - 1.5);
    }
    g.fillStyle(!enabled ? 0xa9a58b : hover ? 0xffda85 : trimDial ? 0xf3e6bd : 0xe3c28a);
    g.monoFont(12.5);
    g.fillText(param.text(), trimDial ? -0.5 : 0.0, trimDial ? 49.0 : 56.5);
    g.restore();
}

void jewel(Canvas& g, double x, double y, double amount) {
    const double strength = clamp(amount, 0.0, 1.0);
    g.fillStyle(0x12120d);
    g.fillCircle(x, y + 1.0, 5);
    g.setStroke(0x958267, 0.85);
    g.strokeCircle(x, y, 4.7);
    g.radialGradient(x - 1.6, y - 1.9, 0.0, 4.0, 0xb87d3f, 0x4f2613);
    g.fillCircle(x, y, 3.6);
    glow(g, x, y, 14.0, 0xff9e26, strength * 0.70, 19);
    g.globalAlpha(strength);
    g.fillStyle(0xffdf67);
    g.fillCircle(x, y, 3.7);
    g.globalAlpha(0.73);
    g.fillStyle(kIvory);
    g.fillEllipse(x - 1.15, y - 1.6, 1.1, 0.76);
    g.globalAlpha(1.0);
}

void emblem(Canvas& g, int kind, int color) {
    g.save();
    g.lineCap(LineCap::Round);
    g.lineJoin(LineJoin::Round);
    g.setStroke(color, 1.5);
    g.fillStyle(color);
    if (kind == kGrand) {
        for (int j = 0; j < 3; ++j) {
            const double at = j * 6.0 - 6.0;
            g.strokeLine(-14.0, at, 14.0, at);
            g.fillCircle(-14.0, at, 1.8);
            g.fillCircle(14.0, at, 1.8);
        }
        g.setStroke(color, 2.25);
        g.strokeLine(7, -10, 4, 10);
    } else {
        g.fillRoundRect(-15, -6, 5.5, 14, 1);
        if (kind == kHammer) {
            g.strokeLine(-11, 1, 15, 1);
            g.strokeLine(-4, 11.5, 9, 6.5);
            g.fillRoundRect(5.0, 3.8, 8.5, 5.6, 1.7);
            g.setStroke(color, 1.4);
            g.strokeLine(4.0, -7.0, 14.0, -7.0);
            g.strokeLine(4.0, -7.0, 4.0, -2.5);
            g.strokeLine(14.0, -7.0, 14.0, -2.5);
        } else {
            g.beginPath();
            g.moveTo(-10, 2);
            g.quadraticCurveTo(1, 2, 14, -5);
            g.stroke();
            g.fillRoundRect(3, -10, 11, 5.4, 1.8);
            g.strokeLine(-7, -10, 9, -9);
            g.setStroke(color, 1.0);
            g.strokeLine(5, 5, 13, 4);
            g.strokeLine(5, 8, 13, 7);
            g.strokeLine(5, 11, 13, 10);
        }
    }
    g.restore();
}

void selector(Canvas& g, int kind, bool chosen, bool hot) {
    const double x = 53.0 + 70.0 * kind;
    const double top = chosen ? 231.0 : 219.0;
    const double mid = x + 34;
    g.fillStyle(0x0b0c09);
    g.fillRoundRect(x, 217, 68, 80, 4);
    g.linearGradient(x, top, x, 297, chosen ? 0xb76125 : 0x817458, chosen ? 0xf7a346 : 0x373427);
    g.fillRoundRect(x + 1.0, top, 66.0, 296 - top, 3.0);
    g.linearGradient(x, top, x, 288, chosen ? 0xe78032 : 0x58564b, chosen ? 0xffb657 : 0x35352d);
    g.fillRoundRect(x + 2.2, top + 1.1, 63.6, 285.6 - top, 2.4);
    g.setStroke(hot ? 0xfff8da : chosen ? 0xcf7130 : 0x817859, hot ? 1.5 : 0.8);
    g.strokeRoundRect(x + 2.5, top + 1.7, 63.0, 285.0 - top, 2.2);
    hairline(g, x + 3.5, x + 64.5, 286.2, 0x8e8068, 0.78);
    g.save();
    g.translate(mid, top + 19);
    const int text = chosen ? kInk : kIvory;
    emblem(g, kind, text);
    g.restore();
    centre(g);
    g.fillStyle(text);
    g.boldFont(11.7);
    g.fillText(kind == kHammer  ? "Strike"
               : kind == kPluck ? "Pluck"
                                : "Grand",
               mid, chosen ? 273 : 266);
    for (int j = 0; j < 2; ++j) hairline(g, x + 10, x + 58, 290.2 + 2.4 * j, 0x1c1c17, 0.68);
    if (chosen) {
        g.fillStyle(0x653517);
        g.fillRoundRect(mid - 18, 219, 36, 7, 3.2);
        g.fillStyle(0xffad39);
        for (int j = 0; j < 15; ++j) {
            const double r = j * 0.83;
            g.globalAlpha(0.013);
            g.fillRoundRect(mid - 15 - r, 220 - r, 30 + r * 2, 5 + r * 2, 2.1 + r);
        }
        g.globalAlpha(1.0);
        g.linearGradient(0, 220, 0, 225, 0xffa332, 0xffe67f);
        g.fillRoundRect(mid - 15, 220.5, 30, 4, 1.8);
    }
}

void switchBank(Canvas& g, const Param& mechanism, const Param& pedal, int hot) {
    centre(g);
    g.fillStyle(kIvory);
    g.boldFont(13.5);
    g.fillText(mechanism.name(), 157, 199);
    g.fillText(pedal.name(), 302, 199);
    hairline(g, 52, 110, 199, 0xf3db9f, 0.5);
    hairline(g, 204, 262, 199, 0xf3db9f, 0.5);
    g.fillStyle(0x110f0c);
    g.fillRoundRect(49, 213, 216, 88, 7);
    g.setStroke(0x746648, 1);
    g.strokeRoundRect(49.5, 213.5, 215, 87, 6.5);
    for (int j = 0; j < 3; ++j) selector(g, j, mechanism.index() == j, hot == 12 + j);
    g.fillStyle(0xe3c28a);
    g.monoFont(11.0);
    g.fillText(mechanism.text(), 157, 313.5);

    const bool down = pedal.on();
    const double x = 302.0;
    const double y = down ? 239.0 : 271.0;
    g.fillStyle(0x11120e);
    g.fillRoundRect(x - 18.5, 229.0, 37, 57, 6);
    g.setStroke(hot == 15 ? kHoney : 0x918262, 1.0);
    g.strokeRoundRect(x - 18.5, 229.0, 37, 57, 6);
    g.linearGradient(x - 11, 0, x + 11, 0, 0x090a07, 0x34312b);
    g.fillRoundRect(x - 12, 233, 24, 47, 5);
    g.fillStyle(0x10110e);
    g.fillRoundRect(x - 15, y - 6, 30, 20, 4);
    g.linearGradient(0, y - 9, 0, y + 8, 0xffefd0, 0x958262);
    g.fillRoundRect(x - 15, y - 9, 30, 19, 3.5);
    hairline(g, x - 13, x + 13, y - 6, 0xffffe6, 0.88);
    hairline(g, x - 12, x + 12, y + 4, 0x534834, 0.75);
    jewel(g, x, 218.5, down ? 1.0 : 0.0);
    g.fillStyle(down ? kHoney : 0xe3c28a);
    g.fillText(pedal.text(), x, 313.5);
}
