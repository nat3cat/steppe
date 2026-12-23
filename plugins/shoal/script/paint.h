// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void button(Canvas& g, int id, const char* label, bool on) const {
    const Cell& b = desk.box[id];
    const bool dark = id < 10 || id >= 44;
    const bool hot = hover == id && enabled(id);
    int accent = dark ? coral : brick;
    if (id == 11) accent = 0xb32e23;
    if (id == 12) accent = brass;
    const int colourOff = dark ? (hot ? 0x514e45 : 0x373630) : (hot ? 0xf8efd8 : 0xd5cbbc);
    card(g, b.x, b.y, b.w, b.h, 4, on ? accent : colourOff);
    const int text = on            ? (dark || id == 12 ? ink : paper)
                     : dark        ? paper
                     : enabled(id) ? ink
                                   : smoke;
    caption(g, label, b.mid(), b.centre(), 11.5, text, TextAlign::Center);
}
void cellText(Canvas& g, int id, double x, double y, int color, double size,
              TextAlign align) const {
    const Param& p = setting(id, current);
    if (value.field == id) {
        value.draw(g, x, y, size, color);
    } else if (id >= 34 && id <= 36) {
        g.align(align, TextBaseline::Middle);
        g.monoFont(size);
        g.fillStyle(color);
        fillNote(g, p.index(), x, y);
    } else if (id == 13) {
        digits(g, p.index() == 0 ? "Main" : format("P%d", p.index()), x, y, size, color, align);
    } else if (id == 27) {
        digits(g, format("%+.2f st", p.value()), x, y, size, color, align);
    } else if (id == 5) {
        digits(g, format("%+.2f oct", p.value()), x, y, size, color, align);
    } else if (id == 28 && p.value() >= 21999.99) {
        digits(g, "Open", x, y, size, color, align);
    } else if ((id == 32 || id == 42 || id == 43) && p.value() == 0.0) {
        digits(g, "Off", x, y, size, color, align);
    } else if (id >= 20 && id <= 23) {
        digits(g, format("%.2f%%", p.value() * 100), x, y, size, color, align);
    } else {
        digits(g, p.text(), x, y, size, color, align);
    }
}
void field(Canvas& g, int id, const char* name) const {
    const Cell& b = desk.box[id];
    const bool dark = id <= 8;
    const bool live = enabled(id);
    const bool lit = hover == id && live;
    const int backing = dark ? (lit ? 0x48473f : 0x32312d)
                             : (lit    ? 0xffffff
                                : live ? paper
                                       : 0xddd6c9);
    card(g, b.x, b.y, b.w, b.h, 4, backing);
    if (focus == id) rim(g, b.x + .5, b.y + .5, b.w - 1, b.h - 1, 4, dark ? coral : brick, 1.2);
    const int color = dark ? paper : live ? rust : smoke;
    if (dark) {
        caption(g, name, b.mid(), b.y + 10, 10.25, letter, TextAlign::Center);
        cellText(g, id, b.mid(), b.y + 27, color, 12.5, TextAlign::Center);
    } else if (value.field == id) {
        value.draw(g, b.mid(), b.centre(), 12, color);
    } else {
        caption(g, name, b.x + 7, b.centre(), 11, live ? ink : smoke, TextAlign::Left);
        cellText(g, id, b.x + b.w - 7, b.centre(), color, (id >= 20 && id <= 24) ? 10.5 : 12.0,
                 TextAlign::Right);
    }
}
void wheel(Canvas& g, int id, const char* name) const {
    const Cell& b = desk.box[id];
    const Param& p = setting(id, current);
    const double x = b.mid(), y = b.y + 41;
    caption(g, name, x, b.y + 6.5, 12, ink, TextAlign::Center);
    const double angle = pi * (.77 + 1.46 * p.normalized());
    const double from = id == 26 || id == 27 ? 1.5 * pi : .77 * pi;
    const int accent = hover == id ? brick : id == 28 ? 0x207761 : rust;
    g.beginPath();
    g.arc(x, y, 25, .77 * pi, 2.23 * pi);
    g.setStroke(hair, 3.0);
    g.stroke();
    if (abs(angle - from) > .002) {
        g.beginPath();
        g.arc(x, y, 25, min(angle, from), max(angle, from));
        g.setStroke(accent, 3.1);
        g.stroke();
    }
    for (int j = 0; j <= 12; ++j) {
        const double a = pi * (.77 + 1.46 * j / 12.0);
        line(g, x + 27 * cos(a), y + 27 * sin(a), x + (j % 3 == 0 ? 31 : 29) * cos(a),
             y + (j % 3 == 0 ? 31 : 29) * sin(a), .85, smoke);
    }
    g.fillStyle(hair);
    g.fillCircle(x + 1, y + 2.75, 21.5);
    g.fillStyle(0x121311);
    g.fillCircle(x, y, 21);
    g.radialGradient(x - 5, y - 11, 1, 33, 0x56564f, 0x20201d);
    g.fillCircle(x, y - .8, 19.8);
    g.setStroke(0x141514, 1.25);
    g.strokeCircle(x, y - .35, 15.4);
    line(g, x + 6 * cos(angle), y + 6 * sin(angle), x + 19 * cos(angle), y + 19 * sin(angle), 3.15,
         0xfff0cd);
    if (focus == id) card(g, b.x + 4, b.y + 67, b.w - 8, 19, 4, paper);
    cellText(g, id, x, b.y + 77, accent, 12, TextAlign::Center);
}
void logo(Canvas& g) const {
    // Three fish in a common current.
    for (int i = 0; i < 3; ++i) {
        const double x = 23 + (i == 1 ? 7 : 0), y = 18 + i * 12;
        const int hue = i == 0 ? coral : i == 1 ? corn : sea;
        g.fillStyle(hue);
        g.beginPath();
        g.moveTo(x, y);
        g.quadraticCurveTo(x + 13, y - 11, x + 29, y);
        g.quadraticCurveTo(x + 13, y + 11, x, y);
        g.closePath();
        g.fill();
        triangle(g, x + .5, y, x - 7, y - 4.8, x - 7, y + 4.8, hue);
        g.fillStyle(ink);
        g.fillCircle(x + 21, y - .3, 1.32);
    }
    g.fillStyle(paper);
    g.serifFont(33);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.fillText("Shoal", 70, 30);
}
void header(Canvas& g) const {
    card(g, 0, 0, 1152, 61, 0, face);
    logo(g);
    button(g, 1, order.index() == 0 ? "Cycle" : "Shuffle", order.index() == 1);
    field(g, 2, "Transpose");
    field(g, 3, "Bend");
    field(g, 4, "Scatter");
    field(g, 5, "Brightness");
    field(g, 6, "Choke time");
    button(g, 7, "Mirror pairs", mirror.on());
    field(g, 8, "Output");
    // The signal meters can be still while a mix automation lane is
    // moving. Leave the gain itself visible, with a mark at unity.
    const Cell& fader = desk.box[8];
    const double left = fader.x + kFaderInset, y = fader.y + fader.h - 3;
    const double length = fader.w - 2 * kFaderInset;
    const double position = length * output.normalized();
    const double unity = length * kUnity;
    g.fillStyle(0x534f46);
    g.fillRect(left, y, length, 2);
    g.fillStyle(sea);
    g.fillRect(left, y, min(position, unity), 2);
    if (position > unity) {
        g.fillStyle(coral);
        g.fillRect(left + unity, y, position - unity, 2);
    }
    g.fillStyle(letter);
    g.fillRect(left + unity, y - 2, 1, 4);
    g.fillStyle(paper);
    g.fillRoundRect(left + position - 2, y - 2, 4, 5, 1);
    for (int i = 0; i < 2; ++i) {
        const double db = gainToDb(i == 0 ? peakL.get() : peakR.get());
        for (int k = 0; k < 16; ++k) {
            g.fillStyle(db >= -45 + k * 3 ? (k < 13 ? sea : k < 15 ? brass : coral) : 0x46473d);
            g.fillRect(1039 + i * 16, 48 - 2.37 * k, 12, 1.7);
        }
    }
    button(g, 9, guide ? "Close" : "Help", guide);
}
void controls(Canvas& g) const {
    const Zone& z = zones[current];
    const Cell& b = desk.box[10];
    card(g, b.x, b.y, b.w, b.h, 4, colour(current));
    digits(g, format("%02d", current + 1), b.x + 8, b.centre(), 11.5, ink, TextAlign::Left);
    caption(g, z.role.text(), b.x + 33, b.centre(), 13, ink, TextAlign::Left);
    triangle(g, b.x + b.w - 18, b.centre() - 2, b.x + b.w - 10, b.centre() - 2, b.x + b.w - 14,
             b.centre() + 3, ink);
    button(g, 11, "M", z.monitor.index() == 0);
    button(g, 12, "S", z.monitor.index() == 2);
    field(g, 13, "Send");
    button(g, 14, "Invert", z.invert.on());
    button(g, 15, "Reverse", z.reverse.on());
    field(g, 20, "In");
    field(g, 21, "Out");
    field(g, 22, "A");
    field(g, 23, "B");
    field(g, 24, "Join");
    const Cell& gate = desk.box[18];
    card(g, gate.x, gate.y, gate.w, gate.h, 4, 0xd5cbbc);
    const Array<const char*, 4> names = {"Shot", "Gate", "Repeat", "Return"};
    for (int i = 0; i < 4; ++i) {
        const double x = gate.x + i * gate.w * .25;
        const bool on = i == z.mode.index();
        if (on) card(g, x + 1, gate.y + 1, gate.w * .25 - 2, gate.h - 2, 4, face);
        caption(g, names[i], x + .125 * gate.w, gate.centre(), 11.5, on ? paper : ink,
                TextAlign::Center);
    }
    button(g, 16, "Snap", snap.on());
    button(g, 19, "Match", false);
    button(g, 17, "Auto tune", false);
    wheel(g, 25, "Level");
    wheel(g, 26, "Pan");
    wheel(g, 27, "Tune");
    wheel(g, 28, "Shade");
    wheel(g, 29, "Velocity");
    field(g, 30, "Delay");
    field(g, 31, "Attack");
    field(g, 32, "Decay");
    field(g, 33, "Release");
    line(g, 633, 420, 1135, 420, 1, hair);
    field(g, 34, "Root");
    field(g, 35, "Low");
    field(g, 36, "High");
    field(g, 37, "Fade");
    field(g, 38, "Track");
    field(g, 39, "Soft");
    field(g, 40, "Loud");
    field(g, 41, "Blend");
    field(g, 42, "Cycle");
    field(g, 43, "Choke");
}
