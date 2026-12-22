// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// Names of keys. Included in a script's namespace.

// Writes a key's name: 60 is C4.
void fillNote(Canvas& g, int key, double x, double y) {
    const int octave = idiv(key - imod(key, 12), 12) - 1;
    const int n = imod(key, 12);
    if (n == 0) g.fillText(format("C%d", octave), x, y);
    if (n == 1) g.fillText(format("C#%d", octave), x, y);
    if (n == 2) g.fillText(format("D%d", octave), x, y);
    if (n == 3) g.fillText(format("D#%d", octave), x, y);
    if (n == 4) g.fillText(format("E%d", octave), x, y);
    if (n == 5) g.fillText(format("F%d", octave), x, y);
    if (n == 6) g.fillText(format("F#%d", octave), x, y);
    if (n == 7) g.fillText(format("G%d", octave), x, y);
    if (n == 8) g.fillText(format("G#%d", octave), x, y);
    if (n == 9) g.fillText(format("A%d", octave), x, y);
    if (n == 10) g.fillText(format("A#%d", octave), x, y);
    if (n == 11) g.fillText(format("B%d", octave), x, y);
}
