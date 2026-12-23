// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

Face face;
Orbit curve;
Sketch sketch;
Entry value;
int hover = 0, selected = -1, nearby = -1, focus = 0, held = 0, menu = -1, axis = -1;
double pointerX = -1., pointerY = -1., pressX = 0., pressY = 0., initialValue = .0, prevX = .0,
       prevY = .0;
bool guide = false;
void editor(Editor& e) {
    e.size(1080, 650);
    e.keyInput();
}

const Param& control(int id) const {
    if (id == 1) return mode;
    if (id == 2) return grid;
    if (id == 3) return rate;
    if (id == 4) return start;
    if (id == 5) return spread;
    if (id == 6) return drift;
    if (id == 7) return source;
    if (id == 8) return push;
    if (id == 9) return release;
    if (id == 10) return time;
    if (id == 11) return depth;
    if (id == 12) return voices;
    if (id == 13) return fan;
    if (id == 14) return offset;
    if (id == 15) return span;
    if (id == 16) return through;
    if (id == 17) return centre;
    if (id == 18) return sweep;
    if (id == 19) return notches;
    if (id == 20) return spacing;
    if (id == 21) return action;
    if (id == 22) return amount;
    if (id == 23) return feedback;
    if (id == 24) return twist;
    if (id == 25) return shade;
    if (id == 26) return low;
    if (id == 27) return invert;
    if (id == 28) return mix;
    if (id == 40) return power;
    return output;
}
bool numeric(int id) const {
    if (id < 3 || id > 29 || id == 7 || id == 16 || id == 21 || id == 27) return false;
    return face.box[id].w > 0.;
}
bool active(int id) const {
    if (id == 3) return grid.index() == 0;
    if (id == 6) return grid.index() != 14;
    if (id == 8 || id == 9) return source.index() != 0;
    if (id == 13) return voices.index() > 1;
    if (id == 20) return notches.index() > 1;
    return true;
}
bool percentage(int id) const {
    return id == 5 || id == 6 || id == 13 || id == 22 || id == 23 || id == 28;
}
double voicePosition(int i) const {
    const double advance = source.index() == 0 ? .0 : push * envelopeView.get() / 360.;
    const double fallback = 1. * i / voices.index() + advance;
    const double offset = grid.index() == 14 || speedHz.get() == 0. ? fallback : progress[i];
    return start / 360. + offset;
}
double shownCoordinate(int i) const {
    const double p = voicePosition(0);
    const double x = curve.pos(p, 0);
    return i == 0 ? x : lerp(x, curve.pos(p, 1), spread.value());
}
void shapePoint(int kind, int index, Array<double, 2>& xy) const {
    const double a = twoPi * index / points;
    xy[0] = sin(a);
    xy[1] = cos(a);
    if (kind == 1) xy[1] = xy[0];
    if (kind == 2) xy[1] = -xy[0];
    if (kind == 3) xy[1] = .85 * sin(2 * a);
    if (kind == 4) {
        xy[0] = .68 * sin(a) + .32 * cos(3 * a);
        xy[1] = .56 * cos(a) + .43 * sin(2 * a + .65);
    }
    if (kind == 5) {
        const Array<double, 12> level = {1, 1, 1, -1, -1, -1, 1, 1, -1, -1, 1, -1};
        xy[0] = level[index];
        xy[1] = level[(index + 4) % points];
    }
    xy[0] = roundToInt(xy[0] * 10000.) / 10000.;
    xy[1] = roundToInt(xy[1] * 10000.) / 10000.;
}
int matchKnot(double x, double y) const {
    int closest = -1;
    double best = 215.;
    for (int i = 0; i < points; ++i) {
        const double dx = x - coordX(curve.x[i]), dy = y - coordY(curve.y[i]);
        if (dx * dx + dy * dy < best) {
            closest = i;
            best = dx * dx + dy * dy;
        }
    }
    return closest;
}
