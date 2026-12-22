// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// The keys of a drawn piano: where each is, and which one a point is on.
// Included in a script's namespace.

struct PianoKeys {
    Array<double, 88> left;
    Array<double, 88> right;
    Array<bool, 88> black;
    int count = 0;  // 0 until they are laid
    double top = 0.0;
    double bottom = 0.0;
    double blackLength = 0.0;

    // n keys from key `low` between x0 and x1, the black ones `share` of a
    // white one's width and set a little off their gaps, as a piano's are.
    void lay(int low, int n, double x0, double x1, double share) {
        int whites = 0;
        for (int k = 0; k < n; ++k) {
            const int pc = (low + k) % 12;
            black[k] = pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
            if (!black[k]) ++whites;
        }
        const double ww = (x1 - x0) / whites;
        const double bw = ww * share;
        int white = 0;
        for (int k = 0; k < n; ++k) {
            const int pc = (low + k) % 12;
            if (black[k]) {
                const double off = pc == 1    ? -0.1
                                   : pc == 3  ? 0.1
                                   : pc == 6  ? -0.13
                                   : pc == 10 ? 0.13
                                              : 0.0;
                const double cx = x0 + (white + off) * ww;
                left[k] = cx - 0.5 * bw;
                right[k] = cx + 0.5 * bw;
            } else {
                left[k] = x0 + white * ww;
                right[k] = left[k] + ww;
                ++white;
            }
        }
        count = n;
    }

    int at(double x, double y) const {
        if (y < top || y >= bottom) return -1;
        if (y < top + blackLength)
            for (int k = 0; k < count; ++k)
                if (black[k] && x >= left[k] && x < right[k]) return k;
        for (int k = 0; k < count; ++k)
            if (!black[k] && x >= left[k] && x < right[k]) return k;
        return -1;
    }

    // Soft near the felt, hard at the front of the key.
    double velocity(int k, double y) const {
        const double length = black[k] ? blackLength : bottom - top;
        return 0.25 + 0.75 * clamp((y - top) / length, 0.0, 1.0);
    }
};
