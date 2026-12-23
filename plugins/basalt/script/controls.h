// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

Panel face;
Entry number;
Plot plot;
Array<double, kBins> saved;
double cursorX = -1., cursorY = -1., originX = 0., originY = 0., origin = 0.;
double startRadius = 0., startDepth = 0., startTilt = 0.;
int hover = 0, focus = 0, grab = 0, chosen = -1, lock = -1;
bool reference = false, guide = false;
void editor(Editor& e) {
    e.size(1136, 690);
    e.keyInput();
}

const Param& control(int id) const {
    if (id == 1) return stage;
    if (id == 2) return drive;
    if (id == 3) return cut;
    if (id == 4) return bias;
    if (id == 5) return bass;
    if (id == 6) return mid;
    if (id == 7) return centre;
    if (id == 8) return treble;
    if (id == 9) return power;
    if (id == 10) return sag;
    if (id == 11) return cone;
    if (id == 12) return brake;
    if (id == 13) return breakup;
    if (id == 14) return edge;
    if (id == 15) return aKind;
    if (id == 16) return aRadius;
    if (id == 17) return aDepth;
    if (id == 18) return aAim;
    if (id == 19) return bKind;
    if (id == 20) return bRadius;
    if (id == 21) return bDepth;
    if (id == 22) return bAim;
    if (id == 23) return align;
    if (id == 24) return invert;
    if (id == 25) return balance;
    if (id == 26) return spread;
    if (id == 27) return listen;
    if (id == 28) return output;
    return quality;
}
bool active(int id) const { return id < 2 || id > 10 || stage.index() != 0; }
bool toggleId(int id) const { return id == 23 || id == 24; }
int options(int id) const {
    if (id == 1 || id == 11 || id == 29) return 4;
    if (id == 15 || id == 19) return 3;
    if (id == 27) return 5;
    return 0;
}
bool pct(int id) const {
    return id == 4 || id == 10 || (id >= 12 && id <= 14) || id == 16 || id == 20 || id == 25 ||
           id == 26;
}
bool angle(int id) const { return id == 18 || id == 22; }
bool depth(int id) const { return id == 17 || id == 21; }
bool numeric(int id) const { return id >= 1 && id <= 29 && !toggleId(id) && options(id) == 0; }
bool hot(int id) const { return focus == id || hover == id || grab == id; }
double atX(int mic) const { return distanceX(control(micId(mic) + 2).value()); }
double atY(int mic) const { return radiusY(mic, control(micId(mic) + 1).value()); }
double angleRad(int mic) const {
    return axisFor(mic) * control(micId(mic) + 3).value() * pi / 180.;
}
double lengthScale(int mic) const {
    const double v = sin(angleRad(mic));
    const double room = v < 0. ? atY(mic) - 288. : 500. - atY(mic);
    return clamp(room / (65. * max(.01, abs(v))), .44, 1.);
}
int closeTo(double x, double y) const {
    int best = 0;
    double weight = 520.;
    for (int i = 0; i < 2; ++i) {
        const double u = x - atX(i), v = y - atY(i);
        const double a = angleRad(i);
        const double along = u * cos(a) + v * sin(a), away = v * cos(a) - u * sin(a);
        const double d = u * u + v * v;
        const bool rear =
            along > 19. * lengthScale(i) && along < 72. * lengthScale(i) && abs(away) < 15.;
        const double score = (rear ? 70. + away * away : d) + (i == chosen ? -7. : 0.);
        if (score < weight) {
            weight = score;
            best = (rear ? 39 : 37) + i;
        }
    }
    return best;
}
void calculate() {
    Aim a, b;
    a.move(aKind.index(), aRadius.value(), aDepth.value(), aAim.value());
    b.move(bKind.index(), bRadius.value(), bDepth.value(), bAim.value());
    const double sr = srView.get();
    plot.update(sr > 0. ? sr : 48000., cone.index(), brake.value(), edge.value(), breakup.value(),
                a, b, align.on());
    plot.blendMics(balance.value(), invert.on());
}
void latch() {
    reference = !reference;
    if (reference) {
        calculate();
        for (int i = 0; i < kBins; ++i) saved[i] = plot.sum[i];
    }
}
