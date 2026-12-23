// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

PianoKeys keyboard;
Entry typed;
double x = -10., y = -10., downX = 0., downY = 0., start = 0., lastX = 0., lastY = 0.;
int page = 0, hover = 0, grab = 0, focus = 0, holding = -1;
bool guide = false, moved = false;
int digitsFor = -1, place = 0;
Array<int, 9> newBars;
void editor(Editor& e) {
    e.size(1148, 664);
    e.keyInput();
}
void layKeys() {
    keyboard.lay(lowKey, nKeys, 18., 1130., .59);
    keyboard.top = 524.;
    keyboard.bottom = 624.;
    keyboard.blackLength = 63.;
}
const Param& control(int id) const {
    if (id == 1) return swell;
    if (id == 2) return tone;
    if (id == 3) return click;
    if (id == 4) return release;
    if (id == 5) return impact;
    if (id == 6) return fall;
    if (id == 7) return pace;
    if (id == 8) return stereo;
    if (id == 9) return amount;
    if (id == 10) return drive;
    if (id == 11) return inertia;
    if (id == 12) return output;
    if (id == 13) return velocity;
    if (id == 14) return leakage;
    if (id == 15) return pickup;
    if (id == 16) return eccentric;
    if (id == 17) return train;
    if (id == 18) return reference;
    if (id == 19) return angle;
    if (id == 20) return radius;
    if (id == 21) return blendAB;
    if (id == 22) return splitKey;
    if (id <= 49) return pull(bankOf(id), (id - 23) % 9);
    if (id == 50) return routing;
    if (id == 51) return harmonic;
    if (id == 52) return relay;
    if (id == 53) return scanner;
    return rotor;
}
bool over(double a, double b, double w, double h) const {
    return x >= a && x < a + w && y >= b && y < b + h;
}
int segment(int id) const {
    return clamp(floorToInt((x - sectionX(id)) * positions(id) / sectionW(id)), 0,
                 positions(id) - 1);
}
int hit() const {
    if (over(1091., 11., 45., 46.)) return 55;
    if (guide) return 0;
    if (over(779., 15., 297., 39.)) return 56 + floorToInt((x - 779.) / 99.);
    for (int i = 50; i <= 54; ++i)
        if (over(sectionX(i), sectionY(i), sectionW(i), sectionH(i))) return i;
    if (routing.index() != 2 && over(459., 10., 304., 47.)) return 21 + routing.index();
    if (over(16., 524., 1116., 101.)) return 59;
    for (int i = 0; i < 2; ++i) {
        const double a = rack(i);
        if (over(a + 10., 81., 95., 34.)) return 60 + i;
        if (over(a + 106., 80., 184., 36.)) return 62 + i;
        if (over(a + 293., 81., 57., 34.)) return 64 + i;
        if (over(a + 351., 81., 51., 34.)) return 66 + i;
        if (over(a + 10.5, 123., 387., 218.)) return pullID(i, floorToInt((x - a - 10.5) / 43.));
    }
    if (page < 2) {
        if (over(22., 374., 1104., 132.)) return knob(page, floorToInt((x - 22.) / 92.));
    } else {
        if (over(18.5, 374., 873., 132.)) return pullID(2, floorToInt((x - 18.5) / 97.));
        if (over(908., 384., 206., 112.)) return 68 + floorToInt((y - 384.) / 28.);
    }
    return 0;
}
bool selected(int id) const { return focus == id || hover == id || grab == id; }
bool available(int id) const {
    if ((id == 5 || id == 6 || id == 52) && !harmonic.index()) return false;
    if ((id == 7 || id == 8) && !scanner.index()) return false;
    if ((id == 10 || id == 11 || id == 19 || id == 20) && amount.value() <= 0.) return false;
    return true;
}
void valueAt(Canvas& g, int id, double a, double b, int col) const {
    if (typed.field == id) {
        typed.draw(g, a, b, 14., col);
        return;
    }
    const double v = control(id).value() * units(id);
    const char* value = id == 4 || id == 6 ? format("%.0f ms", v)
                        : id == 7          ? format("%.2f Hz", v)
                        : id == 18         ? format("%.1f Hz", v)
                        : id == 12         ? format("%+.1f dB", v)
                        : id == 19         ? format("%.0f°", v)
                        : id == 20         ? format("%.1f cm", v)
                        : id >= 41         ? format("%+d", roundToInt(v))
                                           : format("%.1f%%", v);
    digits(g, value, a, b, 13., col, TextAlign::Center);
}
