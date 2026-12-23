// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// The same curve drives the sound and the line through its handles.
// Blend with a cubic of either sign for a monotone segment with
// endpoints fixed in time, including a release from mid-attack.
double course(double x, double bend) {
    const double a = bend > 0.0 ? 1.0 - x : x;
    const double cube = a * a * a;
    return lerp(x, bend > 0.0 ? 1.0 - cube : cube, abs(bend));
}
struct Contour {
    int stage = 0;
    double value = 0.0, phase = 0.0, from = 0.0;
    double up = .01, down = .001, out = .001, held = 1.0;
    double aim = 1.0, lag = 1.0, attack = 0.0, decay = 0.0, release = 0.0;
    void set(double sr, double a, double d, double s, double r, double first, double second,
             double last) {
        const double frame = 1000.0 / sr;
        up = frame / a;
        down = frame / d;
        out = frame / r;
        aim = s;
        lag = 1.0 - exp(-frame / 3.0);
        attack = first;
        decay = second;
        release = last;
    }
    void kill() {
        value = 0.0;
        stage = 0;
    }
    bool active() const { return stage != 0; }
    double level() const { return value; }
    void gate(bool on) {
        if (!on && (stage == 0 || stage == 4)) return;
        if (on) held = aim;
        phase = 0.0;
        from = value;
        stage = on ? 1 : 4;
    }
    double next() {
        if (stage == 0) return 0.0;
        held += lag * (aim - held);
        if (stage == 3)
            value = held;
        else {
            const double amount = stage == 1 ? up : stage == 2 ? down : out;
            phase = min(1.0, phase + amount);
            const double to = stage == 1 ? 1.0 : stage == 2 ? held : 0.0;
            const double bend = stage == 1 ? attack : stage == 2 ? decay : release;
            value = lerp(from, to, course(phase, bend));
            if (phase >= 1.0) {
                from = to;
                phase = 0.0;
                stage = stage == 4 ? 0 : stage + 1;
            }
        }
        return value;
    }
};
