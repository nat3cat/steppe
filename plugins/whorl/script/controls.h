// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

Entry typed;
double x = -10., y = -10., downX = 0., downY = 0., start = 0., start2 = 0.;
int hover = 0, grab = 0, focus = 0, which = 0, axis = 0;
bool moved = false, guide = false;
void editor(Editor& e) {
    e.size(1128, 664);
    e.keyInput();
}
const Param& control(int id) const {
    if (id == 1) return speed;
    if (id == 2) return direction;
    if (id == 3) return listen;
    if (id == 4) return hornGear;
    if (id == 5) return drumGear;
    if (id == 6) return hornSlow;
    if (id == 7) return hornFast;
    if (id == 8) return hornRamp;
    if (id == 9) return hornArm;
    if (id == 10) return hornMark;
    if (id == 11) return twin;
    if (id == 12) return drumSlow;
    if (id == 13) return drumFast;
    if (id == 14) return drumRamp;
    if (id == 15) return drumArm;
    if (id == 16) return drumMark;
    if (id == 17) return port;
    if (id == 18) return width;
    if (id == 19) return drive;
    if (id == 20) return split;
    if (id == 21) return wear;
    if (id == 22) return beam;
    if (id == 23) return distance;
    if (id == 24) return angle;
    if (id == 25) return reflection;
    if (id == 26) return wall;
    if (id == 27) return balance;
    if (id == 28) return mix;
    return output;
}
bool over(double a, double b, double w, double h) const {
    return x >= a && y >= b && x < a + w && y < b + h;
}
int sectionAt(int id) const {
    if (!over(switchX(id), switchY(id), switchW(id), switchH(id))) return -1;
    return floorToInt((x - switchX(id)) * segments(id) / switchW(id));
}
int hit() const {
    if (over(1073., 16., 38., 41.)) return 30;
    if (guide) return 0;
    for (int j = 1; j <= 5; ++j)
        if (sectionAt(j) >= 0) return j;
    for (int i = 0; i < 2; ++i) {
        if (over(stripX(i), 129., 177., 300.)) return 6 + i * 6 + floorToInt((y - 129.) / 50.);
        const double d = radial(x, y, i);
        if (d > 155.) continue;
        const double a = angle * pi / 360., r = micSpan(distance);
        if (hypot(abs(x - axle(i)) - r * sin(a), y - pivot + r * cos(a)) <= 19.) return 31 + i;
        if (d >= 96. && y <= pivot + 12.) return 31 + i;
        return 33 + i;
    }
    if (over(12., 491., 1104., 135.)) return 18 + floorToInt((x - 12.) / 92.);
    return 0;
}
void valueAt(Canvas& g, int id, double px, double py, double size, int tone) const {
    if (typed.field == id) {
        typed.draw(g, px, py, size, tone);
        return;
    }
    const double v = control(id).value() * units(id);
    const char* number = pct(id)                                       ? format("%.1f%%", v)
                         : id == 10 || id == 16 || id == 24            ? format("%.1f°", v)
                         : id == 9 || id == 15 || id == 23 || id == 26 ? format("%.1f cm", v)
                         : id == 8 || id == 14                         ? format("%.0f ms", v)
                         : id == 20                                    ? format("%.0f Hz", v)
                         : id == 29                                    ? format("%+.1f dB", v)
                                                                       : format("%.2f Hz", v);
    digits(g, number, px, py, size, tone, TextAlign::Center);
}
