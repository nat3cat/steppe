// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

constexpr int wood = 0x371f1d, walnut = 0x61352a, edge = 0x23191a, bolt = 0x67524a, face = 0x30272a;
constexpr int label = 0xffedd0, cream = 0xf6dfbd, bronze = 0xc4a583, red = 0xff8955,
              blue = 0x7cdad1;
constexpr int pale = 0xe7cbaa, brown = 0x39251e, black = 0x19161a, signal = 0xfed97c;
constexpr double pivot = 279.;
int hue(int i) { return i == 0 ? red : blue; }
double axle(int i) { return i == 0 ? 377. : 751.; }
double radial(double x, double y, int i) { return hypot(x - axle(i), y - pivot); }
double bearing(double x, double y, int i) {
    const double degrees = atan2(x - axle(i), pivot - y) * 360. / twoPi;
    return degrees < 0. ? 360. + degrees : degrees;
}
double micSpan(double metres) { return 105. + 37. * log(metres / .36) / log(3. / .36); }
double sweepSize(double metres) { return 33. + 173. * metres; }
double stripX(int i) { return i == 0 ? 30. : 921.; }
double stripY(int j) { return 129. + 50. * j; }
double potX(int j) { return 58. + 92. * j; }
double switchX(int id) {
    return id == 1 ? 231. : id == 2 ? 521. : id == 3 ? 818. : id == 4 ? 120. : 681.;
}
double switchY(int id) { return id <= 3 ? 16. : 440.; }
double switchW(int id) { return id == 1 ? 265. : id == 2 ? 273. : id == 3 ? 235. : 424.; }
double switchH(int id) { return id <= 3 ? 41. : 31.; }
int segments(int id) { return id == 1 || id == 3 ? 3 : 4; }
bool pct(int id) {
    return id == 11 || id == 17 || id == 18 || id == 19 || id == 21 || id == 22 || id == 25 ||
           id == 27 || id == 28;
}
double units(int id) { return id == 9 || id == 15 || id == 23 || id == 26 || pct(id) ? 100. : 1.; }
bool logarithmic(int id) {
    return id == 6 || id == 7 || id == 8 || id == 12 || id == 13 || id == 14 || id == 20;
}
