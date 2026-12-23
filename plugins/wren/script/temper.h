// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

constexpr int kTuningCount = 10;

int strings(int system) {
    const Array<int, 10> sizes = {0, 1, 6, 6, 6, 7, 5, 4, 4, 4};
    return sizes[system];
}

int stringNote(int system, int i) {
    const Array<int, 70> tuning = {0,  0,  0,  0,  0,  0,  0, 0,  0,  0,  0,  0,  0,  0,
                                   40, 45, 50, 55, 59, 64, 0, 38, 45, 50, 55, 59, 64, 0,
                                   38, 45, 50, 55, 57, 62, 0, 35, 40, 45, 50, 55, 59, 64,
                                   23, 28, 33, 38, 43, 0,  0, 55, 62, 69, 76, 0,  0,  0,
                                   48, 55, 62, 69, 0,  0,  0, 36, 43, 50, 57, 0,  0,  0};
    return tuning[system * 7 + i];
}

double fromEqual(int pc, int scale) {
    if (scale == 1) {
        const Array<double, 12> ratios = {1.0,       16.0 / 15.0, 9.0 / 8.0,   6.0 / 5.0,
                                          5.0 / 4.0, 4.0 / 3.0,   45.0 / 32.0, 3.0 / 2.0,
                                          8.0 / 5.0, 5.0 / 3.0,   9.0 / 5.0,   15.0 / 8.0};
        return 1200.0 * log2(ratios[pc]) - 100.0 * pc;
    }
    // Eleven fifths from the minor third below the tonic in the circle.
    // Narrow each by a quarter of the syntonic comma for meantone.
    const int fifths = imod(7 * pc + 3, 12) - 3;
    if (scale == 2) return fifths * (1200.0 * log2(1.5) - 700.0);
    if (scale == 3) return fifths * (300.0 * log2(5.0) - 700.0);
    return 0.0;
}

struct Temperament {
    Array<double, 12> trim;
    double reference = 440.0, spread = 0.0;
    int method = 0, root = 0;

    double adjust(int key) const {
        if (method == 4) return trim[imod(key, 12)];
        return fromEqual(imod(key + 12 - root, 12), method);
    }
    double offset(int key) const { return adjust(key) - adjust(69) + spread * ((key - 69) / 12.0); }
    double hz(int key) const {
        return reference * exp2(((key - 69) * 100.0 + offset(key)) / 1200.0);
    }
    int nearest(double hzIn, int system, int fixed) const {
        if (system == 1) return fixed;
        const double position = 1200.0 * log2(hzIn / reference);
        const int middle = 69 + roundToInt(position / (100.0 + spread / 12.0));
        int best = 69;
        double error = 1e6;
        const int count = system == 0 ? 5 : strings(system);
        for (int j = 0; j < count; ++j) {
            const int k = system == 0 ? clamp(middle - 2 + j, 12, 108) : stringNote(system, j);
            const double d = abs(position - ((k - 69) * 100.0 + offset(k)));
            if (d < error) {
                best = k;
                error = d;
            }
        }
        return best;
    }
};
