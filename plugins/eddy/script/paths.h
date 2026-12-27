// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Move the read position along one short arc at a time. At most one
// quarter frame per frame keeps large edits from reversing the transport.
struct Arc {
    double at = 0.0, inc = 0.0;
    bool hurried = false;  // it would go faster than it may
    void set(double target, bool now) {
        if (now) at = target;
        inc = (target - at) / quantum;
    }
    void seek(double samples, bool now, double speed) {
        const double next = max(4.0, samples);
        if (now) at = next;
        const double move = (next - at) * speed;
        hurried = abs(move) > .25 * quantum;
        inc = clamp(move / quantum, -.25, .25);
    }
    double step() {
        at += inc;
        return at;
    }
    void land(int frames) { at += inc * frames; }
};

struct Tape {
    Buffer<double> data;
    int size = 0, index = 0;
    void prepare(int n) {
        size = n;
        data.resize(n);
        data.fill(.0);
    }
    void write(double x) {
        data[index] = x;
        if (++index >= size) index = 0;
    }
    double read(double lag) const {
        const double d = clamp(lag, 4.0, size - 5.0);
        const int k = floorToInt(d);
        int p = index - k + 3;
        if (p < 0) p += size;
        const double a = data[p];
        if (--p < 0) p += size;
        const double b = data[p];
        if (--p < 0) p += size;
        const double c = data[p];
        if (--p < 0) p += size;
        const double l = data[p];
        const double t = d - k;
        if (t == 0.) return l;
        if (--p < 0) p += size;
        const double r = data[p];
        if (--p < 0) p += size;
        const double f = data[p];
        if (--p < 0) p += size;
        const double g = data[p];
        if (--p < 0) p += size;
        const double h = data[p];

        // The symmetric form of the eight-point Lagrange polynomial.
        // Factor the even differences once on each side of the midpoint.
        const double z = t * (t - 1), q = t - .5;
        const double l2 = c - 2 * l + r, r2 = l - 2 * r + f;
        const double l4 = b - 4 * (c + r) + 6 * l + f, r4 = c - 4 * (l + f) + 6 * r + g;
        const double l6 = a - 6 * (b + f) + 15 * (c + r) - 20 * l + g;
        const double r6 = b - 6 * (c + g) + 15 * (l + f) - 20 * r + h;
        const double second = .5 * (l2 + r2) + (q / 3) * (r2 - l2);
        const double fourth = .5 * (l4 + r4) + (q / 5) * (r4 - l4);
        const double sixth = .5 * (l6 + r6) + (q / 7) * (r6 - l6);
        return l + t * (r - l) + z * .5 * (second + (z - 2) / 12 * (fourth + (z - 6) / 30 * sixth));
    }
};

// Each scattering junction rotates its input and one unit of stored
// energy together. Sweeping frequency cannot charge a silent section.
// A chord between two such rotations is itself a contraction.
struct Pair {
    Arc a, b;
    double one = 0.0, two = 0.0;
    void place(double hz, double sr, bool first) {
        const double g = tan(pi * clamp(hz / sr, 16.0 / sr, .46875));
        const double k = (g - 1.0) / (g + 1.0);
        a.set(k, first);
        b.set(sqrt(max(0., 1.0 - k * k)), first);
    }
    double next(double x) {
        const double v = a.step(), w = b.step();
        const double y = v * x + w * one;
        one = w * x - v * one;
        const double z = v * y + w * two;
        two = w * y - v * two;
        return z;
    }
    void clear() {
        one = 0.;
        two = 0.;
    }
};

struct Bank {
    Tape tape;
    SampleDelay align;
    Array<Arc, unison> heads;
    Arc comb, level;
    Array<Pair, pairs> shift;
    double send = 0.0, tone = 0.0, bass = 0.0;
    void prepare(double sr, int latency) {
        tape.prepare(ceilToInt(.108 * sr) + 16);
        align.prepare(latency);
    }
    void land(int frames) {
        for (auto& head : heads) head.land(frames);
        comb.land(frames);
        level.land(frames);
        for (auto& pair : shift) {
            pair.a.land(frames);
            pair.b.land(frames);
        }
    }
    double phase(double dry, const Array<double, pairs>& taps) {
        double y = dry, z = 0.;
        for (int i = 0; i < pairs; ++i) {
            y = shift[i].next(y);
            z += y * taps[i];
        }
        return z;
    }
    double chorus(const Array<double, unison>& gain) {
        double y = 0.;
        for (int i = 0; i < unison; ++i) {
            const double distance = heads[i].step();
            if (gain[i] > 0.) y += gain[i] * tape.read(distance);
        }
        return y;
    }
    double recirculate(double input, double k, double gain) {
        tone += k * (input - tone);
        const double y = tone * gain;
        // Linear up to full scale. Overshoots from a resonant or moving
        // loop approach two without a corner at the threshold.
        const double extra = max(0., abs(y) - 1.0);
        if (extra <= 0.) return y;
        return (y < 0. ? -1. : 1.) * (1.0 + extra / (1.0 + extra));
    }
    double filter(double x, double k, double amount) {
        bass += k * (x - bass);
        return x - amount * bass;
    }
};
