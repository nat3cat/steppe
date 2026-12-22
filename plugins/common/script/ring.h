// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// A delay line read between samples. Included in a script's namespace.

// read(d) is d samples before the sample about to be pushed, between samples
// by a cubic (Hermite); d stays 2 or more.
struct Ring {
    Buffer<float> data;
    int size = 4, at = 0;
    int readAt = 2;  // floor of the last read: a slow wander usually stays between two samples

    void prepare(int n) {
        data.resize(n);
        size = n;
        clear();
    }
    void clear() {
        data.fill(0.0f);
        at = 0;
        readAt = 2;
    }
    void push(double x) {
        data[at] = static_cast<float>(x);
        at = at + 1;
        if (at >= size) at = 0;
    }
    double tap(int d) const {
        int i = at - d;
        if (i < 0) i += size;
        return data[i];
    }
    double read(double d) {
        const double c = clamp(d, 2.0, size - 3.0);
        if (!(c >= readAt && c < readAt + 1.0)) readAt = floorToInt(c);
        const int k = readAt;
        const double f = c - k;
        const double ym = tap(k - 1), y0 = tap(k), y1 = tap(k + 1), y2 = tap(k + 2);
        const double c1 = 0.5 * (y1 - ym);
        const double c2 = ym - 2.5 * y0 + 2.0 * y1 - 0.5 * y2;
        const double c3 = 0.5 * (y2 - ym) + 1.5 * (y0 - y1);
        return ((c3 * f + c2) * f + c1) * f + y0;
    }
};
