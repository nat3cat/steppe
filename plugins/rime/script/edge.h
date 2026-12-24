// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Only a few bending modes can be followed individually in the upper
// octave of a scraped plate. The rest scatter between irregular edges.
// Six lossy paths meet at a junction conserving the sum of squares.
struct RimPath {
    Buffer<double> rail;
    int n = 0, at = 0;
    double delay = 0.0, sample = 0.0, previous = 0.0;
    double bass = 0.0, treble = 0.0, filter = 0.0, warp = 0.0;

    void prepare(double rate, double seconds, double curve) {
        n = roundToInt(rate * seconds);
        delay = n / rate;
        rail.resize(n);
        warp = curve;
        filter = 1.0 - exp(-twoPi * min(0.4, 4100.0 / rate));
    }
    void start() {
        at = 0;
        previous = 0.0;
        treble = 0.0;
    }
    void set(double t60) { bass = exp(-kSixtyDb * delay / t60); }
    double read(int written) {
        // On a new voice the unwritten part is silent.
        const double input = written < n ? 0.0 : rail[at];
        const double wave = previous - warp * input;
        previous = input + warp * wave;
        treble += filter * (wave - treble);
        sample = bass * lerp(wave, treble, 0.039);
        return sample;
    }
    void write(double value) {
        rail[at] = value;
        ++at;
        if (at == n) at = 0;
    }
};

// Short wavelengths scatter much more efficiently than long ones.
// Two low-pass stages set the outer limit of this diffuse field.
// Tapping the band-pass in the first also gives a broad lower skirt.
struct Scatter {
    double a = 0.0, b = 0.0, c = 0.0, d = 0.0;
    double g = 0.0, h = 0.0, response = 0.0, tame = 0.0;

    void set(double dt, double limit, double width) {
        a = 0.0;
        b = 0.0;
        c = 0.0;
        d = 0.0;
        g = tan(pi * min(0.411, limit * dt));
        h = 1.0 / (1.0 + g * (g + width));
        response = 1.0 / (1.0 + g * (g + 1.273));
        tame = width;
    }

    double filter(double input) {
        const double bend = h * (a + g * (input - b));
        a = 2.0 * bend - a;
        b += 2.0 * g * bend;
        const double across = response * (c + g * (bend - d));
        const double low = d + g * across;
        c = 2.0 * across - c;
        d = 2.0 * low - d;
        return low * tame;
    }
};

struct Edge {
    Scatter centre, across;
    Array<RimPath, 6> path;
    double middle = 0.0, side = 0.0;
    int frames = 0;
    void prepare(double rate) {
        path[0].prepare(rate, 0.00614, 0.61);
        path[1].prepare(rate, 0.00867, -0.34);
        path[2].prepare(rate, 0.01179, -0.78);
        path[3].prepare(rate, 0.01351, 0.73);
        path[4].prepare(rate, 0.01819, 0.24);
        path[5].prepare(rate, 0.02387, -0.53);
    }
    void clear(double dt, int kind) {
        const double top = kind == 0 ? 4330.0 : (kind == 1 ? 2470.0 : 1500.0);
        centre.set(dt, top, 0.79);
        across.set(dt, top, 0.94);
        frames = 0;
        middle = 0.0;
        side = 0.0;
        for (int i = 0; i < 6; ++i) path[i].start();
    }
    void decay(double seconds) {
        for (int i = 0; i < 6; ++i) path[i].set(seconds);
    }
    void step(double scratch, double note) {
        const double a = path[0].read(frames);
        const double b = path[1].read(frames);
        const double c = path[2].read(frames);
        const double d = path[3].read(frames);
        const double e = path[4].read(frames);
        const double f = path[5].read(frames);
        if (frames < path[5].n) ++frames;
        const double common = (a + b + c + d + e + f) / 3.0;
        const double one = 0.41 * scratch;
        const double two = 0.50 * note;
        path[0].write(common - a + one + two);
        path[1].write(common - b - one);
        path[2].write(common - c + one - two);
        path[3].write(common - d - one + two);
        path[4].write(common - e + one);
        path[5].write(common - f - one - two);
        middle = centre.filter(0.5 * (a - b - c + d));
        side = across.filter(0.5 * (a + b - e - f));
    }
};
