// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

constexpr int kInk = 0x091721;
constexpr int kText = 0xe6f1ee;
constexpr int kFaint = 0x91aab5;
constexpr int kSea = 0x69ebce;
constexpr int kBlue = 0x7bbfff;
constexpr int kGold = 0xffba77;
constexpr int kLilac = 0xcba2ff;
constexpr int kRule = 0x27414d;
constexpr double kStart = 129.0, kEnd = 955.0;
constexpr double kBottom = 251.0, kHeight = 120.0;

void caption(Canvas& g, const char* name, double x, double y, int colour, double size,
             TextAlign align) {
    g.align(align, TextBaseline::Middle);
    g.boldFont(size);
    g.fillStyle(colour);
    g.fillText(name, x, y);
}

void digits(Canvas& g, const char* name, double x, double y, int colour, double size,
            TextAlign align) {
    g.align(align, TextBaseline::Middle);
    g.monoFont(size);
    g.fillStyle(colour);
    g.fillText(name, x, y);
}

void brand(Canvas& g) {
    g.lineCap(LineCap::Round);
    for (int k = 0; k < 9; ++k) {
        const double u = k * 0.125;
        g.setStroke(blend(kSea, kBlue, u), 2.0);
        g.beginPath();
        g.moveTo(23.5, 33.0 + 21.0 * u);
        g.bezierCurveTo(41.0, 34.0 + 19.0 * u, 46.0, 13.0 + 47.0 * u, 66.5, 19.0 + 35.0 * u);
        g.stroke();
    }
    g.fillStyle(kGold);
    g.fillCircle(31, 21.5, 4.2);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.fillStyle(kText);
    g.serifFont(34);
    g.fillText("Estuary", 79, 32);
    caption(g, "S T E R E O   D E L A Y", 81, 59, kFaint, 9.2, TextAlign::Left);
}

void meterStrip(Canvas& g, double l, double r) {
    const double x = 802.0, w = 153.0;
    caption(g, "OUT", x, 19, kFaint, 10.2, TextAlign::Left);
    const double db = max(l, r);
    digits(g, db > -90.0 ? format("%+.1f dB", db) : "-- dB", x + w, 19,
           db >= 0.0 ? 0xff8879 : kText, 11.6, TextAlign::Right);
    for (int c = 0; c < 2; ++c) {
        const double value = c == 0 ? l : r;
        const double y = 32.0 + c * 10.0;
        const double length = clamp((value + 48.0) / 48.0, 0.0, 1.0) * w;
        digits(g, c == 0 ? "L" : "R", x - 11, y + 3, kFaint, 9.0, TextAlign::Center);
        g.fillStyle(0x07121c);
        g.fillRoundRect(x, y, w, 6.0, 1.5);
        if (length > 0.5) {
            g.linearGradient(x, y, x + w, y, 0x4991aa, kSea);
            g.fillRoundRect(x, y, length, 6.0, 1.5);
            g.fillStyle(value >= 0.0 ? 0xff786d : value > -6.0 ? kGold : 0xdafdf1);
            g.fillRect(x + length - 1.5, y, 1.5, 6.0);
        }
    }
    g.setStroke(0x0d1b24, 0.9);
    for (int k = 1; k < 24; ++k) g.strokeLine(x + w * k / 24.0, 32, x + w * k / 24.0, 48);
    for (int k = 0; k <= 4; ++k)
        digits(g, format("%d", 12 * k - 48), x + w * k * 0.25, 59, kFaint, 9.4, TextAlign::Center);
}

void arrow(Canvas& g, double x, double y, double side, int colour) {
    g.setStroke(colour, 1.6);
    g.beginPath();
    g.moveTo(x - 1.8 * side, y - 3.7);
    g.lineTo(x + 1.8 * side, y);
    g.lineTo(x - 1.8 * side, y + 3.7);
    g.stroke();
}

void stepper(Canvas& g, const char* label, const char* value, double x, double w, bool hot,
             bool limited) {
    caption(g, label, x + w * 0.5, 17,
            limited ? kGold
            : hot   ? kSea
                    : kFaint,
            10.6, TextAlign::Center);
    g.fillStyle(hot ? 0x193847 : 0x0a1b25);
    g.fillRoundRect(x, 28, w, 34, 6);
    g.setStroke(hot ? 0x4c8b8b : kRule, 1.0);
    g.stroke();
    arrow(g, x + 13, 45, -1, kFaint);
    arrow(g, x + w - 13, 45, 1, kFaint);
    digits(g, value, x + w * 0.5, 45, kText, 15, TextAlign::Center);
}

double dialX(int k) {
    const Array<double, 12> x = {51, 126, 201, 276, 366, 440, 520, 600, 674, 761, 842, 925};
    return x[k];
}

int dialTint(int k) {
    if (k < 4) return kLilac;
    if (k < 6) return kGold;
    if (k < 9) return kBlue;
    return kSea;
}

void dial(Canvas& g, const Param& p, int k, bool hot, bool active) {
    const double x = dialX(k), y = 553.0;
    const bool main = k == 6 || k == 10;
    const double r = main ? 24.0 : 19.0;
    const int ink = active || hot ? dialTint(k) : 0x516877;
    const double value = p.normalized();
    const double from = k == 11 ? 2.0 / 3.0 : 0.0;

    caption(g, p.name(), x, 511, hot ? ink : active ? kText : kFaint, 12.4, TextAlign::Center);
    g.radialGradient(x, y + 3.0, r - 1, r + 8, 0x020910, 0x10202c);
    g.fillCircle(x, y + 3.0, r + 8);
    g.lineCap(LineCap::Round);
    g.setStroke(0x314350, 3.0);
    g.dialArc(x, y, r + 5, 1.0, 0.0);
    g.setStroke(ink, 3.0);
    const double a = g.dialArc(x, y, r + 5, value, from);
    const double dx = cos(a), dy = sin(a);
    g.fillStyle(0x0a1520);
    g.fillCircle(x, y + 1.4, r + 1);
    g.linearGradient(x - r * 0.4, y - r, x, y + r, hot ? 0x476878 : 0x3b5360, 0x192d39);
    g.fillCircle(x, y, r);
    g.setStroke(hot ? ink : 0x516976, 0.8);
    g.stroke();
    g.linearGradient(x, y - r, x, y + r, 0x283d49, 0x142531);
    g.fillCircle(x, y, r - 2.0);
    g.setStroke(active ? kText : 0x718490, 2.3);
    g.strokeLine(x + dx * r * 0.46, y + dy * r * 0.46, x + dx * r * 0.88, y + dy * r * 0.88);
    g.fillStyle(active ? ink : 0x516877);
    g.fillCircle(x + dx * (r + 5), y + dy * (r + 5), hot ? 3.5 : 2.0);
    const bool off = (k == 4 && p <= 20.0) || (k == 5 && p >= 22000.0);
    const char* number = off       ? "Off"
                         : k != 0  ? p.text()
                         : p < 0.1 ? format("%.3f Hz", p.value())
                                   : format("%.2f Hz", p.value());
    digits(g, number, x, 594, active ? ink : kFaint, 12.1, TextAlign::Center);
}

void headingBar(Canvas& g, const char* title, double x, double end, int colour) {
    caption(g, title, x, 486, colour, 9.7, TextAlign::Left);
    const double start = x + g.measureText(title) + 9;
    g.setStroke(kRule, 1.0);
    g.strokeLine(start, 486.5, end, 486.5);
}

void diamond(Canvas& g, double x, double y, double r, int colour) {
    g.fillStyle(colour);
    g.beginPath();
    g.moveTo(x, y - r);
    g.lineTo(x + r, y);
    g.lineTo(x, y + r);
    g.lineTo(x - r, y);
    g.closePath();
    g.fill();
}

int laneColour(int row) {
    if (row == 2) return kBlue;
    if (row == 3) return kGold;
    if (row == 4) return kLilac;
    return kSea;
}

void laneName(Canvas& g, int row, double y) {
    const int colour = laneColour(row);
    const Array<const char*, 5> names = {"Level", "Time", "Pan", "Colour", "Motion"};
    const Array<const char*, 5> above = {"100", "", "R", "Thin", "+"};
    const Array<const char*, 5> below = {"0", "", "L", "Soft", "-"};
    const double distance = row == 0 ? kHeight * 0.5 : 14.5;
    caption(g, names[row], 32, y, colour, 13.2, TextAlign::Left);
    digits(g, above[row], 115, y - distance, kFaint, 10.0, TextAlign::Right);
    digits(g, below[row], 115, y + distance, kFaint, 10.0, TextAlign::Right);
    if (row == 0) digits(g, "50", 115, y, kFaint, 10.0, TextAlign::Right);
    if (row == 1) {
        digits(g, "ms", 68, y, kFaint, 10.6, TextAlign::Left);
        g.setStroke(kFaint, 1.1);
        g.strokeLine(98, y, 113, y);
        arrow(g, 98, y, -1.0, kFaint);
        arrow(g, 113, y, 1.0, kFaint);
    }
}

// The crest is the echo's actual level and position. Contours lean with the
// stereo placement and the two sides open out with the motion depth.
void crest(Canvas& g, double x, double step, double level, double pan, double colour, double move,
           double energy, bool hot) {
    const double width = clamp(step * (0.77 + 0.25 * abs(move)), 48.0, 335.0);
    const double h = kHeight * level;
    const int ink = blend(kSea, colour < 0.0 ? kBlue : kGold, 0.94 * abs(colour));
    const double light = clamp(energy * 3.5, 0.0, 1.0);
    const double base = kBottom;
    const double y = base - h;
    if (level > 0.0) {
        for (int k = 0; k < 12; ++k) {
            const double u = k / 12.0;
            const double top = base - h * (1.0 - u);
            const double at = x + width * u * (0.27 * pan + 0.12 * move);
            g.beginPath();
            g.moveTo(x - width, base);
            g.bezierCurveTo(x - width * 0.32, base, at - width * (0.33 - 0.24 * u), top, at, top);
            g.bezierCurveTo(at + width * (0.32 + 0.12 * u), top, x + width * 0.26, base, x + width,
                            base);
            if (k == 0) {
                g.linearGradient(x, y, x, base, blend(ink, kInk, 0.24), 0x123443);
                g.globalAlpha(0.53 + 0.24 * light);
                g.fill();
            }
            g.setStroke(ink, k == 0 ? 1.9 : 0.8);
            g.globalAlpha(k == 0 ? 1.0 : 0.44 - 0.29 * u);
            g.stroke();
        }
        g.globalAlpha(1.0);
        g.setStroke(blend(ink, kInk, 0.23), 1.1);
        g.strokeLine(x, y, x, base);
        g.fillStyle(ink);
        g.globalAlpha(0.17 + light * 0.2);
        g.fillCircle(x, y, (hot ? 12.0 : 8.0) + light * 6.0);
        g.globalAlpha(1.0);
    }
    g.fillStyle(kInk);
    g.fillCircle(x, y, hot ? 6.4 : 5.4);
    g.setStroke(hot || level > 0.0 ? ink : 0x4b7480, 1.5);
    g.stroke();
    if (level > 0.0 || hot) {
        g.fillStyle(hot ? kText : ink);
        g.fillCircle(x, y, 2.6);
    }
}
