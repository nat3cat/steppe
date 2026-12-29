// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

constexpr int casework = 0x162521, hoverTile = 0x324944, print = 0xe3eee2, faint = 0xadc0b0,
              ink = 0x071817;
constexpr int sprig = 0x8bdbb5;
constexpr int pine = 0x275f52, well = 0x091f1c, nearBlack = 0x081b18, rule = 0x304941;
constexpr int cream = 0xfff6d8, jade = 0xc6f28f, smoke = 0x98b7a7, clay = 0xf69063,
              azure = 0x91dfda;
constexpr double dialX = 361.0, dialY = 731.0, radius = 606.0, sweep = 0.508;
constexpr int kFirstTrim = 13, kLastTrim = 24;
double keyboardX(int k) {
    const Array<double, 12> west = {0., .90, 1., 2.10, 2., 3., 3.86, 4., 5., 5., 6.14, 6.};
    return 19.5 + 17. * (7. * (idiv(k, 12) - 1) + west[k % 12]);
}
bool sharpKey(int k) {
    const int pc = k % 12;
    return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
}
double keyboardLeft(int k) { return keyboardX(k) - (sharpKey(k) ? 5.5 : 0.); }
int atKey(double x, double y) {
    if (x < 19.5 || x >= 988.5 || y < 554. || y >= 621.) return 0;
    for (int j = 1; j >= 0; --j) {
        if (j == 1 && y >= 594.) continue;
        for (int k = 12; k <= 108; ++k) {
            if (sharpKey(k) != (j == 1)) continue;
            const double a = keyboardLeft(k);
            if (x >= a && x < a + (j == 1 ? 11. : 17.)) return k;
        }
    }
    return 0;
}
double edge(int id) {
    const Array<double, 10> x = {19., 116., 217., 330., 435., 569., 656., 764., 882., 989.};
    return x[id - 1];
}
int menuCount(int id) {
    if (id == 1 || id == 5) return 5;
    if (id == 6) return 12;
    if (id == 10) return kTuningCount;
    return 0;
}
double menuWest(int id) { return id == 10 ? 216. : edge(id); }
double menuNorth(int id) { return id == 10 ? 58. : 450. - menuCount(id) * 27.; }
double menuWidth(int id) { return id == 10 ? 166. : id == 6 ? 85. : 134.; }

struct Reading {
    Array<double, 32> modes;
    Array<double, 1536> history;
    double now = 0., current = 0., reference = 0., error = 0., rate = 0., volume = -120., fit = 0.,
           b = 0.;
    int target = 0, count = 0, next = 0;
    bool valid() const { return target > 0; }
    int color(double tolerance) const {
        return target == 0 ? smoke : abs(error) <= tolerance ? jade : error < 0. ? azure : clay;
    }
};
