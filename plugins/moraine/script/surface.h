// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

constexpr int ink = 0x122632, well = 0x0a1822, mark = 0x203947, hint = 0x9fb4bd, ice = 0xe9f9f6;
constexpr int blue = 0x82c8ff, mint = 0x78f2ce, gold = 0xffc275, coral = 0xff8a74,
              violet = 0xb7adff;
constexpr int dim = 0x849ea9;
constexpr int deck = 0x1a303b, rail = 0x3d5861, slate = 0x44606b, hoverFill = 0x304f5d;
constexpr int steel = 0xb1c6c7, green = 0x78dac0, copper = 0xf6997f;
constexpr double west = 22.0, east = 1082.0, spanX = 1060.0;

struct Field {
    double x = 0.0, y = 0.0, w = 0.0, h = 0.0;
    int count = 0;
    bool hit(double u, double v) const { return u >= x && v >= y && u < x + w && v < y + h; }
    double centre() const { return x + .5 * w; }
    double middle() const { return y + .5 * h; }
    int choiceAt(double u) const { return clamp(floorToInt((u - x) * count / w), 0, count - 1); }
};

struct Surface {
    Array<Field, 48> box;
    PianoKeys piano;
    void put(int i, double x, double y, double w, double h, int n = 0) {
        Field& b = box[i];
        b.x = x;
        b.y = y;
        b.w = w;
        b.h = h;
        b.count = n;
    }
    void set(bool slices, int motion) {
        for (Field& b : box) b.w = 0.0;
        put(1, 533, 13, 268, 34, 3);
        put(2, 814, 13, 178, 34, 2);
        put(3, 1005, 13, 78, 34);
        put(4, 21, 315, 83, 30);
        put(5, 111, 315, 91, 30);
        if (slices) {
            put(6, 215, 315, 95, 30);
            put(7, 317, 315, 71, 30);
            put(8, 401, 315, 107, 30);
            put(9, 515, 315, 126, 30);
            put(10, 648, 315, 92, 30);
        } else {
            put(11, 215, 315, 95, 30);
            put(12, 317, 315, 71, 30);
            for (int i = 0; i < 4; ++i) put(13 + i, 401 + i * 137, 315, 130, 30);
            put(17, 949, 315, 134, 30);
        }
        put(18, 21, 362, 102, 32);
        put(19, 130, 362, 101, 32);
        put(20, 244, 362, 238, 32, 3);
        for (int i = 0; i < 5; ++i) put(21 + i, 495 + i * 119, 362, 112, 32);
        if (motion == 0) {
            put(26, 34, 461, 105, 111);
            put(27, 245, 461, 105, 111);
            put(28, 160, 487, 64, 64);
        } else {
            put(29, 25, 446, 123, 30);
            put(30, 155, 446, 91, 30);
            if (motion == 2) put(31, 253, 446, 112, 30);
            for (int i = 0; i < 3; ++i) put(32 + i, 23 + i * 116, 490, 110, 56);
            if (motion == 2)
                for (int i = 0; i < 3; ++i) put(35 + i, 23 + i * 116, 560, 110, 56);
        }
        for (int i = 0; i < 4; ++i) put(38 + i, 406 + 72 * i, 500, 68, 27);
        put(42, 406, 538, 285, 26, 4);
        for (int i = 0; i < 3; ++i) put(43 + i, 400 + i * 99, 570, 97, 53);
        put(46, 735, 564, 124, 59);
        put(47, 878, 564, 124, 59);
        piano.top = 641.0;
        piano.bottom = 690.0;
        piano.blackLength = 29.0;
        piano.lay(24, 85, 21, 1083, .574);
    }
    int at(double x, double y) const {
        for (int i = 1; i < 48; ++i)
            if (box[i].hit(x, y)) return i;
        return 0;
    }
};

struct Zoom {
    double a = 0.0, b = 1.0;
    int frames = 0, revision = -1;
    void reset(const AudioFile& f) {
        if (revision != f.revision()) {
            revision = f.revision();
            frames = f.frames();
            a = 0.0;
            b = frames;
        }
    }
    double x(double frame) const { return west + spanX * (frame - a) / max(1.0, b - a); }
    double frame(double pos) const { return a + (pos - west) * (b - a) / spanX; }
    double bar(double p) const { return west + spanX * p / max(1, frames); }
    void set(double lo, double size) {
        const double width = min(max(24.0, size), frames * 1.0);
        a = clamp(lo, 0.0, frames - width);
        b = a + width;
    }
    void scale(double steps, double u) {
        const double w = clamp((b - a) * exp2(-steps * .48), min(24.0, 1.0 * frames), 1.0 * frames);
        set(frame(u) - w * (u - west) / spanX, w);
    }
};

void plaque(Canvas& g, double x, double y, double w, double h, int color) {
    g.fillStyle(color);
    g.fillRoundRect(x, y, w, h, 4.5);
}
void triangle(Canvas& g, double ax, double ay, double bx, double by, double cx, double cy,
              int color) {
    g.fillStyle(color);
    g.beginPath();
    g.moveTo(ax, ay);
    g.lineTo(bx, by);
    g.lineTo(cx, cy);
    g.closePath();
    g.fill();
}
