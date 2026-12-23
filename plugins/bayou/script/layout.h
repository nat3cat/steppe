// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

constexpr int green = 0x183934, bark = 0x152624, dark = 0x0a1918, teal = 0x2e625b;
constexpr int mint = 0x8fd0a7, leaf = 0xc6dbb0, honey = 0xfbb55d;
constexpr int cream = 0xfff0cf, bone = 0xe7dfc1, steel = 0xabbea6, dull = 0x54726a;
constexpr int copper = 0x9c4026;
constexpr int lowKey = 24, nKeys = 73;
int light(int bank) { return bank == 0 ? honey : mint; }
double rack(int bank) { return 16. + 419. * bank; }
double rankX(int bank, int i) { return rack(bank) + 32. + 43. * i; }
double barY(double v) { return 170. + 18.5 * v; }
double wireX(int i) { return 67. + 97. * i; }
int knob(int mode, int i) {
    const Array<int, 12> layout = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    const Array<int, 12> build = {1, 13, 14, 15, 16, 17, 18, 2, 19, 20, 11, 12};
    return mode == 0 ? layout[i] : build[i];
}
double knX(int i) { return 68. + 92. * i; }
double units(int id) {
    if (id == 4 || id == 6 || id == 7 || id == 12 || id == 18 || id == 19 || id == 22 || id >= 23)
        return 1.;
    return 100.;
}
int pullID(int bank, int i) { return 23 + bank * 9 + i; }
int bankOf(int id) { return idiv(id - 23, 9); }
double sectionX(int i) {
    if (i == 50) return 199.;
    if (i == 51) return 877.;
    if (i == 52) return 1022.;
    return 877.;
}
double sectionY(int i) { return i == 50 ? 17. : i == 51 || i == 52 ? 111. : i == 53 ? 202. : 299.; }
double sectionW(int i) { return i == 50 ? 244. : i == 51 ? 137. : i == 52 ? 94. : 239.; }
double sectionH(int i) { return i == 50 ? 35. : i == 54 ? 39. : 32.; }
int positions(int i) { return i == 52 ? 2 : i == 53 ? 7 : 3; }
int wireSet(int preset, int i) {
    const Array<int, 9> frost = {-12, 7, 0, 12, 19, 24, 29, 31, 38};
    const Array<int, 9> brass = {-12, -5, 0, 5, 7, 10, 14, 17, 19};
    const Array<int, 9> overtone = {-12, 7, 0, 12, 16, 19, 22, 26, 30};
    if (preset == 1) return frost[i];
    if (preset == 2) return brass[i];
    if (preset == 3) return overtone[i];
    return stepOf(i);
}
