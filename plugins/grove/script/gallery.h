// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// The pipes face a gallery as well as nearby walls. Keep the tail that
// crosses the nave separate from the early reflections at the case.
struct Return {
    Buffer<double> samples;
    int cursor = 0, period = 0;
    double memory = 0.0, reflect = 0.0;
    void prepare(double sr, double ms) {
        period = max(1, roundToInt(.001 * sr * ms));
        samples.resize(period);
        reflect = exp(-6.90775528 * period / (1.84 * sr));
    }
    double read(double pole) {
        memory += pole * (samples[cursor] - memory);
        return memory;
    }
    void write(double incoming, double delayed) {
        samples[cursor] = incoming + reflect * delayed;
        if (++cursor == period) cursor = 0;
    }
};

struct Gallery {
    Chamber casework;
    Array<Return, 8> path;
    Array<double, 8> field;
    double left = 0.0, right = 0.0, pole = 0.0;

    void prepare(double sr) {
        casework.prepare(sr, 1.43, 1.15);
        const Array<double, 8> ms = {41.93, 48.61, 55.57, 66.71, 72.31, 80.27, 91.19, 102.41};
        for (int i = 0; i < 8; ++i) path[i].prepare(sr, ms[i]);
        pole = 1.0 - exp(-twoPi * 5100.0 / sr);
    }

    void exchange(int i, int j) {
        const double a = field[i];
        field[i] += field[j];
        field[j] = a - field[j];
    }
    void listen(double l, double r, double distance, double width) {
        casework.listen(l, r, .57 * distance, width);
        for (int i = 0; i < 8; ++i) field[i] = path[i].read(pole);
        const double a = field[0] - field[2] + field[5] + field[7];
        const double b = field[1] + field[3] - field[4] + field[6];
        // An orthogonal scattering, followed by unequal flight times.
        for (int i = 0; i < 8; i += 2) exchange(i, i + 1);
        for (int i = 0; i < 8; i += 4) {
            exchange(i, i + 2);
            exchange(i + 1, i + 3);
        }
        for (int i = 0; i < 4; ++i) exchange(i, i + 4);
        for (int i = 0; i < 8; ++i) {
            const double source = (i & 1) ? l : r;
            const double other = (i & 1) ? r : l;
            path[i].write(((i & 2) ? -1.0 : 1.0) * (.28 * source - .05 * other),
                          field[(i + 3) & 7] * .3535533905932738);
        }
        const double mid = distance * .45 * (a + b);
        const double side = distance * .45 * width * (a - b);
        const double gain = 1.0 / (1.0 + .42 * distance);
        left = (casework.left + mid + side) * gain;
        right = (casework.right + mid - side) * gain;
    }
};
