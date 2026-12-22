// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// Random values that depend only on a cycle's number. Included in a script's
// namespace.

// From -1 to 1, the same for cycle n wherever it plays.
double hashUnit(int n) {
    double x = wrap(n, 65521) + 17.0;
    for (int k = 0; k < 4; ++k) x = fmod(x * x + 12345.0 + k, 65521.0);
    return x / 32760.0 - 1.0;
}
