// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// A pressure wave on the bridge exchanges energy with each open string.
// The two-port junction is an orthogonal rotation. Even when every string
// is tuned to a harmonic of one note, it can only scatter what arrives.
struct Junction {
    double real = 0.0, imag = 0.0;
    double c = 0.0, s = 0.0, through = 1.0, exchange = 0.0;
    void tune(double hz, double life, double loss, double sr) {
        const double k = min(hz / sr, .45);
        const double radius = exp(-loss / sr);
        c = radius * cos(twoPi * k);
        s = radius * sin(twoPi * k);
        through = exp(-2.0 / (life * sr));
        exchange = sqrt(1.0 - through * through);
    }
    double scatter(double wave) {
        const double p = real * c - imag * s;
        imag = real * s + imag * c;
        real = through * p + exchange * wave;
        return through * wave - exchange * p;
    }
};

constexpr int kOpen = 28;
int whiteKey(int i) {
    const Array<int, 7> notes = {0, 2, 4, 5, 7, 9, 11};
    return notes[imod(i, 7)] + 12 * idiv(i, 7);
}

// Left and right feet, in the same order as a pedal chart.
int pedalOf(int key) {
    const Array<int, 12> where = {1, -1, 0, -1, 3, 4, -1, 5, -1, 6, -1, 2};
    return where[imod(key, 12)];
}

struct Resonance {
    Array<Junction, 10> cavity;
    Array<Junction, kOpen> strings;
    Array<Junction, 13> face;
    double left = 0.0, right = 0.0, hit = 0.0, angle = 0.0, attack = 0.0;
    void prepare(double sr) {
        attack = 1.0 - exp(-1.0 / (sr * .00022));
        // The bass courses drive the same pieces of wood. Peaks near
        // 200 Hz and 390 Hz recur at quite different harmonic numbers.
        const Array<double, 10> modes = {89.0,  144.8, 194.6, 211.4, 257.0,
                                         390.6, 495.2, 607.0, 856.4, 1378.0};
        const Array<double, 13> knocks = {194.0, 257.0, 314.5, 366.0, 407.4,  458.6, 553.0,
                                          607.3, 661.0, 721.1, 852.4, 1004.0, 1159.5};
        for (int i = 0; i < 13; ++i) face[i].tune(knocks[i], 1.0, 37.0 + 7.0 * imod(i, 5), sr);
        for (int i = 0; i < 10; ++i) {
            const double life = 0.005 + 0.017 / (1 + (modes[i] / 400.0));
            cavity[i].tune(modes[i], life, 1.2 / life, sr);
        }
    }
    // The finger also releases the board. A group of short modes stays
    // at the same pitches across the top strings, below their fundamentals.
    void knock(double hz, double amount, int seed) {
        const Array<double, 13> weight = {.42, .28, .34, .41, .42, .89, 1.0,
                                          .75, .69, .56, .37, .32, .30};
        for (int i = 0; i < 13; ++i) {
            const double peak = 180.0 + i * 67.0;
            const double strength = weight[i] * amount * exp(-max(0.0, peak / hz - 0.62) * 2.5);
            const double phase = i * 2.14 + .43 * sin(seed * 2.2 + i * .78);
            face[i].real += strength * cos(phase);
            face[i].imag += strength * sin(phase);
        }
    }
    void play(double l, double r, double body, double bloom, double width) {
        double thud = 0.0, edge = 0.0;
        for (int i = 0; i < 13; ++i) {
            face[i].scatter(0.0);
            thud += face[i].imag;
            edge += (i & 1) ? -face[i].imag : face[i].imag;
        }
        hit += attack * (thud - hit);
        angle += attack * (edge - angle);
        const double source = (l + r) * 0.5 + hit * body;
        double wave = source;
        double side = 0.0;
        for (int i = 0; i < 10; ++i) {
            const double out = cavity[i].scatter(wave);
            side += ((i & 1) ? 1.0 : -1.0) * (wave - out);
            wave = out;
        }
        const double board = source - wave;
        double energy = source + .4 * board;
        double across = 0.0;
        for (int i = 0; i < kOpen; ++i) {
            const double out = strings[i].scatter(energy);
            across += ((i & 1) ? 1.0 : -1.0) * (energy - out);
            energy = out;
        }
        const double dry = source + body * board * 0.21;
        const double halo = (source + .4 * board - energy) * bloom;
        const double spread =
            width * (.36 * side * body + .60 * across * bloom + .54 * angle * body);
        left = dry + halo + spread + 0.5 * (l - r);
        right = dry + halo - spread - 0.5 * (l - r);
    }
};
