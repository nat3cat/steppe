// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

constexpr int charcoal = 0x181b1c, well = 0x101416, ash = 0x262b2d, coat = 0x323739,
              iron = 0x454c4d;
constexpr int cream = 0xf6e5c1, paper = 0xffedcf, mute = 0xa2afaf, straw = 0xe6c082;
constexpr int rust = 0xa44524, amber = 0xff995c, aqua = 0x72d9d2, signalRed = 0xff6540;
constexpr double axisY = 394., scaleY = 65., faceX = 213., scaleX = 372., floorHz = 735.,
                 curveY = 282.;
void slab(Canvas& g, double x, double y, double w, double h, double r, int color) {
    g.fillStyle(color);
    g.fillRoundRect(x, y, w, h, r);
}
void disk(Canvas& g, double x, double y, double r, int color) {
    g.fillStyle(color);
    g.fillCircle(x, y, r);
}
void bolt(Canvas& g, double x, double y, double slope) {
    disk(g, x, y + 1, 4.8, 0x625747);
    g.linearGradient(x - 1, y - 4, x + 1, y + 4, 0xe1ddce, 0x736b60);
    g.fillCircle(x, y, 4.);
    line(g, x - 2.9 * cos(slope), y - 2.9 * sin(slope), x + 2.9 * cos(slope), y + 2.9 * sin(slope),
         1.35, 0x49433d);
}
double axisFor(int mic) { return mic == 0 ? -1. : 1.; }
int inkFor(int mic) { return mic == 0 ? amber : aqua; }
double distanceX(double metres) { return faceX + scaleX * log2(metres / .012) / log2(.8 / .012); }
double radiusY(int mic, double radius) { return axisY + scaleY * axisFor(mic) * radius; }
int micId(int mic) { return mic == 0 ? 15 : 19; }
struct Region {
    double x = 0., y = 0., w = 0., h = 0.;
    double mid() const { return x + w * .5; }
    double centre() const { return y + h * .5; }
    bool inside(double u, double v) const { return u >= x && u < x + w && v >= y && v < y + h; }
};
struct Panel {
    Array<Region, 38> box;
    void add(int id, double x, double y, double w, double h) {
        box[id].x = x;
        box[id].y = y;
        box[id].w = w;
        box[id].h = h;
    }
    void place() {
        add(1, 187, 13, 325, 36);
        add(27, 558, 13, 350, 36);
        add(29, 950, 13, 167, 36);
        const Array<double, 10> centre = {69, 159, 249, 355, 445, 535, 625, 731, 821, 1061};
        for (int i = 0; i < 10; ++i) add(i == 9 ? 28 : 2 + i, centre[i] - 43, 77, 86, 119);
        add(11, 21, 224, 315, 48);
        for (int i = 0; i < 3; ++i) add(12 + i, 355 + i * 106, 224, 100, 48);
        for (int i = 0; i < 2; ++i) {
            const int j = micId(i);
            const double y = 543 + i * 52.;
            add(j, 69, y, 239, 43);
            for (int k = 0; k < 3; ++k) add(j + 1 + k, 316 + 120 * k, y, 116, 43);
            add(34 + i, 20, y, 44, 43);
            add(25 + i, 700, y, 414, 43);
        }
        add(23, 865, 229, 101, 32);
        add(24, 972, 229, 79, 32);
        add(30, 1057, 229, 57, 32);
        add(31, 20, 282, 652, 250);
        add(32, 700, 272, 414, 201);
        add(33, 1016, 650, 100, 35);
        add(36, 700, 478, 414, 54);
    }
    int hit(double x, double y) const {
        for (int i = 1; i <= 36; ++i)
            if (box[i].inside(x, y)) return i;
        return 0;
    }
};
