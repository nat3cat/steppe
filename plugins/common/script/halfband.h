// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
struct Octave {
    Array<double, 32> memory;
    // A half-band FIR. The odd taps other than the middle one vanish.
    // Its DC response is exactly one, including after many stages.
    double read(int p) const {
        return 0.5 * memory[(p - 15) & 31] +
               0.31455790677 * (memory[(p - 14) & 31] + memory[(p - 16) & 31]) -
               0.09507248852 * (memory[(p - 12) & 31] + memory[(p - 18) & 31]) +
               0.04670609228 * (memory[(p - 10) & 31] + memory[(p - 20) & 31]) -
               0.02444082994 * (memory[(p - 8) & 31] + memory[(p - 22) & 31]) +
               0.01225365017 * (memory[(p - 6) & 31] + memory[(p - 24) & 31]) -
               0.00551534895 * (memory[(p - 4) & 31] + memory[(p - 26) & 31]) +
               0.00206100508 * (memory[(p - 2) & 31] + memory[(p - 28) & 31]) -
               0.00054998689 * (memory[p & 31] + memory[(p - 30) & 31]);
    }
};
