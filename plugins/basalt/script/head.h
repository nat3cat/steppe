// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void valueText(Canvas& g, int id, double x, double y, double size, int color) const {
    if (number.field == id && !number.empty()) {
        number.draw(g, x, y, size, color);
        return;
    }
    const double u = control(id).value();
    if (depth(id))
        digits(g, format("%.1f cm", 100. * u), x, y, size, color, TextAlign::Center);
    else if (angle(id))
        digits(g, format("%+.1f°", u), x, y, size, color, TextAlign::Center);
    else if (pct(id))
        digits(g, format("%.1f%%", 100. * u), x, y, size, color, TextAlign::Center);
    else if (id == 3 || id == 7)
        digits(g, format("%.0f Hz", u), x, y, size, color, TextAlign::Center);
    else
        digits(g, format("%+.1f dB", u), x, y, size, color, TextAlign::Center);
}

void segments(Canvas& g, int id, int tone) const {
    const Region& rect = face.box[id];
    const int count = options(id);
    const double w = rect.w / count;
    slab(g, rect.x, rect.y, rect.w, rect.h, 5, well);
    const Array<const char*, 4> heads = {"Line", "Single", "Twin", "Stack"};
    const Array<const char*, 5> listenTo = {"Pair", "A", "B", "Head", "Dry"};
    const Array<const char*, 4> qualityText = {"1×", "2×", "4×", "8×"};
    const Array<const char*, 4> boxes = {"Pocket", "Open", "Closed", "Deep"};
    const Array<const char*, 4> sizes = {"8 IN", "10 IN", "12 IN", "15 IN"};
    const Array<const char*, 3> types = {"Coil", "Ribbon", "Pencil"};
    for (int j = 0; j < count; ++j) {
        const double u = rect.x + w * j;
        const bool over = hover == id && cursorX >= u && cursorX < u + w;
        const bool on = control(id).index() == j;
        const int highlight = id == 27 && (j == 1 || j == 2) ? inkFor(j - 1) : tone;
        const char* label = id == 1    ? heads[j]
                            : id == 11 ? boxes[j]
                            : id == 27 ? listenTo[j]
                            : id == 29 ? qualityText[j]
                                       : types[j];
        if (on || over) slab(g, u + 2, rect.y + 2, w - 4, rect.h - 4, 3, on ? highlight : coat);
        const double cy = rect.centre();
        caption(g, label, u + w * .5, cy - (id == 11 ? 7. : 0.), id == 29 ? 12. : 13.2,
                on     ? well
                : over ? paper
                       : 0xc4cbc6,
                TextAlign::Center);
        if (id == 11)
            digits(g, sizes[j], u + w * .5, cy + 9., 10.8, on ? 0x552b11 : mute, TextAlign::Center);
    }
}
void keyCap(Canvas& g, int id, const char* text, bool on, int color) const {
    const Region& rect = face.box[id];
    slab(g, rect.x, rect.y, rect.w, rect.h, 4, on ? color : hover == id ? iron : coat);
    caption(g, text, rect.mid(), rect.centre(), 13., on ? well : paper, TextAlign::Center);
}

void lid(Canvas& g) const {
    g.fillStyle(well);
    g.fillRect(0, 0, 1136, 66);
    for (int i = 0; i < 5; ++i) {
        const Array<double, 5> height = {17., 28., 37., 23., 13.};
        const double x = 22 + i * 7.5;
        g.fillStyle(i == 2 ? paper : amber);
        g.beginPath();
        g.moveTo(x, 49.);
        g.lineTo(x, 49. - height[i]);
        g.lineTo(x + 5.6, 46. - height[i]);
        g.lineTo(x + 5.6, 46.);
        g.closePath();
        g.fill();
    }
    g.fillStyle(paper);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.serifItalicFont(34);
    g.fillText("Basalt", 67, 30.);
    segments(g, 1, amber);
    segments(g, 27, 0xdab88c);
    segments(g, 29, aqua);
    for (int i = 0; i < 2; ++i) {
        const double x = i ? 929. : 535.;
        line(g, x, 13, x, 49, 1, iron);
    }
    g.linearGradient(0, 63, 0, 207, 0x3d3b37, 0x242422);
    g.fillRect(0, 63, 1136, 144);
    g.save();
    for (int i = 0; i < 70; ++i) {
        const double y = 65. + i * 2.;
        g.globalAlpha(.018 + .016 * cos(i * 9.21));
        line(g, 0, y, 1136, y, 1.25, i % 4 ? 0x060605 : paper);
    }
    g.restore();
    line(g, 0, 63, 1136, 63, 2, 0x7b7061);
    line(g, 0, 206, 1136, 206, 3, 0x171817);
    for (int i = 0; i < 4; ++i) bolt(g, i < 2 ? 12.5 : 1123.5, i % 2 ? 193. : 76., .7 + i * .78);
    for (int j = 0; j < 3; ++j) {
        const double x = j == 0 ? 302. : j == 1 ? 678. : 870.;
        line(g, x, 83, x, 188, 1, 0x595249);
    }
}

void knob(Canvas& g, int id, const char* name) const {
    const Region& b = face.box[id];
    const double x = b.mid(), y = 137., norm = control(id).normalized();
    const double lo = .77 * pi, sweep = 1.46 * pi, a = lo + sweep * norm;
    const bool tone = id >= 5 && id <= 8, lit = hot(id) && active(id);
    if (!active(id)) g.globalAlpha(.42);
    caption(g, name, x, 86, 13.5, lit ? amber : 0xf4dfbc, TextAlign::Center);
    for (int j = 0; j <= 12; ++j) {
        const double angle = lo + sweep * j / 12.;
        const double end = (j % 3 == 0 ? 35. : 32.5);
        line(g, x + 29. * cos(angle), y + 29. * sin(angle), x + end * cos(angle),
             y + end * sin(angle), j % 3 == 0 ? 1.75 : 1., j == 6 && tone ? amber : 0xb6a687);
    }
    g.radialGradient(x, y + 4., 20., 31., 0x11110f, 0x2b2926);
    g.fillCircle(x, y + 4., 30.);
    disk(g, x, y, 26., 0x191918);
    g.linearGradient(x - 4., y - 24., x + 4., y + 26., 0x857b68, 0x151513);
    g.fillCircle(x, y, 24.5);
    for (int j = 0; j < 30; ++j) {
        const double a0 = j * twoPi / 30.;
        line(g, x + 21. * cos(a0), y + 21. * sin(a0), x + 24. * cos(a0), y + 24. * sin(a0), 1.65,
             0x1e1e1b);
    }
    disk(g, x, y, 21.4, 0x151614);
    if (tone)
        g.linearGradient(x - 12, y - 16, x + 13, y + 19, 0xbd9a65, 0x84643f);
    else
        g.linearGradient(x, y - 19, x + 6, y + 19, 0x54554f, 0x2a2927);
    g.fillCircle(x, y, 20.);
    const int ink = tone ? 0x2b1a11 : lit || id == 2 || id == 9 ? amber : paper;
    line(g, x + 4 * cos(a), y + 4 * sin(a), x + 23.5 * cos(a), y + 23.5 * sin(a), 3.2, ink);
    if (lit) slab(g, x - 37, 171., 74, 22., 3, 0x49372a);
    valueText(g, id, x, 182., 12.55, lit ? cream : 0xe7d7ba);
    g.globalAlpha(1.);
}

void voltage(Canvas& g) const {
    const double x = 945.;
    slab(g, 887, 81, 116, 84, 6, 0x605647);
    slab(g, 889, 83, 112, 80, 5, 0x12120f);
    g.linearGradient(x, 86, x, 159, 0x2c2119, 0x6d451e);
    g.fillRoundRect(893, 87, 104, 72, 3);
    g.setStroke(0x935729, .95);
    g.strokeRoundRect(893, 87, 104, 72, 3);
    const double point = clamp(supply.value(), .35, 1.);
    const double y = 181.;
    for (int i = 0; i <= 24; ++i) {
        const double a = -.68 + .0567 * i;
        const double r = i % 6 == 0 ? 66. : 70.;
        line(g, x + r * sin(a), y - r * cos(a), x + 75 * sin(a), y - 75 * cos(a),
             i % 6 == 0 ? 1.5 : 1., i < 6 ? signalRed : 0xf7c279);
    }
    digits(g, "V", x, 97., 11., 0xecc893, TextAlign::Center);
    const double a = -.68 + 1.36 * clamp((point - .4) / .6, 0., 1.);
    line(g, x + 26 * sin(a), y - 26 * cos(a), x + 79 * sin(a), y - 79 * cos(a), 1.95, 0xff8755);
    slab(g, x - 34, 134, 68, 25, 7, 0x2a2019);
    digits(g, format("%.1f%%", point * 100.), x, 146., 13., cream, TextAlign::Center);
    const double db = peak.value();
    caption(g, "PK", 897, 182, 11., 0xdfcba4, TextAlign::Left);
    disk(g, 925., 182., 4.5, db >= 0. ? signalRed : db > -9. ? straw : 0x586354);
    digits(g, db < -96. ? "— dB" : format("%+.1f dB", db), 1001., 182., 12.2,
           db >= 0. ? signalRed : 0xe1d5bb, TextAlign::Right);
}
