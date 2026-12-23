// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

Projection plane;
Panorama mix, live, imageA, imageB;
Array<double, 16> a, b, saved;
bool snapshot = false, haveB = false, peakSaved = false;
double matchDb = 0.0;
int recent = -1;

void updatePlots() {
    const double fs = rate.get() > 0.0 ? rate.get() : 48000.0;
    if (recent != sessionId.get()) {
        mix.valid = false;
        mix.last = 0;
        if (!snapshot) {
            live.valid = false;
            live.last = 0;
        }
        recent = sessionId.get();
    }
    haveB = snapshot || connected.get();
    plane.fft.nyquist = min(fs * .5, 24000.0);
    plane.measure(mix, samples, clockA.get(), fs, average.index());
    if (connected.get() && !snapshot)
        plane.measure(live, sidechain, clockB.get(), fs, average.index());
    if (!connected.get() && !snapshot) {
        live.valid = false;
        live.last = 0;
    }
    plane.select(mix);
    if (screen.index() == 1) {
        if (broad.on()) {
            imageA.widen(mix);
            imageB.widen(live);
        } else {
            imageA.copy(mix);
            imageB.copy(live);
        }
    }
    for (int j = 0; j < 16; ++j) {
        a[j] = sourceA[j];
        b[j] = snapshot ? saved[j] : sourceB[j];
    }
    matchDb = haveB && reference.on() && a[2] > -120.0 && b[2] > -120.0
                  ? clamp(a[2] - b[2], -30.0, 30.0)
                  : 0.0;
}
void pin() {
    if (snapshot) {
        snapshot = false;
        live.valid = false;
        live.last = 0;
        return;
    }
    updatePlots();
    if (!mix.valid) return;
    live.copy(mix);
    for (int j = 0; j < 16; ++j) saved[j] = a[j];
    snapshot = true;
    peakSaved = peakMode.index() == 1;
}
double highHz() const { return min(22000.0, .999 * plane.fft.nyquist); }
double xAt(double f, double left, double right) const {
    return left + log(f / 15.0) / log(highHz() / 15.0) * (right - left);
}
double fAt(double u, double left, double right) const {
    return 15.0 * pow(highHz() / 15.0, clamp((u - left) / (right - left), 0.0, 1.0));
}
int columnAt(double f) const { return clamp(roundToInt(plane.fft.column(f)), 0, kColumns - 1); }
double dbAt(const Panorama& data, double f) const {
    if (!data.valid) return -140.0;
    const double k = plane.fft.column(f);
    const int j = min(kColumns - 2, floorToInt(k));
    return lerp(data.db[j], data.db[j + 1], k - j);
}
double loudness(const Array<double, 16>& values) const {
    return values[13] > 0.0 ? values[2] : -120.0;
}
int window() const { return scale.index() == 0 ? 150 : scale.index() == 1 ? 600 : 3000; }
int tick(int offset) const { return ((index.get() - 1 - offset) & 4095) * 6; }
int fillCount() const { return min(ticks.get(), window()); }
double secAt(double at) const {
    return clamp((758.0 - at) / 689.0, 0.0, 1.0) * (window() - 1) * .1;
}
