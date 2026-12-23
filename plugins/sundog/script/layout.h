// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

constexpr int paper = 0xF6F1EB, shade = 0xC5BCD0, dim = 0x9188A6;
constexpr int gold = 0xFFCC84, rose = 0xFF9B99, blue = 0x9CDDE4;
constexpr int night = 0x100E20, violet = 0x201D33, rule = 0x3E374F;
constexpr double firstBar = 23.0, bar = 27.0, barTop = 91.0, baseY = 215.0;
constexpr double west = 725.0, east = 1063.0, north = 68.0, south = 190.0;

struct Field {
    double x = 0.0, y = 0.0, w = 0.0, h = 0.0;
    int count = 0;
    double centre() const { return x + .5 * w; }
    double mid() const { return y + .5 * h; }
    bool inside(double u, double v) const { return u >= x && u < x + w && v >= y && v < y + h; }
    int option(double u) const { return clamp(floorToInt(count * (u - x) / w), 0, count - 1); }
};

struct Surface {
    Array<Field, 43> box;
    PianoKeys keyboard;
    void put(int i, double x, double y, double w, double h, int count = 0) {
        Field& f = box[i];
        f.x = x;
        f.y = y;
        f.w = w;
        f.h = h;
        f.count = count;
    }
    void layout() {
        for (int i = 0; i < 4; ++i) put(i + 1, 8 + 71 * i, 302, 71, 89);
        for (int i = 0; i < 5; ++i) put(i + 5, 305 + 72 * i, 302, 72, 89);
        for (int i = 0; i < 5; ++i) put(i + 10, 685 + 81 * i, 302, 81, 89);
        put(15, 399, 267, 125, 29);
        put(16, 530, 267, 121, 29);
        put(17, 714, 12, 135, 32);
        put(18, 948, 12, 130, 32);
        put(19, 845, 215, 117, 31);
        put(20, 966, 215, 116, 31);
        for (int i = 0; i < 8; ++i) put(21 + i, 17 + (i / 4) * 302 + (i % 4) * 71, 506, 71, 34);
        put(29, 17, 589, 88, 32);
        put(30, 106, 589, 76, 32);
        put(31, 183, 589, 85, 32);
        put(32, 294, 589, 104, 32);
        put(33, 402, 589, 147, 32);
        for (int i = 0; i < 4; ++i) put(34 + i, 577 + i * 107, 561, 98, 60);
        put(38, 100, 267, 178, 29, 5);
        put(39, 777, 267, 306, 29, 4);
        put(40, 294, 558, 254, 29, 6);
        put(41, 18, 558, 250, 29, 3);
        put(42, 710, 215, 130, 31, 7);
        keyboard.lay(24, 85, 19, 1085, .57);
        keyboard.top = 635.0;
        keyboard.bottom = 680.0;
        keyboard.blackLength = 26.0;
    }
    int field(double x, double y) const {
        for (int i = 1; i < 43; ++i)
            if (box[i].inside(x, y)) return i;
        return 0;
    }
};

double envX(int section, int i, double a, double d, double r) {
    const double x = 27 + section * 302;
    const double last = x + 258;
    if (i == 0) return x;
    if (i == 1) return x + 15 + 55 * a;
    if (i == 2) return x + 86 + 62 * d;
    if (i == 3) return x + 165;
    return last - 76 + 76 * r;
}
double envY(int i, double s) {
    if (i == 0 || i == 4) return 495.0;
    if (i == 1) return 436.0;
    return 495.0 - 59.0 * s;
}
double toolX(int i) { return 226.0 + 75 * i; }

void pathWave(Canvas& g, double x, double y, double w, double h, int shape, bool lfo, int color) {
    g.setStroke(color, 1.45);
    g.lineJoin(LineJoin::Round);
    g.lineCap(LineCap::Round);
    g.beginPath();
    for (int i = 0; i <= 48; ++i) {
        const double t = i / 48.0;
        double z = 0.0;
        if (shape == 0)
            z = sin(t * twoPi);
        else if (shape == 1)
            z = 1.0 - 4.0 * abs(t - .5);
        else if (shape == 2)
            z = t < .5 ? .91 - 3.64 * t : 2.73 - 3.64 * t;
        else if (shape == 3)
            z = (t > .03 && t < .48) || t > .97 ? .85 : -.85;
        else if (shape == 5)
            z = hashUnit(23 + min(4, i / 10));
        else if (lfo)
            z = sin(7.8 * t + .5 * sin(8.1 * t)) * .83 - .17 * cos(6.0 * t);
        else
            z = hashUnit(i / 3 + 17);
        if (i == 0)
            g.moveTo(x + t * w, y - .5 * h * z);
        else
            g.lineTo(x + t * w, y - .5 * h * z);
    }
    g.stroke();
}
