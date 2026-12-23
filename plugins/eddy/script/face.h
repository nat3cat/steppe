// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

constexpr int deep = 0x100f1c, night = 0x181626, well = 0x141320, plum = 0x242236, panel = 0x2c293f;
constexpr int high = 0x39354d, hair = 0x46405c, pale = 0xb3accb, dim = 0x827b9e, light = 0xfff6e7;
constexpr int xInk = 0x6bedd5, yInk = 0xff866c, gold = 0xffd063, purple = 0xc6a8ff,
              black = 0x100e18;
constexpr double cx = 243., cy = 300., radius = 177., waveX = 531., waveW = 506., swingY = 23.;
constexpr int fields = 43;
double laneY(int c) { return c == 0 ? 111. : 174.; }
double coordX(double x) { return cx + radius * x; }
double coordY(double y) { return cy - radius * y; }
void panelFill(Canvas& g, double x, double y, double w, double h, double r, int fill) {
    g.fillStyle(fill);
    g.fillRoundRect(x, y, w, h, r);
}
void dot(Canvas& g, double x, double y, double r, int fill) {
    g.fillStyle(fill);
    g.fillCircle(x, y, r);
}
void ring(Canvas& g, double x, double y, double r, int color, double width) {
    g.setStroke(color, width);
    g.strokeCircle(x, y, r);
}
int inkFor(int i) { return i == 0 ? xInk : i == 1 ? yInk : i == 2 ? purple : gold; }
struct BoxArea {
    double x = 0., y = 0., w = 0., h = 0.;
    double mid() const { return x + .5 * w; }
    double centre() const { return y + .5 * h; }
    int index(double ptr, int n) const { return clamp(floorToInt(n * (ptr - x) / w), 0, n - 1); }
    bool inside(double u, double v) const {
        return w > 0. && u >= x && u < x + w && v >= y && v < y + h;
    }
};
struct Face {
    Array<BoxArea, fields> box;
    void add(int id, double x, double y, double w, double h) {
        box[id].x = x;
        box[id].y = y;
        box[id].w = w;
        box[id].h = h;
    }
    void row(int at, int count, double x, double y, double width, double height, double gap) {
        const double w = (width + gap) / count;
        for (int i = 0; i < count; ++i) add(at + i, x + w * i, y, w - gap, height);
    }
    void place(int type) {
        for (BoxArea& item : box) item.w = 0.;
        add(1, 267, 14, 467, 42);
        add(16, 798, 14, 169, 42);
        add(30, 979, 14, 81, 42);
        row(2, 5, 482, 237, 578, 55, 7);
        add(7, 482, 302, 224, 50);
        add(8, 713, 302, 108, 50);
        add(9, 828, 302, 114, 50);
        if (type == 0) row(10, 4, 482, 361, 578, 104, 0);
        if (type == 1) row(14, 2, 482, 361, 289, 104, 0);
        if (type == 2) row(17, 4, 482, 361, 578, 104, 0);
        if (type == 3) {
            add(22, 482, 361, 145, 104);
            add(21, 643, 389, 260, 53);
        }
        if (type != 3)
            row(23, 4, 482, 475, 578, 56, 7);
        else
            add(26, 922, 475, 138, 56);
        add(27, 482, 543, 100, type == 0 ? 30 : 65);
        if (type == 0) add(40, 482, 578, 100, 30);
        add(28, 589, 543, 309, 65);
        add(29, 905, 543, 155, 65);
        row(31, 6, 20, 543, 446, 65, 5);
        row(37, 3, 208, 492, 244, 28, 6);
    }
    int hit(double x, double y) const {
        for (int i = 1; i < fields; ++i)
            if (box[i].inside(x, y)) return i;
        return 0;
    }
};

// A pencil stroke has its own clock. Put the twelve knots at equal
// distances along the closed stroke, irrespective of the mouse speed.
struct Sketch {
    Array<double, 512> u, v, length;
    int n = 0;
    void append(double x, double y) {
        const double a = clamp((x - cx) / radius, -1., 1.), b = clamp((cy - y) / radius, -1., 1.);
        double d = 0.;
        if (n > 0) {
            const double dx = a - u[n - 1], dy = b - v[n - 1];
            d = sqrt(dx * dx + dy * dy);
            if (d < .013) return;
            if (n >= 510) {
                for (int j = 1; j < 255; ++j) {
                    u[j] = u[j * 2];
                    v[j] = v[j * 2];
                    length[j] = length[j * 2];
                }
                n = 255;
            }
        }
        u[n] = a;
        v[n] = b;
        length[n] = n > 0 ? length[n - 1] + d : 0.;
        ++n;
    }
    bool close() {
        if (n < 2 || length[n - 1] < .12) return false;
        const double dx = u[0] - u[n - 1], dy = v[0] - v[n - 1];
        u[n] = u[0];
        v[n] = v[0];
        length[n] = length[n - 1] + sqrt(dx * dx + dy * dy);
        ++n;
        return true;
    }
};
