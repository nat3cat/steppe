// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

constexpr int kGold = 0xF1C987;
constexpr int kSea = 0x80DACC;
constexpr int kPaper = 0xF3EBD9;
constexpr int kCaption = 0xB7C8C1;
constexpr int kLine = 0x384745;

void plume(Canvas& g) {
    g.lineCap(LineCap::Round);
    for (int j = 0; j < 4; ++j) {
        const double x = 26.0 + 3.5 * j;
        const double y = 29.0 + 5.5 * j;
        g.setStroke(j == 3 ? kSea : kGold, 2.2 - 0.25 * j);
        g.beginPath();
        g.moveTo(x, y);
        g.bezierCurveTo(x + 12, y - 12, 55.0 - 4.0 * j, y + 15, 68.0 - 2.7 * j, 19.0 + j * 9.0);
        g.stroke();
    }
    g.fillStyle(kPaper);
    g.serifFont(31);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.fillText("Zephyr", 78, 33.8);
}

void meterPair(Canvas& g, double left, double right) {
    g.monoFont(10);
    g.align(TextAlign::Center, TextBaseline::Middle);
    for (int row = 0; row < 2; ++row) {
        const double y = 26.0 + 15.0 * row;
        const double db = row == 0 ? left : right;
        g.fillStyle(kCaption);
        g.fillText(row == 0 ? "L" : "R", 818, y);
        for (int j = 0; j < 29; ++j) {
            const double pos = 829.0 + j * 5.0;
            const int ink = j > 26 ? 0xF39A78 : (j > 21 ? kGold : kSea);
            const double threshold = -56.0 + j * 2.0;
            g.fillStyle(db > threshold ? ink : blend(0x1A2625, ink, 0.15));
            g.fillRoundRect(pos, y - 3.0, 3.5, 6.0, 0.8);
        }
    }
}

void backdrop(Canvas& g, int family, double breath, double registerHeight) {
    const Array<int, 5> tints = {0x286F69, 0x375E82, 0x805439, 0x864757, 0x536C42};
    const int pigment = tints[family];
    const int light = blend(pigment, 0xFDE7B6, 0.45);
    g.save();
    g.clip(0, 66, 1000, 173);
    g.radialGradient(535, 107, 8, 555, blend(pigment, light, breath * 0.21), 0x0E2123);
    g.fillRect(0, 66, 1000, 173);
    g.linearGradient(0, 82, 0, 239, 0x162020, 0x071612);
    g.globalAlpha(0.28);
    g.fillRect(0, 66, 1000, 173);
    // The two crests part as the pipe fills. Their position follows
    // the highest pressure fingering on the keyboard.
    const double turn = 440.0 + 220.0 * (registerHeight - 0.5) * breath;
    for (int j = 0; j < 36; ++j) {
        const double u = j / 35.0;
        const double h = 66.0 * u + breath * (18.0 * u - 3.0);
        g.globalAlpha(0.09 + (1.0 - u) * 0.16);
        g.setStroke(j % 6 == 0 ? kGold : light, j % 6 == 0 ? 1.05 : 0.67);
        g.beginPath();
        g.moveTo(-1.0, 161.0 - 42.0 * u);
        g.bezierCurveTo(147.0, 252.0 - 62.0 * u, turn - 180.0, 21.0 + h, turn, 118.0 + h);
        g.bezierCurveTo(turn + 193.0, 223.0 + h, 868.0, 51.0 - h, 1001.0, 124.0 + 1.4 * h);
        g.stroke();
    }
    g.fillStyle(kPaper);
    for (int j = 0; j < 175; ++j) {
        const double u = grainAt(j * 3);
        const double y = 76.0 + 156.0 * grainAt(j * 3 + 2);
        const double size = grainAt(j * 3 + 1);
        g.globalAlpha(0.07 + size * 0.27);
        g.fillCircle(1000.0 * u, y - 8.0 * size * breath, 0.28 + size * size * 0.81);
    }
    g.fillStyle(0x020D0E);
    for (int j = 0; j < 7; ++j) {
        g.globalAlpha(0.067);
        g.fillEllipse(505, 172, (family == kPiccolo ? 325 : 430) - 6 * j, 34 - j * 3);
    }
    g.globalAlpha(1.0);
    g.translate(0.0, 151.0);
    if (family < kClarinet)
        flutes(g, family == kPiccolo);
    else if (family == kBassoon)
        bassoon(g);
    else
        reeds(g, family == kOboe);
    g.restore();
    hairline(g, 0, 1000, 66.5, light, 0.50);
    hairline(g, 0, 1000, 238.5, 0x091211, 0.73);
}

// The extreme notes of the oboe and bassoon are commonly written as flats.
void concertName(Canvas& g, int key, double x, double y) {
    if (key % 12 == 10)
        g.fillText(format("Bb%d", idiv(key, 12) - 1), x, y);
    else if (key % 12 == 3)
        g.fillText(format("Eb%d", idiv(key, 12) - 1), x, y);
    else
        fillNote(g, key, x, y);
}

void compass(Canvas& g, int family) {
    const Array<const char*, 5> labels = {"Transverse air jet", "Octave flute",
                                          "Single reed, cylindrical bore",
                                          "Double reed, conical bore", "Double reed, folded bore"};
    g.fillStyle(kPaper);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.serifItalicFont(16.5);
    g.fillText(labels[family], 27, 88.5);
    g.font(12.0);
    g.fillStyle(kCaption);
    g.align(TextAlign::Right, TextBaseline::Middle);
    g.fillText("Concert range", 880, 88.5);
    g.fillStyle(kPaper);
    g.monoFont(13);
    g.align(TextAlign::Center, TextBaseline::Middle);
    concertName(g, bottomKey(family), 904, 88.5);
    g.fillRect(925, 88, 10, 1);
    concertName(g, topKey(family), 957, 88.5);
}

void airGauge(Canvas& g, double breath) {
    g.align(TextAlign::Right, TextBaseline::Middle);
    g.fillStyle(kPaper);
    g.font(12.0);
    g.fillText("Airflow", 815, 217.5);
    for (int j = 0; j < 30; ++j) {
        const double x = 828.0 + j * 4.93;
        const bool lit = j + 0.35 < breath * 30.0;
        const double h = 4.0 + 7.0 * j / 29.0;
        g.fillStyle(lit ? kGold : kCaption);
        g.globalAlpha(lit ? 1.0 : 0.28);
        g.fillRoundRect(x, 218.0 - 0.5 * h, 2.65, h, 0.95);
    }
    g.globalAlpha(1.0);
}

// A single geometry for paint, hit testing and absolute slider drags.
struct Strip {
    double x = 0.0;
    double y = 0.0;
    double end = 0.0;
    double span = 0.0;
    double railX = 0.0;
    void place(int index) {
        if (index < 10) {
            const Array<double, 10> centers = {80, 193, 299, 406, 510, 593, 676, 774, 857, 940};
            x = centers[index];
            y = 363.0;
        } else {
            const bool upper = index < 12;
            x = upper ? (index == 10 ? 368.0 : 673.0) : 27.0;
            railX = x + (index == 11 ? 94.0 : 82.0);
            end = index == 10 ? 643.0 : (index == 11 ? 973.0 : 451.0);
            span = end - railX - (upper ? 75.0 : 62.0);
            y = upper ? 267.0 : 465.0 + 41.0 * (index - 12);
        }
    }
};

void scaleMark(Canvas& g, double x, double y, double angle, double radius, double end) {
    const double dx = cos(angle);
    const double dy = sin(angle);
    g.strokeLine(x + radius * dx, y + radius * dy, x + end * dx, y + end * dy);
}

void knob(Canvas& g, const Param& value, int index, double x, double y, bool hover) {
    const bool breath = index < 4;
    const bool large = index == 0;
    const double r = large ? 37.0 : (breath ? 30.0 : 25.0);
    const double mark = r + 6.0;
    const int pigment = breath || index >= 7 ? kGold : kSea;
    const int metal = large ? 0xD8BC88 : 0x81948B;
    g.lineCap(LineCap::Round);
    g.setStroke(hover ? kPaper : 0x6C7972, 0.95);
    const int intervals = large ? 24 : 12;
    for (int j = 0; j <= intervals; ++j) {
        const double a = pi * (0.75 + 1.5 * j / intervals);
        scaleMark(g, x, y, a, mark + 4.1, mark + (j % 3 == 0 ? 7.5 : 5.5));
    }
    g.setStroke(0x0B1311, 4.9);
    g.strokeArc(x, y, mark, 0.75 * pi, 2.25 * pi);
    g.setStroke(0x44504B, 2.65);
    g.stroke();
    g.setStroke(pigment, 2.8);
    const double angle = g.dialArc(x, y, mark, value.normalized(), index == 8 ? 0.5 : 0.0);
    g.fillStyle(0x0A1211);
    g.fillCircle(x, y + 2.3, r + 1.8);
    g.linearGradient(x - r * 0.3, y - r, x + r * 0.22, y + r, blend(metal, kPaper, 0.70), 0x293632);
    g.fillCircle(x, y, r);
    g.radialGradient(x - 0.35 * r, y - 0.82 * r, 0.0, 1.92 * r,
                     blend(0x596661, metal, hover ? 0.71 : 0.16), 0x131D1A);
    g.fillCircle(x, y, r - 1.45);
    g.setStroke(0x0B1613, 0.85);
    g.strokeCircle(x, y, r - 3.4);
    g.setStroke(blend(metal, kPaper, 0.2), 0.55);
    g.strokeArc(x, y, r - 5.1, 1.23 * pi, 1.69 * pi);
    g.setStroke(0x111D1A, 4.35);
    scaleMark(g, x, y, angle, r * 0.37, r - 3.0);
    g.setStroke(hover ? 0xFFFFFF : pigment, 2.35);
    scaleMark(g, x, y, angle, r * 0.38, r - 3.3);
    g.fillStyle(hover ? pigment : kPaper);
    g.boldFont(large ? 14 : 13);
    g.align(TextAlign::Center, TextBaseline::Middle);
    g.fillText(value.name(), x, 302);
    g.monoFont(12.7);
    g.fillStyle(pigment);
    g.fillText(value.text(), x, 417);
}

void slider(Canvas& g, const Param& value, const Strip& s, int index, bool hover, bool enabled) {
    const double t = value.normalized();
    const double f = s.railX + t * s.span;
    const int ink = index == 14 ? kSea : kGold;
    if (!enabled) g.globalAlpha(0.53);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.fillStyle(hover ? ink : kPaper);
    g.font(13.4);
    g.fillText(value.name(), s.x, s.y);
    g.lineCap(LineCap::Round);
    g.setStroke(0x0A1110, 5.0);
    g.strokeLine(s.railX, s.y + 0.6, s.railX + s.span, s.y + 0.6);
    g.setStroke(0x465650, 2.5);
    g.strokeLine(s.railX, s.y, s.railX + s.span, s.y);
    g.setStroke(ink, 2.5);
    g.strokeLine(s.railX, s.y, f, s.y);
    g.fillStyle(0x0D1513);
    g.fillCircle(f, s.y + 0.5, 7.4);
    g.linearGradient(f - 3.0, s.y - 5.6, f + 3.0, s.y + 5.6, hover ? 0xFFFFFF : kPaper, ink);
    g.fillCircle(f, s.y, 5.8);
    g.setStroke(0x6F705B, 1.1);
    g.strokeLine(f, s.y - 2.8, f, s.y + 2.8);
    g.align(TextAlign::Right, TextBaseline::Middle);
    g.monoFont(12.5);
    g.fillStyle(hover ? kPaper : ink);
    g.fillText(value.text(), s.end, s.y);
    g.globalAlpha(1.0);
}
