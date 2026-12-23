// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// A rectangular integrator. Accumulate the next replacement sum on the
// way round the ring so removing old terms cannot leave a permanent error.
// The wrap costs the same as any other sample, even for long windows.
struct WindowMean {
    Buffer<double> ring;
    double sum = 0.0, next = 0.0, scale = 1.0;
    int width = 1, cursor = 0;
    void prepare(int n) {
        width = max(1, n);
        scale = 1.0 / width;
        ring.resize(width);
        ring.fill(0.0);
        cursor = 0;
        sum = 0.0;
        next = 0.0;
    }
    double push(double x) {
        next += x;
        sum += x - ring[cursor];
        ring[cursor] = x;
        ++cursor;
        if (cursor == width) {
            cursor = 0;
            sum = next;
            next = 0.0;
        }
        return sum * scale;
    }
};
