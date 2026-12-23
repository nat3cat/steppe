// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

constexpr int bone = 0xeee8dd, paper = 0xfff9e9, face = 0x232422, ink = 0x25231f;
constexpr int floorColor = 0x191a19, keyGap = 0x161715, brass = 0xf4bc52, brick = 0xc94f32;
constexpr int rust = 0xa13820, smoke = 0x70685e, hair = 0xc2b9a8, letter = 0xc5c1b6;
constexpr int coral = 0xff9278, sea = 0x70d8ba, corn = 0xf6cf77, lilac = 0xc1b1fe;
constexpr double sampleX = 633.0, sampleY = 116.0, sampleW = 502.0, sampleH = 96.0;
constexpr double fieldX = 46.0, fieldY = 556.0, fieldW = 1088.0, fieldH = 100.0, foot = 695.0;
constexpr int kFields = 51;
constexpr double kFaderInset = 7., kUnity = 60. / 72.;
int colour(int i) { return i < 4 ? coral : i < 8 ? corn : i < 12 ? sea : lilac; }
int shadowOf(int i) { return i < 4 ? 0xb1543b : i < 8 ? 0xc69030 : i < 12 ? 0x3c987f : 0x8875be; }
double padX(int i) { return 23.0 + (i % 4) * 148.0; }
double padY(int i) { return 76.0 + (3 - idiv(i, 4)) * 108.0; }
void card(Canvas& g, double x, double y, double width, double height, double r, int color) {
    g.fillStyle(color);
    g.fillRoundRect(x, y, width, height, r);
}
void rim(Canvas& g, double x, double y, double width, double height, double r, int color,
         double size) {
    g.setStroke(color, size);
    g.strokeRoundRect(x, y, width, height, r);
}
void triangle(Canvas& g, double a, double b, double c, double d, double u, double v, int color) {
    g.fillStyle(color);
    g.beginPath();
    g.moveTo(a, b);
    g.lineTo(c, d);
    g.lineTo(u, v);
    g.closePath();
    g.fill();
}

struct Cell {
    double x = 0., y = 0., w = 0., h = 0.;
    double mid() const { return x + w * .5; }
    double centre() const { return y + h * .5; }
    bool at(double u, double v) const { return u >= x && u < x + w && v >= y && v < y + h; }
};
struct Desk {
    Array<Cell, kFields> box;
    void put(int id, double x, double y, double w, double h) {
        box[id].x = x;
        box[id].y = y;
        box[id].w = w;
        box[id].h = h;
    }
    void row(int first, int count, double x, double y, double length, double h) {
        const double step = (length + 5) / count;
        for (int i = 0; i < count; ++i) put(first + i, x + i * step, y, step - 5, h);
    }
    void place() {
        put(1, 179, 11, 97, 39);
        put(2, 282, 11, 105, 39);
        put(3, 393, 11, 70, 39);
        put(4, 469, 11, 101, 39);
        put(5, 576, 11, 114, 39);
        put(6, 696, 11, 106, 39);
        put(7, 808, 11, 95, 39);
        put(8, 909, 11, 118, 39);
        put(9, 1082, 11, 53, 39);

        put(10, 633, 77, 133, 31);
        put(11, 773, 77, 31, 31);
        put(12, 808, 77, 31, 31);
        put(13, 845, 77, 89, 31);
        put(14, 941, 77, 79, 31);
        put(15, 1027, 77, 108, 31);
        row(20, 5, 633, 218, 502, 29);

        put(18, 633, 253, 252, 29);
        put(16, 892, 253, 62, 29);
        put(19, 961, 253, 69, 29);
        put(17, 1037, 253, 98, 29);

        row(25, 5, 633, 290, 502, 86);
        row(30, 4, 633, 381, 502, 32);
        row(34, 5, 633, 427, 502, 34);
        row(39, 5, 633, 466, 502, 34);
        row(44, 4, 252, 520, 402, 28);
        put(48, 958, 520, 80, 28);
        put(49, 1044, 520, 91, 28);
        put(50, 716, 520, 101, 28);
    }
    int hit(double x, double y) const {
        for (int i = 1; i < kFields; ++i)
            if (box[i].at(x, y)) return i;
        return 0;
    }
    int padAt(double x, double y) const {
        for (int i = 0; i < kZones; ++i)
            if (x >= padX(i) && x < padX(i) + 140 && y >= padY(i) && y < padY(i) + 72) return i;
        return -1;
    }
};

struct View {
    double lo = 24.0, span = 60.0;
    double x(double key) const { return fieldX + (key - lo) * fieldW / span; }
    int key(double px) const {
        return clamp(floorToInt(lo + (px - fieldX) * span / fieldW), 0, 127);
    }
    double y(double velocity) const { return fieldY + (128.0 - velocity) * fieldH / 127.0; }
    int vel(double py) const {
        return clamp(floorToInt(128.0 - (py - fieldY) * 127 / fieldH), 1, 127);
    }
    void show(double first, double n) {
        span = clamp(n, 12.0, 128.0);
        lo = clamp(first, 0.0, 128.0 - span);
    }
    void scale(double px, double steps) {
        const double size = clamp(span * exp2(-.3 * steps), 12.0, 128.0);
        show(lo + (px - fieldX) * (span - size) / fieldW, size);
    }
};
