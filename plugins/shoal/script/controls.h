// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

Desk desk;
View view;
SampleTuner tuner;
Entry value;
Array<bool, kZones> linked;
Array<double, kZones> values;
int current = 0, target = 0, hover = 0, focus = 0, soundKey = -1, edge = -1, lastPad = -1;
int anchor = 0, menu = -1, feedback = 0, rangeMode = 0, fromKey = 0, fromVel = 0, oldLo = 0,
    oldHi = 0, oldSoft = 0, oldLoud = 0, oldRoot = 0;
bool guide = false, fitted = false;
double mx = -1.0, my = -1.0, startX = .0, startY = .0, original = .0;

void editor(Editor& e) {
    e.size(1152, 720);
    e.keyInput();
    desk.place();
    linked[current] = true;
    for (int i = 0; i < kZones; ++i) e.file(fileAt(i), padX(i), padY(i) + 75, 140, 26);
}
const Param& setting(int id, int i) const {
    const Zone& z = zones[i];
    if (id == 1) return order;
    if (id == 2) return transpose;
    if (id == 3) return bend;
    if (id == 4) return scatter;
    if (id == 5) return brightness;
    if (id == 6) return chokeTime;
    if (id == 7) return mirror;
    if (id == 8) return output;
    if (id == 10) return z.role;
    if (id == 11 || id == 12) return z.monitor;
    if (id == 13) return z.bus;
    if (id == 14) return z.invert;
    if (id == 15) return z.reverse;
    if (id == 16) return snap;
    if (id == 18) return z.mode;
    if (id == 20) return z.begin;
    if (id == 21) return z.end;
    if (id == 22) return z.loopIn;
    if (id == 23) return z.loopOut;
    if (id == 24) return z.splice;
    if (id == 25) return z.level;
    if (id == 26) return z.pan;
    if (id == 27) return z.pitch;
    if (id == 28) return z.tone;
    if (id == 29) return z.velocity;
    if (id == 30) return z.offset;
    if (id == 31) return z.attack;
    if (id == 32) return z.decay;
    if (id == 33) return z.release;
    if (id == 34) return z.root;
    if (id == 35) return z.low;
    if (id == 36) return z.high;
    if (id == 37) return z.feather;
    if (id == 38) return z.track;
    if (id == 39) return z.soft;
    if (id == 40) return z.loud;
    if (id == 41) return z.blend;
    if (id == 42) return z.take;
    return z.cut;
}
bool numeric(int i) const {
    return (i >= 2 && i <= 6) || i == 8 || i == 13 || (i >= 20 && i <= 43);
}
bool enabled(int id) const {
    const int k = zones[current].mode.index();
    if (id == 22 || id == 23) return k >= 2;
    if (id == 24) return k == 2;
    if (id == 33) return k != 0;
    if (id == 17 || id == 19) return fileAt(current).loaded();
    return true;
}
int amount() const {
    int n = 0;
    for (int i = 0; i < kZones; ++i)
        if (linked[i] || i == current) ++n;
    return n;
}
double boundary(int id, int frames) const {
    const Zone& z = zones[current];
    if (id == 20) return z.first(frames);
    if (id == 21) return z.past(frames);
    if (id == 22) return z.a(frames);
    return z.b(frames);
}
double fx(int id) const {
    const int n = fileAt(current).frames();
    return sampleX + sampleW * boundary(id, n) / max(1, n);
}
int edgeAt(double x, double y) const {
    if (!fileAt(current).loaded()) return -1;
    if (y < sampleY || y > sampleY + sampleH || x < sampleX - 5 || x > sampleX + sampleW + 5)
        return -1;
    int best = -1;
    double distance = 10.0;
    for (int i = 20; i < 24; ++i) {
        if (!enabled(i)) continue;
        const double d = abs(x - fx(i));
        if (d < distance || (d == distance && y > sampleY + .5 * sampleH)) {
            best = i;
            distance = d;
        }
    }
    return best;
}
