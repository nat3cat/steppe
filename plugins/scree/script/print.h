// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Keep a page for Freeze. The FFT and all measurements keep running
// while the user draws or takes a print from this particular sound.
struct Page {
    Array<float, kMaxBin + 1> main, cut, aux;
    Array<double, 41> print;
    double step = 0.0, age = 0.0, high = 0.0, random = 0.0, detector = -120.0;
    int end = 0;
    bool key = false;
    double read(double f, int view) const {
        if (step <= 0.0 || age <= 0.0 || f > end * step || end <= 1)
            return view == 1 ? 0.0 : -120.0;
        const double u = clamp(f / step, 0.0, end * 1.0);
        const int k = min(end - 1, floorToInt(u));
        const double a = u - k;
        if (view == 1) return lerp(cut[k], cut[k + 1], a);
        if (view == 2) return lerp(aux[k], aux[k + 1], a);
        return lerp(main[k], main[k + 1], a);
    }
};
Page page;
bool frozen = false;
void copyPage() {
    if (frozen) return;
    page.step = binHz.get();
    page.end = binEnd.get();
    page.age = measured.get();
    page.high = maximum.get();
    page.random = density.get();
    page.detector = score.get();
    page.key = available.get();
    for (int k = 0; k <= page.end; ++k) {
        page.cut[k] = reductionDb[k];
        page.main[k] = curve[k];
        page.aux[k] = other[k];
    }
    for (int j = 0; j <= 40; ++j) page.print[j] = background[j];
}
bool recorded = false;
bool possible() const {
    if (page.age < .35) return false;
    for (int j = 0; j <= 40; ++j)
        if (page.print[j] > -96.0) return true;
    return false;
}
void capture(bool reset) {
    copyPage();
    if (!reset && !possible()) return;
    if (reset) {
        for (int i = 0; i <= 40; ++i) contour[i].colour.reset();
        recorded = false;
        return;
    }
    // Integrate density over the width each point represents. Preserve
    // level separately so one knob can move the measured floor up or down.
    double energy = 0.0, width = 0.0;
    for (int i = 0; i <= 40; ++i) {
        const double w = lineHz(i) * (i == 40 ? .5 : 1.0);
        energy += w * dbToGain(2.0 * page.print[i]);
        width += w;
    }
    const double equivalent = clamp(powerDb(energy / width), -96.0, 0.0);
    threshold.edit(equivalent);
    for (int i = 0; i <= 40; ++i) contour[i].colour.edit(page.print[i] - equivalent);
    recorded = true;
}
bool coloured() const {
    for (int i = 0; i <= 40; ++i)
        if (abs(contour[i].colour.value()) > .001) return true;
    return false;
}

Array<double, 41> previous;
int brush = 0, origin = 0;
double ink = 0.0;
bool undoable = false;
void saveStroke() {
    for (int j = 0; j <= 40; ++j) previous[j] = contour[j].weight;
    undoable = true;
}
void undo() {
    if (!undoable) return;
    for (int j = 0; j <= 40; ++j) {
        const double n = contour[j].weight;
        contour[j].weight.edit(previous[j]);
        previous[j] = n;
    }
}
void replace(int operation) {
    saveStroke();
    for (int j = 0; j <= 40; ++j) {
        const double mean =
            .25 * (previous[max(0, j - 1)] + 2.0 * previous[j] + previous[min(40, j + 1)]);
        contour[j].weight.edit(operation == 0   ? 1.0
                               : operation == 1 ? 0.0
                               : operation == 2 ? mean
                                                : 1.0 - previous[j]);
    }
}
void sweep(int n, double gain) {
    const int width = abs(n - brush);
    if (!width) contour[n].weight.edit(gain);
    for (int i = 1; i <= width; ++i) {
        const int k = brush + (n < brush ? -i : i);
        contour[k].weight.edit(lerp(ink, gain, 1.0 * i / width));
    }
    ink = gain;
    brush = n;
}
void isolate(int n) {
    for (int i = 0; i <= 40; ++i) {
        const int distance = max(0, max(min(origin, n) - i, i - max(origin, n)));
        contour[i].weight.edit(distance == 0 ? 1.0 : distance == 1 ? .5 : 0.0);
    }
}
