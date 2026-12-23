// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// Keep clean input for latency compensation. Only the rejected component
// takes the transform round trip. An untouched channel stays bit-exact.
struct Grain {
    Buffer<double> in, out;
    Fft fft;
    void prepare(int n) {
        in.resize(2 * n);
        out.resize(2 * n);
        fft.prepare(n);
    }
    void forward(int start, int n, int mask) {
        for (int j = 0; j < n; ++j) fft.setSample(j, in[(start + j) & mask]);
        fft.applyWindow(Fft::Window::Hann);
        fft.forward();
    }
    void inverse(int start, int n, int mask) {
        fft.inverse();
        fft.applyWindow(Fft::Window::Hann);
        for (int j = 0; j < n; ++j) out[(start + j) & mask] += (2.0 / 3.0) * fft.sample(j);
    }
};

// The dry and rejected taps always sum to the same alignment. Retarget
// the ramp from its present mix even if the monitor changes again.
struct Listen {
    Array<double, 4> w;
    int selected = -1, left = 0, ramp = 1;
    void move(int j) {
        if (j != selected) {
            left = selected < 0 ? 1 : ramp;
            selected = j;
        }
        if (left > 0) {
            for (int i = 0; i < 4; ++i) {
                const double dest = i == selected ? 1.0 : 0.0;
                w[i] = left == 1 ? dest : w[i] + (dest - w[i]) / left;
            }
            --left;
        }
    }
    double hear(double x, double reject, double key) const {
        return w[0] * (x - reject) + w[1] * reject + w[2] * x + w[3] * key;
    }
};
