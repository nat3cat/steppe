// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

struct Ppm {
    double top = 0.0, fall = 0.0;
    int wait = 0, stay = 0;
    void prepare(double rate, double seconds) {
        stay = roundToInt(rate * .36);
        fall = exp(-1.0 / (rate * seconds));
    }
    void push(double x) {
        if (x >= top) {
            top = x;
            wait = stay;
        } else if (wait > 0)
            --wait;
        else
            top *= fall;
    }
};

struct Tape {
    Array<float, 4096> positive, negative, inPos, inNeg, grLeft, grRight;
    int cursor = 0, count = 0;
    int at(int i) const { return (cursor - 1 - i) & 4095; }
};

struct View {
    double up = 0.0, down = 0.0, driveUp = 0.0, driveDown = 0.0, a = 0.0, b = 0.0;
    void add(double l, double r, double preL, double preR, double first, double second) {
        up = max(up, max(l, r));
        down = min(down, min(l, r));
        driveUp = max(driveUp, max(preL, preR));
        driveDown = min(driveDown, min(preL, preR));
        a = max(a, first);
        b = max(b, second);
    }
    void clear() {
        up = 0.0;
        down = 0.0;
        driveUp = 0.0;
        driveDown = 0.0;
        a = 0.0;
        b = 0.0;
    }
};
