// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

constexpr int kPage = 0x211e28, kBack = 0x171620, kInset = 0x332d39, kLine = 0x554657;
constexpr int kParchment = 0xf3e8cf, kFog = 0xbab2be, kGold = 0xf1bb69, kEmber = 0xef8468;
constexpr int kWater = 0x87caba, kViolet = 0xbfafe7;
constexpr double kManualY = 144.0, kPedalY = 266.0;
constexpr double kWidth = 1032.0, kHeight = 620.0;

double stopX(int i) { return i < 9 ? 183.0 + 96.0 * i : 231.0 + 96.0 * (i - 9); }
double stopY(int i) { return i < 9 ? kManualY : kPedalY; }
double meterX(int i) { return 26.0 + 143.0 * imod(i, 7); }
double meterY(int i) { return i < 7 ? 413.0 : 468.0; }

void text(Canvas& g, const char* words, double x, double y, double size, int ink, TextAlign edge) {
    g.align(edge, TextBaseline::Middle);
    g.fillStyle(ink);
    g.boldFont(size);
    g.fillText(words, x, y);
}
void mono(Canvas& g, const char* words, double x, double y, double size, int ink, TextAlign edge) {
    g.align(edge, TextBaseline::Middle);
    g.fillStyle(ink);
    g.monoFont(size);
    g.fillText(words, x, y);
}
void rule(Canvas& g, double x, double y, double end, double base, int ink, double weight) {
    g.setStroke(ink, weight);
    g.strokeLine(x, y, end, base);
}
void tag(Canvas& g, const char* name, double x, double y, double w, double h, bool active,
         int tint) {
    g.fillStyle(active ? tint : kInset);
    g.fillRoundRect(x, y, w, h, 4);
    text(g, name, x + .5 * w, y + .5 * h, 12, active ? kBack : kParchment, TextAlign::Center);
}

void arrow(Canvas& g, double x, double y, double sign) {
    rule(g, x - 2.0 * sign, y - 4, x + 2.0 * sign, y, kParchment, 1.45);
    rule(g, x + 2.0 * sign, y, x - 2.0 * sign, y + 4, kParchment, 1.45);
}

void diamond(Canvas& g, double x, double y, double w, double h, int ink) {
    g.beginPath();
    g.moveTo(x - w, y);
    g.lineTo(x, y - h);
    g.lineTo(x + w, y);
    g.lineTo(x, y + h);
    g.closePath();
    g.fillStyle(ink);
    g.fill();
}

void crest(Canvas& g) {
    const Array<double, 7> pipes = {20, 27, 33, 42, 33, 27, 20};
    for (int i = 0; i < 7; ++i) {
        const double x = 24.0 + 7 * i;
        const double y = 54.0 - pipes[i];
        g.linearGradient(x, y, x + 5, y, 0xf7d89b, 0xb0743d);
        g.fillRect(x, y, 5, 53 - y);
        rule(g, x + 1, 50, x + 4, 50, kBack, 1.3);
        diamond(g, x + 2.5, 57, 1.4, 3, kGold);
    }
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.serifFont(38);
    g.fillStyle(kParchment);
    g.fillText("Grove", 84, 30);
    mono(g, "P I P E   O R G A N", 86, 55, 10, kGold, TextAlign::Left);
}

void lancet(Canvas& g, double x, double y, double h, double w, int tone) {
    g.beginPath();
    g.moveTo(x - w, y + h);
    g.lineTo(x - w, y + h * .38);
    g.quadraticCurveTo(x - w, y + h * .17, x, y);
    g.quadraticCurveTo(x + w, y + h * .17, x + w, y + h * .38);
    g.lineTo(x + w, y + h);
    g.closePath();
    g.fillStyle(tone);
    g.fill();
}

void screen(Canvas& g) {
    g.save();
    g.clip(15, 76, 1002, 255);
    g.linearGradient(0, 76, 0, 331, 0x382739, 0x211c2a);
    g.fillRect(15, 76, 1002, 255);
    // Two courses of pointed arches, with ochre fillets in the spandrels.
    for (int i = 0; i < 10; ++i) {
        const double x = 135.0 + i * 96.0;
        for (int j = -2; j <= 2; ++j) {
            const double top = 86.0 + 3 * abs(j);
            lancet(g, x + 13 * j, top, 232, 5.7, 0x513947);
            lancet(g, x + 13 * j, top + 1.5, 229, 4.7, 0x302432);
        }
    }
    for (int i = 0; i < 9; ++i) {
        const double x = 183.0 + i * 96.0;
        diamond(g, x, 257, 28, 59, 0x553e48);
        diamond(g, x, 257, 26.8, 57, 0x2b2230);
        diamond(g, x, 257, 21, 48, 0x513644);
        diamond(g, x, 257, 20, 46, 0x352636);
        diamond(g, x, 257, 11, 23, 0x785245);
        diamond(g, x, 257, 9.6, 21, 0x291e2b);
        diamond(g, x, 257, 4, 9, 0xbe8555);
        const double k = x - 48;
        diamond(g, k, 147, 12, 29, 0x6e4a48);
        diamond(g, k, 147, 10, 26, 0x2d2330);
        diamond(g, k, 147, 4, 11, 0xc38d53);
    }
    g.fillStyle(0x211c28);
    g.fillRect(15, 76, 109, 255);
    rule(g, 124, 76, 124, 331, 0x82634e, 1);
    rule(g, 18, 203, 124, 203, 0x584154, 1);
    rule(g, 15, 77, 1017, 77, 0x876349, 1);
    rule(g, 15, 329, 1017, 329, 0x876349, 1);
    g.restore();
}

int stopFamily(int i) {
    if (i == 7 || i == 8 || i >= 14) return 3;
    if (i == 0 || i == 1 || i == 9 || i == 10 || i == 11) return 0;
    if (i == 4 || i == 6 || i == 13) return 2;
    return 1;
}

void porcelain(Canvas& g, int i, double value, bool selected, bool enabled) {
    const Array<const char*, kStops> names = {
        "Gedackt",  "Celeste", "Principal", "Octave",  "Nazard",  "Fifteenth",
        "Mixture",  "Bassoon", "Trumpet",   "Subbass", "Bourdon", "Flute",
        "Diapason", "Choral",  "Posaune",   "Reed",    "Bombarde"};
    const Array<const char*, kStops> feet = {"8'", "8'",  "8'",  "4'",  "2 2/3'", "2'",
                                             "II", "16'", "8'",  "16'", "8'",     "4'",
                                             "8'", "IV",  "16'", "8'",  "32'"};
    const double x = stopX(i), home = stopY(i);
    const bool open = value > .0001;
    const Array<int, 4> accents = {kWater, kGold, kViolet, kEmber};
    const Array<int, 4> glaze = {0x397368, 0x865734, 0x725c95, 0x954844};
    const Array<int, 4> edges = {0x183735, 0x432721, 0x362746, 0x441b24};
    const int family = stopFamily(i);
    const int tint = accents[family];
    const double y = home + (open ? 3.0 : -.5);
    g.fillStyle(0x130f19);
    g.fillCircle(x, home + 3, 44.7);
    g.linearGradient(x - 9, home - 42, x + 12, home + 43, 0xa78057, 0x382734);
    g.fillCircle(x, home, 43);
    g.fillStyle(0x110e17);
    g.fillCircle(x, home, 41.5);
    g.setStroke(open ? tint : 0x604e57, selected ? 3.5 : 2.25);
    if (open)
        g.strokeArc(x, home, 39.5, .75 * pi, (.75 + 1.5 * value) * pi);
    else
        g.strokeArc(x, home, 39.5, .75 * pi, 2.25 * pi);
    g.fillStyle(open ? 0x84684c : 0x170f18);
    g.fillCircle(x, y + (open ? 2.5 : 1.0), 35.5);
    if (open) {
        g.radialGradient(x - 10, y - 18, 6, 58, glaze[family], edges[family]);
    } else {
        g.radialGradient(x - 9, y - 20, 4, 55, 0x433547, 0x231c2a);
    }
    g.fillCircle(x, y, 35.4);
    const int ink = open ? 0xfff3de : kParchment;
    g.setStroke(open ? tint : 0x665966, .8);
    g.strokeCircle(x, y, 32.5);
    diamond(g, x, y - 21, 3.4, 4.6, open ? kParchment : tint);
    text(g, names[i], x, y - 6, i == 16 ? 10.5 : 11.2, ink, TextAlign::Center);
    g.align(TextAlign::Center, TextBaseline::Middle);
    g.serifFont(16);
    g.fillStyle(ink);
    g.fillText(feet[i], x, y + 11);
    if (!enabled) {
        g.globalAlpha(.43);
        g.fillStyle(0x1a1722);
        g.fillCircle(x, home, 44.4);
        g.globalAlpha(1.0);
    }
    if (selected || (open && value < .999)) {
        const double sy = home + 46;
        g.fillStyle(selected ? tint : 0x161120);
        g.fillRoundRect(x - 24, sy - 9, 48, 18, 5);
        mono(g, format("%.0f%%", value * 100), x, sy, 12, selected ? kBack : tint,
             TextAlign::Center);
    } else if (open && enabled) {
        g.fillStyle(tint);
        g.fillCircle(x, home + 46, 3.0);
    }
}
