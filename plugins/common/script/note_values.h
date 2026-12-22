// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// The note values Teasel's and Withy's motion can follow, by the index of
// their Sync choice. Included in a script's namespace.

// Quarter notes in a cycle; index 0, Free, has none.
double syncBeats(int k, double barBeats) {
    const Array<double, 14> beats = {
        1.0,  4.0 * barBeats, 2.0 * barBeats, barBeats,  2.0,       1.0, 0.5,
        0.25, 0.125,          2.0 / 3.0,      1.0 / 3.0, 1.0 / 6.0, 1.5, 0.75};
    return beats[clamp(k, 0, 13)];
}

void fillSync(Canvas& g, int k, double x, double y) {
    const Array<const char*, 14> names = {"FREE",  "4 BARS", "2 BARS", "1 BAR", "1/2",
                                          "1/4",   "1/8",    "1/16",   "1/32",  "1/4 T",
                                          "1/8 T", "1/16 T", "1/4 D",  "1/8 D"};
    g.fillText(names[clamp(k, 0, 13)], x, y);
}
