// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

constexpr int ivory = 0xF5EDD8;
constexpr int sage = 0xBED1C3;
constexpr int dim = 0x8DA79B;
constexpr int gold = 0xF7C77B;
constexpr int straw = 0xFFE4A4;
constexpr int pitchBlack = 0x0B1716;
constexpr int edging = 0x3B534A;

constexpr int cPart = 1;
constexpr int cSize = 2;
constexpr int cStroke = 3;
constexpr int cDynamics = 4;
constexpr int cContact = 5;
constexpr int cAttack = 6;
constexpr int cRelease = 7;
constexpr int cRosin = 8;
constexpr int cVelocity = 9;
constexpr int cLegato = 10;
constexpr int cShift = 11;
constexpr int cVibrato = 12;
constexpr int cSpeed = 13;
constexpr int cBow = 14;
constexpr int cScatter = 15;
constexpr int cRoom = 16;
constexpr int cWidth = 17;
constexpr int cBend = 18;
constexpr int cOutput = 19;
constexpr int cFace = 20;
constexpr int cKeys = 21;
constexpr int cRing = 22;
constexpr int lowKey = 24;

void partLabel(Canvas& g, int index, double x, double y) {
    const Array<const char*, 5> names = {"Full strings", "Violin", "Viola", "Cello", "Bass"};
    g.fillText(names[index], x, y);
}

void strokeLabel(Canvas& g, int index, double x, double y) {
    const Array<const char*, 4> names = {"Arco", "Pizzicato", "Spiccato", "Tremolo"};
    g.fillText(names[index], x, y);
}

void leafMark(Canvas& g) {
    g.save();
    g.translate(36, 31);
    g.lineCap(LineCap::Round);
    for (int side = -1; side <= 1; side += 2) {
        g.save();
        g.scale(side, 1);
        for (int i = 0; i < 3; ++i) {
            g.setStroke(i == 0 ? straw : gold, 1.45);
            g.beginPath();
            g.moveTo(1.8 + 3.9 * i, 18 - 1.9 * i);
            g.bezierCurveTo(1.3 + 3.1 * i, 2, 14.9 + 2.0 * i, 0, 15.9 + 1.8 * i, -18 + 7.4 * i);
            g.quadraticCurveTo(8 + 4.4 * i, -15 + 7.4 * i, 2 + i * 3.6, -6 + 7.6 * i);
            g.stroke();
        }
        g.restore();
    }
    g.fillStyle(straw);
    g.beginPath();
    g.moveTo(0, -21);
    g.bezierCurveTo(-4, -15, -3, -11, 0, -7);
    g.bezierCurveTo(3, -11, 4, -15, 0, -21);
    g.fill();
    g.restore();
}

void marque(Canvas& g) {
    g.linearGradient(0, 0, 0, 65, 0x233D34, 0x152A24);
    g.fillRect(0, 0, 968, 65);
    g.setStroke(0x455B49, 1);
    g.strokeLine(0, 64.5, 968, 64.5);
    leafMark(g);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.serifFont(32);
    g.fillStyle(ivory);
    g.fillText("Canopy", 66, 24);
    g.monoFont(10.5);
    g.fillStyle(sage);
    g.fillText("ORCHESTRAL STRINGS", 67, 49);
}

void strokeMark(Canvas& g, int index, double x, double y, int ink) {
    g.save();
    g.translate(x, y);
    g.setStroke(ink, 1.65);
    g.fillStyle(ink);
    g.lineJoin(LineJoin::Round);
    g.lineCap(LineCap::Round);
    if (index == kArco) {
        g.beginPath();
        g.moveTo(-13, 7);
        g.lineTo(-13, -6);
        g.lineTo(13, -6);
        g.lineTo(13, 7);
        g.stroke();
        g.fillRect(-13, -6, 26, 3.3);
    } else if (index == kPizz) {
        g.strokeLine(-13, 5, 13, 5);
        g.strokeLine(-9, 5, 3, -4);
        g.strokeLine(3, -4, 9, 5);
        g.fillCircle(3.0, -5.5, 3.2);
    } else if (index == kSpic) {
        for (int i = -1; i <= 1; ++i) g.fillCircle(13 * i, 5, 2.15);
        for (int i = -1; i <= 0; ++i) {
            const int l = i * 13;
            g.beginPath();
            g.moveTo(l + 1, 0.5);
            g.quadraticCurveTo(l + 6.5, -12.0, l + 12, 0.5);
            g.stroke();
        }
    } else {
        for (int i = -1; i <= 1; ++i) {
            g.setStroke(ink, 2.6);
            g.strokeLine(i * 8 - 3.5, 6, i * 8 + 3.5, -6);
        }
    }
    g.restore();
}

int choiceCount(int id) {
    if (id == cPart) return 5;
    return id == cStroke ? 4 : 3;
}

double tabX(int id) {
    if (id == cPart) return 210;
    return id == cStroke ? 457 : 122;
}

double tabWidth(int id) {
    if (id == cPart) return 95;
    return id == cStroke ? 124 : 103;
}

double tabY(int id) {
    if (id == cPart) return 15;
    return id == cStroke ? 78 : 359;
}

double tabHeight(int id) {
    if (id == cPart) return 35;
    return id == cStroke ? 59 : 32;
}

void tabs(Canvas& g, int id, int value, int over, bool focus) {
    const double x = tabX(id);
    const double y = tabY(id);
    const double w = tabWidth(id);
    const double h = tabHeight(id);
    const int count = choiceCount(id);
    g.fillStyle(pitchBlack);
    g.fillRoundRect(x - 1, y - 1, w * count + 2, h + 2, 6);
    g.setStroke(focus ? gold : edging, 1);
    g.strokeRoundRect(x - 1.5, y - 1.5, w * count + 3, h + 3, 6.5);
    g.align(TextAlign::Center, TextBaseline::Middle);
    for (int i = 0; i < count; ++i) {
        const bool selected = value == i;
        const double l = x + w * i;
        const double cx = l + 0.5 * w;
        if (selected) {
            g.linearGradient(0, y, 0, y + h, 0xe6b76f, 0xc98c46);
            g.fillRoundRect(l + 0.8, y + 0.8, w - 1.6, h - 1.6, 4.6);
        } else if (over == i) {
            g.fillStyle(0x2D453E);
            g.fillRoundRect(l + 1, y + 1, w - 2, h - 2, 4.5);
        } else if (i > 0 && i - 1 != value && i - 1 != over) {
            g.setStroke(0x2C423B, 1);
            g.strokeLine(l + 0.5, y + 8, l + 0.5, y + h - 8);
        }
        const int ink = selected ? 0x2B2015 : (over == i ? ivory : sage);
        g.fillStyle(ink);
        if (selected)
            g.boldFont(13);
        else
            g.font(13);
        if (id == cStroke) {
            strokeMark(g, i, cx, y + 18, ink);
            strokeLabel(g, i, cx, y + 41);
        } else if (id == cPart) {
            partLabel(g, i, cx, y + 0.5 * h);
        } else {
            g.fillText(i == 0 ? "Solo" : (i == 1 ? "Desk" : "Section"), cx, y + 0.5 * h);
        }
    }
}

double dialX(int id) {
    if (id == cOutput) return 922;
    if (id >= cRoom) return 806 + 98 * (id - cRoom);
    if (id >= cVibrato) return 62 + 94 * (id - cVibrato);
    return 519 + 123 * (id - cAttack);
}

double dialY(int id) {
    if (id == cOutput) return 27;
    return id >= cVibrato ? 466 : 298;
}

bool isDial(int id) {
    return id == cOutput || (id >= cVibrato && id <= cWidth) || (id >= cAttack && id <= cVelocity);
}

void knob(Canvas& g, int id, const Param& knobParam, bool bright, bool enabled) {
    const bool compact = id == cOutput;
    const double x = dialX(id);
    const double y = dialY(id);
    const double radius = compact ? 17 : 21;
    const double value = knobParam.normalized();
    g.save();
    g.translate(x, y);
    if (!enabled) g.globalAlpha(0.41);
    g.align(TextAlign::Center, TextBaseline::Middle);
    if (!compact) {
        g.font(13);
        g.fillStyle(bright ? straw : ivory);
        g.fillText(knobParam.name(), 0, -37);
    }
    g.fillStyle(0x0A1714);
    g.fillCircle(0, 2.4, radius + 2);
    g.setStroke(0x53675E, 2.6);
    g.lineCap(LineCap::Round);
    const double track = radius + 4.6;
    g.dialArc(0, 0, track, 1, 0);
    g.setStroke(bright ? straw : gold, 2.8);
    const double pointer = g.dialArc(0, 0, track, value, 0);
    g.linearGradient(-3, -radius, 3, radius, bright ? 0xD5C696 : 0x8C9F8F, 0x1A2A23);
    g.fillCircle(0, 0, radius);
    g.radialGradient(-3.5, -radius * 0.9, 1, radius * 1.96, bright ? 0x526156 : 0x3A4C42, 0x12211D);
    g.fillCircle(0, 0, radius - 1.25);
    g.setStroke(0x24312B, 1.2);
    g.strokeCircle(0, 0, radius - 3.1);
    g.save();
    g.rotate(pointer);
    g.setStroke(0x15201A, 4.0);
    g.strokeLine(radius * 0.32, 0, radius - 1, 0);
    g.setStroke(straw, 2.3);
    g.strokeLine(radius * 0.32, 0, radius - 1, 0);
    g.restore();
    g.monoFont(compact ? 11.5 : 12.5);
    g.fillStyle(bright ? straw : gold);
    g.fillText(knobParam.text(), 0, compact ? 26.5 : 34);
    g.restore();
}

double railStart(int id) { return id == cShift ? 670 : 561; }

double railSpan(int id) { return id == cShift ? 181 : 302; }

double railY(int id) {
    if (id == cShift) return 375;
    return id == cDynamics ? 166 : 218;
}

bool isRail(int id) { return id == cDynamics || id == cContact || id == cShift; }

void rail(Canvas& g, int id, const Param& param, bool bright, bool enabled) {
    const bool sliding = id == cShift;
    const double l = railStart(id);
    const double w = railSpan(id);
    const double y = railY(id);
    const double amount = w * param.normalized();
    g.save();
    if (!enabled) g.globalAlpha(0.41);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.font(13.5);
    g.fillStyle(bright ? straw : ivory);
    g.fillText(param.name(), sliding ? 614 : 471, y);
    g.textAlign(TextAlign::Right);
    g.monoFont(13);
    g.fillStyle(bright ? straw : gold);
    g.fillText(param.text(), 939, y);
    g.fillStyle(0x465C50);
    g.fillRoundRect(l - 2, y - 3.5, w + 4, 8.5, 4);
    g.fillStyle(0x091612);
    g.fillRoundRect(l - 2, y - 4, w + 4, 8, 4);
    g.linearGradient(l, y, l + w, y, 0xA86A35, gold);
    g.fillRoundRect(l, y - 2, max(2.0, amount), 4, 2);
    g.fillStyle(pitchBlack);
    g.fillRoundRect(l + amount - 6, y - 10, 12, 21, 4);
    g.linearGradient(0, y - 9, 0, y + 9, 0xFFF3CF, bright ? 0xEDC883 : 0xC18A47);
    g.fillRoundRect(l + amount - 5, y - 9, 10, 18, 3);
    g.setStroke(0x91653B, 1);
    g.strokeLine(l + amount - 2.5, y, l + amount + 2.5, y);
    if (!sliding) {
        g.fillStyle(dim);
        if (id == cDynamics)
            g.serifItalicFont(15);
        else
            g.font(11.5);
        g.fillText(id == cDynamics ? "ff" : "Bridge", l + w, y + 17);
        g.textAlign(TextAlign::Left);
        g.fillText(id == cDynamics ? "pp" : "Fingerboard", l, y + 17);
    }
    g.restore();
}

void legatoSwitch(Canvas& g, bool value, bool bright, bool enabled) {
    g.save();
    if (!enabled) g.globalAlpha(0.41);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.font(13.5);
    g.fillStyle(bright ? straw : ivory);
    g.fillText("Legato", 471, 375);
    g.fillStyle(value ? 0x96643B : pitchBlack);
    g.fillRoundRect(530, 365, 37, 20, 10);
    g.setStroke(bright ? straw : (value ? gold : 0x51695F), 1);
    g.strokeRoundRect(530.5, 365.5, 36, 19, 9.5);
    g.fillStyle(value ? straw : sage);
    g.fillCircle(value ? 557 : 540, 375, 6.5);
    g.restore();
}

// Keep the pending number local until Enter or Tab. Hosts only see the
// final value of a typed edit, including a leading minus or decimal point.
struct NumberEntry {
    int style = 0;
    int control = 0;
    int value = 0;
    int digits = 0;
    int places = -1;
    bool negative = false;
    bool active = false;

    bool percentage() const {
        if (control == cAttack) return style == kPizz;
        if (control == cRelease) return style == kSpic;
        return control == cDynamics || control == cContact || control == cRosin ||
               control == cVelocity || control == cScatter || control == cRoom || control == cWidth;
    }

    double number() const {
        const double scale = places == 1 ? 0.1 : (places == 2 ? 0.01 : (places == 3 ? 0.001 : 1.0));
        return value * scale * (negative ? -1.0 : 1.0);
    }

    bool read(const Pointer& p, int id, int stroke, const Param& target) {
        const bool decimal = p.key(".") || p.key(",");
        const bool sign = id == cOutput && (p.key("-") || p.key("+"));
        const bool digit = p.digit() >= 0;
        if (!active && !decimal && !sign && !digit) return false;
        if (!active) {
            style = stroke;
            control = id;
            value = 0;
            digits = 0;
            places = -1;
            negative = false;
            active = true;
        }
        if (digit) {
            if (places < 3 && digits < 7) {
                value = value * 10 + p.digit();
                ++digits;
                if (places >= 0) ++places;
            }
        } else if (decimal) {
            if (places == -1) places = 0;
        } else if (sign) {
            negative = p.key("-");
        } else if (p.key("Backspace")) {
            if (places == 0)
                places = -1;
            else if (digits > 0) {
                value = value / 10;
                --digits;
                if (places > 0) --places;
            } else
                active = false;
        } else if (p.key("Enter") || p.key("Tab")) {
            const double scale =
                control == cBow && style == kArco ? 1000.0 : (percentage() ? 0.01 : 1.0);
            if (digits > 0) target.edit(number() * scale);
            active = false;
            return p.key("Enter");
        } else if (p.key("Escape")) {
            active = false;
        } else {
            active = false;
            return false;
        }
        return true;
    }

    void show(Canvas& g, const Param& target) const {
        g.fillText(target.name(), 17, 623);
        g.fillStyle(pitchBlack);
        g.fillRoundRect(105, 613, 115, 20, 3);
        g.monoFont(12);
        g.fillStyle(straw);
        if (digits == 0 && negative && places < 0)
            g.fillText("-", 114, 623);
        else if (places < 0)
            g.fillText(format("%.0f", number()), 114, 623);
        else if (places == 0)
            g.fillText(format("%.0f.", number()), 114, 623);
        else if (places == 1)
            g.fillText(format("%.1f", number()), 114, 623);
        else if (places == 2)
            g.fillText(format("%.2f", number()), 114, 623);
        else
            g.fillText(format("%.3f", number()), 114, 623);
        if (percentage())
            g.fillText("%", 230, 623);
        else if (control == cVibrato)
            g.fillText("ct", 230, 623);
        else if (control == cSpeed || (control == cBow && style == kTrem))
            g.fillText("Hz", 230, 623);
        else if (control == cBow)
            g.fillText("s", 230, 623);
        else if (control == cBend)
            g.fillText("st", 230, 623);
        else if (control == cOutput)
            g.fillText("dB", 230, 623);
        else
            g.fillText("ms", 230, 623);
        g.font(11.5);
        g.fillStyle(sage);
        g.fillText("Enter applies the value. Escape cancels.", 286, 623);
    }
};
