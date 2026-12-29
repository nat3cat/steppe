// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include "gesture.h"

bool hot(int id) { return dragging == id || (dragging < 0 && hover == id); }
void left(Canvas& g) { g.align(TextAlign::Left, TextBaseline::Middle); }
void right(Canvas& g) { g.align(TextAlign::Right, TextBaseline::Middle); }
void centre(Canvas& g) { g.align(TextAlign::Center, TextBaseline::Middle); }

void header(Canvas& g) {
    g.linearGradient(0, 0, 0, 66, 0x1e303f, 0x121e2b);
    g.fillRect(0, 0, 960, 66);
    hairline(g, 0, 960, 65.5, 0x568097, 0.62);
    g.save();
    g.translate(42, 33);
    g.lineCap(LineCap::Round);
    for (int i = 0; i < 6; ++i) {
        g.rotate(pi / 3.0);
        g.setStroke(0xb0e6fa, 1.81);
        g.strokeLine(0, 0, 0, -19);
        g.strokeLine(0, -10, 5.8, -15.8);
        g.strokeLine(0, -10, -5.8, -15.8);
        g.setStroke(0x60abc3, 1.12);
        g.strokeLine(0, -5.2, 6.0, -3.4);
        g.fillStyle(0xe2f6ff);
        g.fillCircle(0, -21, 1.1);
    }
    g.restore();
    g.serifItalicFont(40);
    left(g);
    g.fillStyle(0xe8f5fb);
    g.fillText("Rime", 76, 32);
    g.fillStyle(0x08121f);
    g.fillRoundRect(192, 15, 258, 38, 7);
    g.setStroke(0x354858, 1);
    g.strokeRoundRect(192, 15, 258, 38, 7);
    for (int i = 0; i < 3; ++i) {
        const bool on = pitch.index() == i;
        const double x = 192 + 86 * i;
        if (on || hot(kPitch + i)) {
            g.linearGradient(0, 17, 0, 51, on ? 0x9ed4eb : 0x334456, on ? 0x6cb3d0 : 0x192b3c);
            g.fillRoundRect(x + 2, 17, 82, 34, 5);
        }
        centre(g);
        g.boldFont(13);
        g.fillStyle(on ? 0x0d2637 : 0xc4d9e9);
        g.fillText(i == 0 ? "Tuned" : (i == 1 ? "Natural" : "Fixed"), x + 43, 34);
    }
    g.monoFont(10);
    right(g);
    for (int ch = 0; ch < 2; ++ch) {
        const double y = 24 + ch * 11;
        const double value = ch == 0 ? peakL.value() : peakR.value();
        g.fillStyle(0x9db3c8);
        g.fillText(ch == 0 ? "L" : "R", 483, y + 4);
        for (int i = 0; i < 36; ++i) {
            const double db = -63.0 + 1.78 * i;
            const int colour = i < 29 ? 0xa0e4f9 : (i < 34 ? 0xffc576 : 0xff806c);
            g.fillStyle(value > db ? colour : blend(0x08111d, colour, 0.147));
            g.fillRect(490 + i * 4.11, y, 3, 7);
        }
    }
}

void section(Canvas& g, double x, double y, double end, const char* name) {
    left(g);
    g.boldFont(11.4);
    g.fillStyle(0x89bed6);
    g.fillText(name, x, y);
    hairline(g, x + g.measureText(name) + 11.0, end, y, 0x668da8, 0.49);
}

void symbol(Canvas& g, int which, bool picked) {
    const int line = picked ? 0xffe5ac : 0xabbfcf;
    const int wood = picked ? 0xd99e63 : 0xa57658;
    if (which < 4) {
        const double r = 13.6;
        if (which == 3) {
            g.setStroke(0x7e95b6, 4.73);
            g.strokeCircle(0, 0, r - 2);
            g.setStroke(0xdde6f1, 1.34);
            g.strokeArc(0, 0, r - 2.8, 0.47, 4.91);
        } else {
            g.linearGradient(-11, -10, 11, 10,
                             which == 2 ? 0xc89274 : (which == 0 ? 0xfcd680 : 0x926146),
                             which == 2 ? 0x483233 : (which == 0 ? 0xa45224 : 0x3d2428));
            g.fillCircle(0, 0, r);
            g.setStroke(line, 0.78);
            g.strokeCircle(0, 0, r);
            if (which < 2) {
                for (int k = 0; k < 4; ++k) {
                    g.setStroke(0x7c4839, 0.48);
                    g.strokeCircle(0, 0, 6.3 + 1.6 * k);
                }
                g.radialGradient(-2, -1, 0.6, 6, 0xffda90, 0x925127);
                g.fillCircle(0, 0, which == 0 ? 3.61 : 5.71);
                if (which == 0) {
                    g.fillStyle(0x34201f);
                    g.fillCircle(0, 0, 1.21);
                }
            } else {
                g.setStroke(0x66544c, 1.4);
                g.strokeCircle(0, 0, 10.83);
                for (int i = 0; i < 8; ++i) {
                    g.fillStyle(0xe3edf7);
                    g.fillCircle(12.1 * cos(i * pi * 0.25), 12.1 * sin(i * pi * 0.25), 1.35);
                }
            }
        }
        return;
    }
    g.rotate(-0.79);
    g.lineCap(LineCap::Round);
    if (which == 4) {
        g.setStroke(wood, 1.78);
        g.beginPath();
        g.moveTo(-16, -3);
        g.quadraticCurveTo(4, 0, 17, -4);
        g.lineTo(17, 3);
        g.stroke();
        g.setStroke(line, 1.58);
        g.strokeLine(-14, 3, 17, 3);
        g.fillStyle(0x0a1624);
        g.fillRoundRect(-16, -3, 7, 6, 1.2);
        g.fillStyle(line);
        g.fillCircle(-12, 0, 1.15);
    } else if (which == 6) {
        g.fillStyle(wood);
        g.fillRoundRect(-16, -3, 17, 6, 2.1);
        g.setStroke(line, 1.95);
        g.strokeLine(-4, 0, 6, 0);
        g.strokeLine(6, -9.6, 6, 9.6);
        for (int j = 0; j < 7; ++j) g.strokeLine(6, 3.0 * j - 9.0, 11, 3.0 * j - 9.0);
    } else {
        g.setStroke(wood, 3.39);
        g.strokeLine(-15, 0, 9, 0);
        g.setStroke(line, 1.2);
        g.strokeLine(-1, -1, 9, -1);
        g.radialGradient(8, -1, 1.1, 8, which == 5 ? 0x668f97 : 0xffebc9,
                         which == 5 ? 0x182b33 : 0xac795c);
        g.fillCircle(9, 0, 6.7);
        g.setStroke(line, 0.73);
        g.strokeCircle(9, 0, 6.7);
    }
}

void selectors(Canvas& g) {
    section(g, 21, 88, 169, "SURFACE");
    section(g, 21, 314, 169, "TOOL");
    for (int i = 0; i < 8; ++i) {
        const double y = tag(kSurface + i);
        const bool on = i < 4 ? surface.index() == i : tool.index() == i - 4;
        const bool over = hot(kSurface + i);
        g.linearGradient(0, y, 0, y + 42, on ? 0x304c62 : (over ? 0x283c4c : 0x1c2b3b),
                         on ? 0x223a51 : (over ? 0x19293a : 0x142131));
        g.fillRoundRect(15, y, 157, 42, 5);
        g.setStroke(on ? 0x94cfe6 : (over ? 0x63829b : 0x2d4054), on ? 1.28 : 0.89);
        g.strokeRoundRect(15, y, 157, 42, 5);
        if (on) {
            g.fillStyle(0xc8f0ff);
            g.fillRoundRect(15, y + 8, 2.8, 26, 1.3);
        }
        g.save();
        g.translate(42, y + 21);
        symbol(g, i, on);
        g.restore();
        left(g);
        g.fillStyle(on ? 0xf4faff : 0xd2dfea);
        if (on)
            g.boldFont(14);
        else
            g.font(14);
        const char* title =
            i == 0
                ? "Cymbal"
                : (i == 1
                       ? "Gong"
                       : (i == 2
                              ? "Skin"
                              : (i == 3 ? "Ring"
                                        : (i == 4 ? "Bow"
                                                  : (i == 5 ? "Rubber"
                                                            : (i == 6 ? "Scraper" : "Mallet"))))));
        g.fillText(title, 68, y + 21);
        if (i >= 4) {
            centre(g);
            g.monoFont(10.6);
            g.setStroke(on ? 0x7d9eb6 : 0x455a70, 0.78);
            g.strokeRoundRect(143, y + 12, 17, 18, 3);
            g.fillStyle(on ? 0xcce8f4 : 0x8ca3b6);
            g.fillText(format("%d", i - 3), 151.5, y + 21.5);
        }
    }
}

void sliderBar(Canvas& g, int id) {
    const Param& a = control(id);
    const bool on = active(id);
    const bool over = on && hot(id);
    const double y = row(id);
    const double x = slider(id);
    const double w = spanOf(id);
    const double length = w * a.normalized();
    const double zero = id == kTuning ? 0.5 * w : (id == kOutput ? w * 48.0 / 54.0 : 0.0);
    const int col = id == kPoint ? 0xffcb82 : 0x9ad6ee;
    const int ink = on ? (over ? 0xffffff : 0xdfeaf3) : 0x758596;
    if (over) {
        g.fillStyle(0x31475a);
        g.fillRoundRect(id == kPoint ? 201 : 653, y - 14, id == kPoint ? 431 : 295, 28, 5);
    }
    left(g);
    g.fillStyle(ink);
    g.font(13.3);
    g.fillText(a.name(), id == kPoint ? 211 : 665, y);
    g.fillStyle(0x080e18);
    g.fillRoundRect(x, y - 2.75, w, 5.5, 2.5);
    hairline(g, x + 1, x + w - 1, y + 3.01, 0x6c8598, 0.41);
    g.lineCap(LineCap::Round);
    g.setStroke(on ? col : 0x4c6172, 2.36);
    g.strokeLine(x + zero, y, x + length, y);
    for (int j = 0; j <= 10; ++j) {
        if (id == kTuning && j == 5)
            g.fillStyle(0xb0c0d0);
        else
            g.fillStyle(0x465970);
        g.fillRect(x + 0.1 * w * j, y - 7.5, 0.91, j % 5 == 0 ? 3.47 : 1.98);
    }
    g.fillStyle(0x071118);
    g.fillCircle(x + length, y, 6.6);
    g.linearGradient(x + length, y - 5, x + length, y + 6, on ? 0xffffff : 0xa2aeb4,
                     on ? col : 0x6a7c86);
    g.fillCircle(x + length, y, over ? 5.88 : 5.0);
    right(g);
    g.monoFont(11.9);
    g.fillStyle(on ? col : 0x758596);
    g.fillText(a.text(), id == kPoint ? 625 : 943, y);
}

void knob(Canvas& g, int id) {
    const double x = dial(id), y = 392;
    const Param& a = control(id);
    const int ink = hot(id) ? 0xffffff : 0xefb980;
    g.lineCap(LineCap::Round);
    for (int j = 0; j <= 22; ++j) {
        const double a1 = pi * (0.75 + 1.5 * j / 22.0);
        const double size = j % 11 == 0 ? 4.1 : 2.1;
        g.setStroke(0x62758a, 1);
        g.strokeLine(x + 30.6 * cos(a1), y + 30.6 * sin(a1), x + (30.6 + size) * cos(a1),
                     y + (30.6 + size) * sin(a1));
    }
    g.setStroke(0x030911, 4.9);
    g.strokeArc(x, y, 26.8, 0.75 * pi, 2.25 * pi);
    g.setStroke(ink, 2.89);
    const double angle = g.dialArc(x, y, 26.8, a.normalized(), 0.0);
    g.fillStyle(0x02060e);
    g.fillCircle(x, y + 1.2, 23);
    g.linearGradient(x, y - 22, x, y + 22, 0x577185, 0x152331);
    g.fillCircle(x, y, 22.2);
    g.radialGradient(x - 9, y - 16, 1, 37, 0x344e60, 0x0a1522);
    g.fillCircle(x, y, 20.5);
    g.setStroke(ink, 2.33);
    g.strokeLine(x + 8 * cos(angle), y + 8 * sin(angle), x + 19 * cos(angle), y + 19 * sin(angle));
    centre(g);
    g.font(13.2);
    g.fillStyle(0xd8e6ed);
    g.fillText(a.name(), x, 349);
    g.monoFont(12);
    g.fillStyle(ink);
    g.fillText(a.text(), x, 427);
}

void controls(Canvas& g) {
    section(g, 665, 88, 829, "CONTACT");
    const bool on = active(kReturn);
    const bool back = on && alternate.on();
    right(g);
    g.font(12.4);
    g.fillStyle(on ? (hot(kReturn) ? 0xffffff : 0xc6dbe8) : 0x62758a);
    g.fillText("Return", 895, 88);
    g.fillStyle(back ? 0x70b8d6 : 0x070f18);
    g.fillRoundRect(905, 79, 36, 18, 9);
    g.setStroke(on ? 0x668395 : 0x364a5b, 1);
    g.strokeRoundRect(905, 79, 36, 18, 9);
    g.fillStyle(on ? 0xecf8fc : 0x546a7d);
    g.fillCircle(back ? 932 : 914, 88, 6.2);
    section(g, 665, 323, 941, "RESPONSE");
    hairline(g, 665, 941, 450, 0x53738a, 0.73);
    for (int id = 0; id < kPressure; ++id) {
        if (id >= kFlex && id <= kSpace)
            knob(g, id);
        else
            sliderBar(g, id);
    }
}

void plate(Canvas& g) {
    const int which = surface.index();
    int leading = -1;
    double force = 0.0;
    for (int i = 0; i < kPolyphony; ++i) {
        if (keys[i] / 128 != which || light[i] <= force) continue;
        force = light[i];
        leading = i;
    }
    const double u = 2.0 * point.normalized() - 1.0;
    const double v = 2.0 * pressure.normalized() - 1.0;
    const double x = stampX(u, v);
    const double y = stampY(u, v);
    const double keyY = 480 - 362 * pressure.normalized();
    const bool open = leading >= 0 && force > 0.008;
    const int partial = open ? roundToInt(mode[leading]) : 0;
    g.save();
    g.translate(416, 299);
    Face face;
    face.select(which);
    face.body(g);
    Frost ice;
    ice.order = 3 + (which + partial) % 4;
    ice.radial = which == 2 ? 2 : 3;
    ice.swirl = 0.7 * point + 0.33 * colour;
    ice.level = force;
    ice.imbalance = pressure;
    ice.phase = 0.37 * flex;
    if (open) {
        const int v = kPlot * leading;
        ice.swirl += force * (0.5 * place[leading] + 0.88 * min(1.0, bands[v + 2] + bands[v + 4]));
        ice.phase += force * (0.6 + 1.1 * min(1.0, bands[v] + bands[v + 5]));
        ice.imbalance += min(0.86, bands[v + 1] + bands[v + 7]);
    }
    ice.draw(g, which);
    g.restore();
    g.setStroke(0x8fa5b8, 0.7);
    g.strokeCircle(416, 299, 187.0);
    for (int j = 0; j < 96; ++j) {
        const double a = twoPi * j / 96.0;
        const double r = j % 8 == 0 ? 184.2 : 185.49;
        g.setStroke(j % 8 == 0 ? 0xe8dfc1 : 0x49687f, 0.85);
        g.strokeLine(416 + r * cos(a), 299 + r * sin(a), 416 + 189.1 * cos(a),
                     299 + 189.1 * sin(a));
    }
    const int gold = 0xffcd86;
    g.lineCap(LineCap::Round);
    g.setStroke(0x435669, 3.1);
    g.strokeLine(211, 118, 211, 480);
    g.setStroke(hot(kPressure) ? 0xffffff : gold, 2.35);
    g.strokeLine(211, 480, 211, keyY);
    for (int i = 0; i <= 20; ++i) {
        const double yy = 480 - 362 * i / 20.0;
        g.setStroke(0x526a7d, 1.0);
        g.strokeLine(216, yy, i % 5 == 0 ? 222 : 219, yy);
    }
    g.fillStyle(gold);
    g.fillCircle(211, keyY, 5.1);
    g.setStroke(0x09121e, 1.0);
    g.strokeCircle(211, keyY, 5.9);
    g.globalAlpha(hot(kPlate) ? 0.83 : 0.43);
    g.beginPath();
    g.moveTo(225, keyY);
    for (int k = 0; k <= 20; ++k) {
        const double a = lerp(-1.0, u, k / 20.0);
        g.lineTo(stampX(a, v), stampY(a, v));
    }
    for (int k = 1; k <= 20; ++k) {
        const double b = lerp(v, -1.0, k / 20.0);
        g.lineTo(stampX(u, b), stampY(u, b));
    }
    g.lineTo(slider(kPoint) + spanOf(kPoint) * point.normalized(), 489.0);
    g.setStroke(0x09121e, 2.1);
    g.stroke();
    g.setStroke(0xffde9d, 0.83);
    g.stroke();
    g.globalAlpha(1);
    if (hot(kPlate) && dragging < 0) {
        g.setStroke(0xfcfcff, 1.4);
        g.strokeLine(crossX - 5, crossY, crossX + 5, crossY);
        g.strokeLine(crossX, crossY - 5, crossX, crossY + 5);
    }
    if (open) {
        glow(g, x, y, 25.0 + 11.0 * force, 0xffc061, 0.62 * force, 7);
        g.setStroke(0xfbe4b5, 1.4);
        g.strokeCircle(x, y, 13.0 + 7.0 * force);
    }
    g.fillStyle(0x142131);
    g.fillCircle(x, y, 10.57);
    g.setStroke(0xfff5db, 1.68);
    g.strokeCircle(x, y, 9.4);
    g.fillStyle(0xffc267);
    g.fillCircle(x, y, hot(kPlate) ? 6.31 : 5.4);
    left(g);
    g.font(13.3);
    g.fillStyle(0xdbedf5);
    g.fillText("Pressure", 211, 94);
    g.fillStyle(gold);
    g.monoFont(12);
    g.fillText(pressure.text(), 276, 94);
    right(g);
    g.fillStyle(0xc4dfed);
    if (open)
        g.fillText(format("%.1f Hz", tone[leading]), 625, 94);
    else
        g.fillText("Touch to play", 625, 94);
}
#include "listen.h"

void draw(Canvas& g) {
    g.fillStyle(0x142130);
    g.fillRect(0, 0, 960, 626);
    header(g);
    selectors(g);
    g.fillStyle(0x060d18);
    g.fillRoundRect(189, 73, 454, 455, 10);
    g.radialGradient(416, 295, 114, 306, 0x1a3446, 0x080f1b);
    g.fillRoundRect(191, 75, 450, 451, 8);
    g.setStroke(0x3c5366, 1.0);
    g.strokeRoundRect(189, 73, 454, 455, 10);
    plate(g);
    controls(g);
    listen(g);
}
