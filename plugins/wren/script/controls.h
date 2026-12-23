// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

Entry entry;
Temperament grid;
Reading screen;
bool paused = false, guide = false, temper = false, narrow = false, moved = false;
double x = -1., y = -1., downX = 0., downY = 0., startValue = 0.;
int focus = 0, grab = 0, menu = 0, pointed = 0;

void editor(Editor& e) {
    e.size(1008, 650);
    e.keyInput();
}
const Param& setting(int id) const {
    if (id == 1) return channel;
    if (id == 2) return gate;
    if (id == 3) return response;
    if (id == 4) return window;
    if (id == 5) return tuning;
    if (id == 6) return tonic;
    if (id == 7) return stretch;
    if (id == 8) return concert;
    if (id == 9) return level;
    if (id == 10) return course;
    if (id == 11) return fixed;
    if (id == 12) return monitor;
    if (id == 13) return dC;
    if (id == 14) return dCs;
    if (id == 15) return dD;
    if (id == 16) return dEb;
    if (id == 17) return dE;
    if (id == 18) return dF;
    if (id == 19) return dFs;
    if (id == 20) return dG;
    if (id == 21) return dAb;
    if (id == 22) return dA;
    if (id == 23) return dBb;
    return dB;
}
bool active(int id) const {
    if (id < 1 || id > kLastTrim) return false;
    if (id == 6) return tuning.index() > 0 && tuning.index() < 4;
    if (id == 9) return monitor.index() >= 2;
    if (id >= kFirstTrim) return temper && tuning.index() == 4;
    return true;
}
bool over(double a, double b, double w, double h) const {
    return x >= a && y >= b && x < a + w && y < b + h;
}
int fieldAt() const {
    if (over(216, 12, 166, 44)) return 10;
    if (over(390, 12, 170, 44)) return 11;
    if (over(601, 12, 330, 44)) return 12;
    if (over(19, 453, 970, 61)) {
        for (int i = 1; i < 10; ++i)
            if (x < edge(i + 1)) return i;
    }
    if (temper && over(42, 297, 924, 130)) return kFirstTrim + floorToInt((x - 42.) / 77.);
    return 0;
}
void readScreen() {
    configure(grid);
    if (paused) return;
    screen.now = seconds.get();
    screen.current = frequencyIn;
    screen.target = noteIn.index();
    screen.reference = aim;
    screen.error = difference;
    screen.rate = beat;
    screen.volume = strength;
    screen.fit = confidence;
    screen.count = heard.index();
    screen.b = stiffness;
    screen.next = location.get();
    for (int i = 0; i < 32; ++i) screen.modes[i] = strobe[i];
    // Stop when the rest of the ring predates the visible strip.
    for (int j = 0; j < 512; ++j) {
        const int i = (screen.next - 1 - j) & 511;
        screen.history[i] = trail[i];
        if (screen.now - screen.history[i] > 5. || screen.history[i] <= 0.) break;
        screen.history[512 + i] = trail[512 + i];
        screen.history[1024 + i] = trail[1024 + i];
    }
}
bool openString(int k) const {
    const int system = course.index();
    if (system < 2) return false;
    for (int i = 0; i < strings(system); ++i)
        if (stringNote(system, i) == k) return true;
    return false;
}
