// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

PianoKeys keyboard;
PianoKeys mini;
int hover = -1;
int grabbed = -1;
int playing = -1;
int overKey = -1;
int side = 1;
double travel = 0.0;
double keySpeed = 0.0;

void editor(Editor& e) {
    e.size(988, 636);
    e.keyInput();
    mini.lay(21, 88, 242, 746, .60);
    mini.top = 365.;
    mini.bottom = 396.;
    mini.blackLength = 18.;
    keyboard.lay(21, 88, 25, 963, 0.61);
    keyboard.top = 523;
    keyboard.bottom = 624;
    keyboard.blackLength = 62;
}

const Param& parameter(int id) const {
    if (id == 0) return voicing;
    if (id == 1) return touch;
    if (id == 2) return character;
    if (id == 3) return decay;
    if (id == 4) return release;
    if (id == 5) return mechanics;
    if (id == 6) return body;
    if (id == 7) return sympathy;
    if (id == 8) return distance;
    if (id == 9) return width;
    if (id == 10) return room;
    if (id == 11) return level;
    if (id == 12) return tuning;
    if (id == 13) return stretch;
    if (id == 14) return soft;
    if (id == 15) return sostenuto;
    if (id == 16) return sustain;
    if (id == 32) return preparation;
    if (id == 33) return prepPoint;
    if (id == 34) return prepDepth;
    if (id == 35) return lowKey;
    if (id == 36) return highKey;
    return piano;
}

double dialX(int i) const { return (i < 6 ? 60.0 : 832.0) + 96 * (i % 2); }
double dialY(int i) const { return 139.0 + 110 * ((i % 6) / 2); }
double badgeX(int i) const { return 220.0 + i * 184; }
double pedalX(int i) const { return 292.0 + i * 144; }
double micX(int direction) const { return 494.0 + direction * (25 + 182 * width.normalized()); }
double micY() const { return 344.0 - 197 * distance.normalized(); }

#include "workshop_input.h"

int hit(const Pointer& p) const {
    for (int i = 0; i < 3; ++i) {
        if (p.over(badgeX(i), 13, 180, 53)) return 20 + i;
        if (p.over(pedalX(i) - 9, 435, 136, 75)) return 14 + i;
    }
    for (int i = 0; i < 12; ++i)
        if (p.over(dialX(i) - 45, dialY(i) - 39, 90, 104)) return i;
    if (p.over(16, 438, 90, 70)) return 12;
    if (p.over(114, 438, 92, 70)) return 13;
    if (p.over(783, 437, 194, 39)) return p.x() < 855 ? 38 : 39;
    if (p.over(218, 94, 552, 322)) return workbench() ? workshopHit(p) : 30;
    if (workbench() && preparation.index() && p.shift() && keyboard.at(p.x(), p.y()) >= 0)
        return 37;
    if (keyboard.at(p.x(), p.y()) >= 0) return 31;
    return -1;
}

void play(int index, double velocity) {
    if (index == playing) return;
    if (playing >= 0) playNote(playing + 21, 0.0, false);
    playing = index;
    if (index >= 0) playNote(index + 21, velocity, true);
}

void pointer(const Pointer& p) {
    const auto event = p.action();
    if (event == PointerAction::Leave) {
        hover = -1;
        overKey = -1;
        return;
    }
    if (event == PointerAction::Key) {
        workshopKeys(p);
        return;
    }
    if (event == PointerAction::Blur) {
        play(-1, 0.);
        hover = grabbed = tab = overKey = -1;
        return;
    }
    if (event == PointerAction::Press || event == PointerAction::Wheel) tab = -1;
    hover = hit(p);
    overKey = keyboard.at(p.x(), p.y());
    if (overKey >= 0) keySpeed = keyboard.velocity(overKey, p.y());
    if (event == PointerAction::Release) {
        if (grabbed == 31) play(-1, 0.0);
        if ((grabbed == 14 || grabbed == 16) && travel < 2.0) {
            const Param& pedal = parameter(grabbed);
            pedal.editNormalized(pedal.normalized() > 0.05 ? 0.0 : 1.0);
        }
        grabbed = -1;
        return;
    }
    if (event == PointerAction::Wheel && hover >= 0) {
        if (hover == 31 || hover == 37 || hover == 38 || hover == 39) return;
        if (hover >= 40) {
            preparation.edit(preparation.index() + (p.wheel() < 0. ? 1 : -1));
            return;
        }
        if (hover >= 33) {
            adjust(hover, p.wheel(), p.shift());
            return;
        }
        if (hover >= 20 && hover < 23) {
            piano.edit(piano.index() + (p.wheel() < 0.0 ? 1 : -1));
            return;
        }
        if (hover == 15) {
            sostenuto.editNormalized(p.wheel() > 0 ? 1.0 : 0.0);
            return;
        }
        const Param& dial = parameter(hover == 30 ? 8 : hover);
        const double fine = p.shift() ? 0.1 : 1.0;
        if (hover == 12)
            dial.edit(dial.value() + p.wheel() * 0.5 * fine);
        else
            dial.editNormalized(dial.normalized() + 0.025 * p.wheel() * fine);
        return;
    }
    if (event == PointerAction::Press) {
        grabbed = hover;
        travel = 0;
        if (grabbed < 0) return;
        if (grabbed >= 33) {
            benchPress(p);
        } else if (grabbed == 31) {
            play(overKey, keySpeed);
        } else if (grabbed == 30) {
            side = p.x() > 494 ? 1 : -1;
            if (p.doubleClick()) {
                distance.reset();
                width.reset();
                grabbed = -1;
            } else if (!p.over(micX(side) - 28, micY() - 40, 56, 83)) {
                distance.editNormalized((344 - p.y()) / 197);
                width.editNormalized((abs(p.x() - 494) - 25) / 182);
            }
        } else if (grabbed >= 20) {
            piano.edit(grabbed - 20);
            grabbed = -1;
        } else if (p.doubleClick()) {
            parameter(grabbed).reset();
            grabbed = -1;
        } else if (grabbed == 15) {
            sostenuto.editNormalized(sostenuto.on() ? 0 : 1);
        }
        return;
    }
    if (event != PointerAction::Drag || grabbed < 0) return;
    const double scale = p.shift() ? 0.14 : 1.0;
    travel += abs(p.dx()) + abs(p.dy());
    if (grabbed >= 33) {
        benchDrag(p);
    } else if (grabbed == 31) {
        play(overKey, keySpeed);
    } else if (grabbed == 30) {
        distance.editNormalized(distance.normalized() - scale * p.dy() / 197);
        width.editNormalized(width.normalized() + scale * side * p.dx() / 182);
    } else if (grabbed != 15) {
        const Param& dial = parameter(grabbed);
        const double range = grabbed >= 14 ? 92 : 172;
        dial.editNormalized(dial.normalized() + scale * (p.dx() - p.dy()) / range);
    }
}

bool active(int id) const { return grabbed == id || (grabbed < 0 && (hover == id || tab == id)); }

void line(Canvas& g, int colour, double weight, double x, double y, double u, double v) {
    g.setStroke(colour, weight);
    g.strokeLine(x, y, u, v);
}

void textAt(Canvas& g, const char* label, double x, double y, int colour) {
    g.fillStyle(colour);
    g.fillText(label, x, y);
}

void mark(Canvas& g) {
    g.save();
    g.translate(47, 40);
    g.setStroke(0xE8BD80, 1.6);
    g.lineCap(LineCap::Round);
    g.beginPath();
    g.moveTo(-14, 19);
    g.bezierCurveTo(-19, 3, -13, -12, 11, -20);
    g.bezierCurveTo(20, -4, 10, 15, -14, 19);
    g.closePath();
    g.stroke();
    for (int j = 0; j < 5; ++j) {
        const double x = j * 5 - 10;
        const double r = abs(x) * 0.47;
        line(g, 0xE8BD80, 1.25, x, -12.2 - x * 0.55 + r, x, 12.2 - x * 0.55 - r);
    }
    line(g, 0xE8BD80, 1.7, -17.5, 23, 10, -14);
    g.restore();
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.serifFont(39);
    textAt(g, "Linden", 80, 42, 0x040C0D);
    textAt(g, "Linden", 80, 40.5, 0xF6E5BF);
}

void silhouette(Canvas& g, int which, double x, double y, int colour) {
    g.save();
    g.translate(x, y);
    g.fillStyle(colour);
    if (which == 0) {
        g.beginPath();
        g.moveTo(-20, -2);
        g.lineTo(19, -2);
        g.bezierCurveTo(18, 1, 15, 1, 11, 1);
        g.bezierCurveTo(7, 1, 4, 4, -6, 4);
        g.lineTo(-21, 4);
        g.closePath();
        g.fill();
        line(g, colour, 2.1, -18, -10.4, 18, -3);
        line(g, colour, 1.4, -12, -8, -8, -2);
        line(g, colour, 2.6, -16, 3, -16, 13);
        line(g, colour, 2.4, 13, 0, 13, 13);
        line(g, colour, 1.4, -6, 4, -5, 10);
        line(g, colour, 1.2, -9, 10, -3, 10);
    } else {
        const double height = which == 1 ? 13 : 9;
        g.fillRoundRect(-15, -height, 30, height + 10, 1.1);
        g.fillRect(-17, -height - 1.5, 34, 1.5);
        g.fillRect(-18, -1, 36, 2.7);
        g.fillRect(-15, 9, 2.6, 4);
        g.fillRect(12.4, 9, 2.6, 4);
        const int ink = piano.index() == which ? 0xE3BD83 : 0x263433;
        g.fillStyle(ink);
        g.fillRect(-15.4, -2, 30.8, 3.1);
        g.fillRoundRect(-11.9, 2.8, 23.8, 6.3, 0.8);
        if (which == 1) {
            g.fillRoundRect(-13, -11.8, 26, 7.9, 1.5);
            g.fillStyle(colour);
            g.fillRoundRect(-11.6, -10.6, 23.2, 5.5, 1.4);
        } else {
            g.fillRect(-11, -6, 22, 0.9);
        }
        for (int j = 0; j < 10; ++j)
            line(g, colour, 1.05, -13.6 + 3 * j, -1.8, -13.6 + 3 * j, 0.32);
        for (int j = 0; j < 3; ++j) line(g, colour, 1.35, -3.4 + 3.4 * j, 9, -3.4 + 3.4 * j, 6.65);
    }
    g.restore();
}

void badge(Canvas& g, int which) {
    const bool chosen = piano.index() == which;
    const bool hot = active(20 + which) || (chosen && active(17));
    const double x = badgeX(which);
    g.fillStyle(0x071211);
    g.fillRoundRect(x, 15, 180, 52, 6);
    g.linearGradient(x, 15, x, 64, chosen ? 0xEFD09A : (hot ? 0x425451 : 0x344644),
                     chosen ? 0xC9995B : (hot ? 0x2D403C : 0x202E2E));
    g.fillRoundRect(x + 1, 16, 178, 48, 5);
    g.setStroke(chosen ? 0xFFE2A8 : 0x50625D, 0.8);
    g.strokeRoundRect(x + 2, 16.5, 176, 46.5, 4.4);
    if (chosen) {
        g.setStroke(hot ? 0xFFFBDC : 0xAD8149, hot ? 1.7 : .75);
        g.strokeRoundRect(x + 5, 19, 170, 42, 3.2);
    }
    const int ink = chosen ? 0x302415 : (hot ? 0xFFF2CE : 0xD1D6C8);
    silhouette(g, which, x + 32, 39.5, ink);
    g.boldFont(13.1);
    g.align(TextAlign::Center, TextBaseline::Middle);
    const Array<const char*, 3> names = {"Grand", "Old upright", "Studio upright"};
    textAt(g, names[which], x + 111, 40.5, ink);
}

void meters(Canvas& g) {
    g.monoFont(10.4);
    g.align(TextAlign::Center, TextBaseline::Middle);
    const double x = 811;
    for (int j = 0; j < 2; ++j) {
        const double y = 33.5 + j * 13;
        textAt(g, j == 0 ? "L" : "R", x - 14, y, 0xCFD6C8);
        const double value = j == 0 ? peakLeft.value() : peakRight.value();
        g.fillStyle(0x091414);
        g.fillRoundRect(x - 2, y - 4.5, 148.5, 9, 2);
        for (int i = 0; i < 29; ++i) {
            const double db = (i - 28) * 1.5;
            const int low = i < 23 ? 0x31483F : (i < 28 ? 0x574C35 : 0x623931);
            const int high = i < 23 ? 0x86D8BB : (i < 28 ? 0xF7C375 : 0xFA8062);
            g.fillStyle(value >= db ? high : low);
            g.fillRect(x + 5 * i, y - 3, 3.5, 6);
        }
    }
    g.monoFont(9.1);
    for (int i = 0; i < 4; ++i)
        textAt(g, format("%.0f", -36.0 + 12 * i), x + 21 + i * 40, 61.5, 0x96AAA4);
}

void top(Canvas& g) {
    g.linearGradient(0, 0, 0, 80, 0x293C39, 0x152423);
    g.fillRect(0, 0, 988, 80);
    line(g, 0x536059, 1, 0, 0.5, 988, 0.5);
    line(g, 0x080F0F, 2, 0, 79, 988, 79);
    line(g, 0x7D7254, 1, 0, 80.5, 988, 80.5);
    mark(g);
    for (int i = 0; i < 3; ++i) badge(g, i);
    meters(g);
}

void dial(Canvas& g, int i) {
    const Param& control = parameter(i);
    const double x = dialX(i);
    const double y = dialY(i);
    const bool hot = active(i) || ((i == 8 || i == 9) && active(30));
    const int light = hot ? 0xFFF2C6 : (i < 6 ? 0xE7B874 : 0x8ED4C2);
    const double pos = control.normalized();
    const double zero = i < 2 ? 0.5 : 0.0;
    for (int j = 0; j < 13; ++j) {
        const double a = pi * (0.75 + j * 0.125);
        const double length = j % 3 == 0 ? 35 : 33;
        line(g, j % 3 == 0 ? 0x94A49B : 0x536A64, 1, x + 31.3 * cos(a), y + 31.3 * sin(a),
             x + length * cos(a), y + length * sin(a));
    }
    g.lineCap(LineCap::Round);
    g.setStroke(0x061210, 4.3);
    g.strokeArc(x, y, 28.3, 0.75 * pi, 2.25 * pi);
    g.setStroke(0x475B54, 2.2);
    g.strokeArc(x, y, 28.3, 0.75 * pi, 2.25 * pi);
    g.setStroke(light, 2.6);
    const double a = g.dialArc(x, y, 28.3, pos, zero);
    g.radialGradient(x, y + 5, 16, 30, 0x010605, 0x152624);
    g.fillCircle(x, y + 4, 26);
    g.linearGradient(x, y - 24, x, y + 24, 0x44544D, 0x030706);
    g.fillCircle(x, y, 24.3);
    g.linearGradient(x, y - 23, x, y + 21, 0xDDC99E, 0x715537);
    g.fillCircle(x, y - 1, 22.3);
    g.radialGradient(x - 8, y - 15, 0.5, 36, 0x55605A, 0x172222);
    g.fillCircle(x, y - 1.8, 20.9);
    g.setStroke(0x67716A, 0.75);
    g.strokeArc(x, y - 1.8, 19.5, pi * 1.06, pi * 1.85);
    line(g, 0x0C1717, 4.3, x + 8 * cos(a), y - 1.8 + 8 * sin(a), x + 19 * cos(a),
         y - 1.8 + 19 * sin(a));
    line(g, light, 2.4, x + 8 * cos(a), y - 1.8 + 8 * sin(a), x + 19 * cos(a),
         y - 1.8 + 19 * sin(a));
    g.lineCap(LineCap::Butt);
    g.align(TextAlign::Center, TextBaseline::Middle);
    g.boldFont(12.5);
    textAt(g, control.name(), x, y + 39, hot ? 0xFFF5DF : 0xE5E6D9);
    g.monoFont(11.7);
    textAt(g, control.text(), x, y + 55.5, light);
}

void tuningRoll(Canvas& g, int i) {
    const Param& dial = parameter(12 + i);
    const double x = 62 + i * 98;
    const bool hot = active(12 + i);
    g.align(TextAlign::Center, TextBaseline::Middle);
    g.boldFont(11.3);
    textAt(g, dial.name(), x, 450, hot ? 0xFFF1CA : 0xD5D9CE);
    g.fillStyle(0x0C1717);
    g.fillRoundRect(x - 43, 460, 86, 36, 5);
    g.setStroke(0x43534B, 0.9);
    g.strokeRoundRect(x - 43, 460, 86, 36, 5);
    g.monoFont(12.5);
    textAt(g, i == 0 ? format("%.1f Hz", tuning.value()) : dial.text(), x, 475,
           hot ? 0xFFF2C6 : 0xE8C58D);
    const double end = dial.normalized() * 72;
    for (int j = 0; j < 19; ++j) {
        const double u = x - 36 + j * 4;
        line(g, j * 4 <= end ? 0xD6AF6C : 0x49584E, 1.1, u, 488, u, j % 3 == 0 ? 493 : 491);
    }
}

void pedal(Canvas& g, int i) {
    const Param& p = parameter(14 + i);
    const double x = pedalX(i);
    const double foot = i == 1 ? (feet[i] > .5 ? 1.0 : 0.0) : feet[i];
    const double norm = max(p.normalized(), foot);
    const bool midi = foot > p.normalized();
    const bool hot = active(14 + i);
    const bool on = norm > 0.001;
    g.save();
    g.translate(x + 22, 446);
    g.fillStyle(0x0A1111);
    g.fillRoundRect(-23, -2, 46, 55, 8);
    g.setStroke(hot ? 0xD2B581 : 0x586058, 0.95);
    g.strokeRoundRect(-23, -2, 46, 55, 8);
    g.translate(0, 5 + 7 * norm);
    g.scale(1, 1 - 0.16 * norm);
    g.linearGradient(-10, 0, 10, 0, 0x735334, 0xC89F60);
    g.fillRoundRect(-9.5, -4, 19, 26, 2);
    for (int j = 0; j < 2; ++j) {
        g.translate(0, j == 0 ? 3 : -4);
        if (j == 0)
            g.fillStyle(0x644022);
        else
            g.linearGradient(-8, 7, 7, 46, on ? 0xFFDB8A : 0xEDD09A, on ? 0xD39339 : 0xAC7741);
        g.beginPath();
        g.moveTo(-10, 5);
        g.bezierCurveTo(-12, 16, -16, 24, -16, 34);
        g.bezierCurveTo(-16, 45, 16, 45, 16, 34);
        g.bezierCurveTo(16, 24, 12, 16, 10, 5);
        g.quadraticCurveTo(0, 0, -10, 5);
        g.closePath();
        g.fill();
        g.setStroke(j == 0 ? 0x4B351E : 0xEBCB8B, 1.15);
        g.stroke();
    }
    g.setStroke(0xF9DB9F, 1.3);
    g.beginPath();
    g.moveTo(-9, 7);
    g.quadraticCurveTo(-15, 31, -12, 36);
    g.stroke();
    for (int j = 0; j < 3; ++j) {
        const double v = 23 + 4 * j;
        line(g, 0x95632D, 0.95, -8, v, 8, v);
        line(g, 0xE3BC74, 0.95, -8, v + 1.1, 8, v + 1.1);
    }
    g.restore();
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.boldFont(12.6);
    textAt(g, p.name(), x + 55, 460, hot ? 0xFFF1C7 : 0xE5E6D9);
    g.fillStyle(0x0D1D1A);
    g.fillCircle(x + 59.5, 482, 4.8);
    g.fillStyle(on ? 0x96E9C9 : 0x4F7165);
    g.fillCircle(x + 59.5, 482, 3.1);
    g.monoFont(11.7);
    textAt(g, midi ? (i == 1 ? "CC66" : format("%.0f %% MIDI", foot * 100.0)) : p.text(), x + 70,
           482,
           midi ? 0xF4CB8B
           : on ? 0xA6E4C8
                : 0x9AAF9F);
}

#include "workshop.h"

void detail(Canvas& g) {
    viewTabs(g);
    g.align(TextAlign::Center, TextBaseline::Middle);
    const int focus = grabbed >= 0 ? grabbed : (tab >= 0 ? tab : hover);
    const Array<const char*, 17> hints = {"Soft to hard felt",
                                          "Light to heavy keys",
                                          "Unison spread and drift",
                                          "Ring before damping",
                                          "Time under the damper",
                                          "Keys and pedal noise",
                                          "Wood and bridge",
                                          "Open strings",
                                          "Hammers to room",
                                          "Mono to wide stereo",
                                          "Early and late reflections",
                                          "Microphone output",
                                          "Concert pitch",
                                          "Octave tuning",
                                          "Click or drag for depth",
                                          "Hold these notes only",
                                          "Click or drag for depth"};
    g.font(11.6);
    const int ink = 0xC3D4C8;
    if (focus >= 0 && focus < 17) {
        textAt(g, hints[focus], 880., 492., ink);
    } else if (overKey >= 0) {
        g.monoFont(12.);
        keyLabel(g, overKey + 21, 828., 492., 0xF2CB8C);
        textAt(g, format("Velocity %.0f", 127. * keySpeed), 851., 492., ink);
    } else if (workbench()) {
        const char* advice = "1–5 choose a preparation";
        if (focus == 35 || focus == 36)
            advice = "Double click for all keys";
        else if (focus == 33)
            advice = "Hold Shift to avoid snapping";
        else if (focus == 34)
            advice = "Set the pressure or mass";
        else if (preparation.index() > 0)
            advice = "Arrows move and apply weight";
        textAt(g, advice, 880., 492., ink);
    } else {
        textAt(g, "Drag either mic to place it", 880., 492., ink);
    }
}

void rail(Canvas& g) {
    g.linearGradient(0, 431, 0, 515, 0x30403B, 0x152321);
    g.fillRect(0, 431, 988, 84);
    line(g, 0x071512, 1.5, 0, 431, 988, 431);
    line(g, 0x596359, 1, 0, 432.5, 988, 432.5);
    line(g, 0x627064, 0.9, 219.5, 444, 219.5, 499);
    line(g, 0x627064, 0.9, 768.5, 444, 768.5, 499);
    for (int i = 0; i < 2; ++i) tuningRoll(g, i);
    for (int i = 0; i < 3; ++i) pedal(g, i);
    detail(g);
}

void keybed(Canvas& g) {
    g.fillStyle(0x121512);
    g.fillRect(0, 514, 988, 122);
    g.linearGradient(0, 513, 0, 523, 0x401710, 0xAA4633);
    g.fillRect(24, 513, 940, 10);
    if (preparation.index() > 0) {
        const int low = roundToInt(lowKey.value()), high = roundToInt(highKey.value());
        const double left = keyboard.left[min(low, high) - 21],
                     right = keyboard.right[max(low, high) - 21];
        g.linearGradient(0., 514., 0., 522., 0x39604E, 0x97DAC1);
        g.fillRect(left, 514., right - left, 8.);
    }
    g.align(TextAlign::Center, TextBaseline::Middle);
    g.monoFont(9.8);
    for (int i = 0; i < 88; ++i) {
        if (keyboard.black[i]) continue;
        const double x = keyboard.left[i];
        const double w = keyboard.right[i] - x;
        const bool held = down[i] > 0.0 || playing == i;
        const bool hot = overKey == i;
        const double front = held ? 620 : 616;
        g.linearGradient(0, front, 0, 623, held ? 0x678E76 : 0x4d4c46, held ? 0x416E5F : 0x37332f);
        g.fillRoundRect(x + 0.55, 603, w - 1.1, 20, 2.1);
        g.linearGradient(0, 523, 0, 599, held ? 0x4e7e6a : 0x544e47,
                         held ? 0x8bd3b6 : (hot ? 0xd6af73 : 0x706959));
        g.fillRoundRect(x + 0.55, 522.5, w - 1.1, front - 522.5, 1.7);
        line(g, held ? 0xCEFFE2 : 0x9b9583, 0.82, x + 1.6, 534, x + 1.6, front - 2);
        line(g, held ? 0x86B48F : 0x4e493e, 0.83, x + w - 1.4, 534, x + w - 1.4, front - 2);
        if ((i + 21) % 12 == 0)
            textAt(g, format("C%.0f", 1.0 * ((i + 21) / 12 - 1)), x + w * 0.5, front - 10,
                   held || hot ? 0x1d241e : 0xfff1d9);
        if (energy[i] > 0.01) {
            g.globalAlpha(energy[i]);
            g.fillStyle(0xC98840);
            g.fillRoundRect(x + 2.1, front - 4.8, w - 4.2, 3, 1.1);
            g.globalAlpha(1);
        }
    }
    g.globalAlpha(0.33);
    g.linearGradient(0, 523, 0, 538, 0x1A110E, 0x5d5341);
    g.fillRect(25, 523, 938, 15);
    g.globalAlpha(1);
    for (int i = 0; i < 88; ++i) {
        if (!keyboard.black[i]) continue;
        const double x = keyboard.left[i];
        const double w = keyboard.right[i] - x;
        const bool held = down[i] > 0.0 || playing == i;
        const bool hot = overKey == i;
        const double tip = held ? 583 : 579;
        g.globalAlpha(0.34);
        g.fillStyle(0x342919);
        g.fillRoundRect(x - 1, 523, w + 4.7, 66, 2.9);
        g.globalAlpha(1);
        g.fillStyle(held ? 0x214D40 : 0x080A0A);
        g.fillRoundRect(x, 521.5, w, 63.5, 1.7);
        g.linearGradient(x, tip - 10, x + w, tip - 6, held ? 0x539982 : (hot ? 0x846A47 : 0x303531),
                         held ? 0x1D4437 : 0x101717);
        g.fillRoundRect(x + 0.9, 522, w - 1.8, tip - 522, 1.2);
        line(g, held ? 0x9DE8BF : 0x6D6B60, 0.73, x + 1.7, 524, x + 1.7, tip - 1.5);
        line(g, energy[i] > 0.03 ? 0xEAB875 : 0x6C6D5F, 1.15, x + 1.8, tip - 0.5, x + w - 1.8,
             tip - 0.5);
    }
    for (int i = 0; i < 2; ++i) {
        const double x = i == 0 ? 0 : 964;
        g.linearGradient(x, 0, x + 24, 0, 0x101B1A, 0x293832);
        g.fillRect(x, 514, 24, 111);
        line(g, 0x6E6450, 1.1, x + 3, 520, x + 3, 621);
        line(g, 0x060E0E, 2, x + 21.5, 517, x + 21.5, 625);
    }
    g.linearGradient(0, 625, 0, 636, 0x33403A, 0x101A18);
    g.fillRect(0, 625, 988, 11);
    line(g, 0x887357, 1.1, 0, 626, 988, 626);
}

#include "cutaway.h"

void draw(Canvas& g) {
    g.linearGradient(0, 78, 0, 435, 0x233531, 0x142422);
    g.fillRect(0, 0, 988, 636);
    top(g);
    if (workbench())
        workshop(g);
    else
        cutaway(g);
    for (int i = 0; i < 12; ++i) dial(g, i);
    rail(g);
    keybed(g);
}
