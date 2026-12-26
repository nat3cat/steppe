// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void help(Canvas& g) const {
    const Array<const char*, 6> titles = {"Tune one note",    "Listen for movement",
                                          "Work on a string", "Set the reference",
                                          "Make a scale",     "Use the controls"};
    const Array<const char*, 12> first = {"Play a sustained note. Green means the pitch has",
                                          "settled inside Tolerance. Blue is flat, orange sharp.",
                                          "Each strip moves one repeat per beat against its",
                                          "ideal harmonic. Hover for its frequency. Z zooms.",
                                          "Choose a tuning above. The marked keys are open",
                                          "strings. Click one to lock. C follows every note.",
                                          "Tone replaces the input. Blend keeps both. Shift-click",
                                          "a key to set the reference while following the input.",
                                          "T opens the offsets. Copy a temperament to Custom",
                                          "and drag or enter cents per note. A4 stays put.",
                                          "Drag or scroll. Hold Shift for tenths. Double-click",
                                          "to reset. Tab steps, Enter accepts, Esc cancels."};
    const Array<const char*, 6> tail = {"Click the dial or press Enter to lock or release.",
                                        "P holds the picture. The meters keep running.",
                                        "Left and Right step keys. Shift steps octaves.",
                                        "M mutes the output. Analysis stays on the input.",
                                        "Octave adds a fixed stretch above and below A4.",
                                        "Click a number and type to enter an exact value."};
    caption(g, "Wren   /   Strobe tuner", 47., 102., 18., cream, TextAlign::Left);
    caption(g, "H    Close", 956., 102., 13., jade, TextAlign::Right);
    line(g, 47., 124., 957., 124., 1., rule);
    for (int i = 0; i < 6; ++i) {
        const double a = i < 3 ? 47. : 522., b = 149. + 99. * (i % 3);
        caption(g, titles[i], a, b, 14.5, jade, TextAlign::Left);
        g.font(13.8);
        g.fillStyle(cream);
        g.fillText(first[2 * i], a, b + 21.);
        g.fillText(first[2 * i + 1], a, b + 39.);
        g.fillStyle(azure);
        g.fillText(tail[i], a, b + 60.);
    }
}
int menuHit() const {
    if (!menu || !over(menuWest(menu), menuNorth(menu), menuWidth(menu), 27. * menuCount(menu)))
        return -1;
    return floorToInt((y - menuNorth(menu)) / 27.);
}
void options(Canvas& g) const {
    if (!menu) return;
    const Array<const char*, 10> targets = {"Chromatic",    "Fixed", "Guitar", "Drop D", "DADGAD",
                                            "Seven string", "Bass",  "Violin", "Viola",  "Cello"};
    const Array<const char*, 5> inputs = {"Auto", "Left", "Right", "Mid", "Side"};
    const Array<const char*, 5> recipes = {"Equal", "Pure", "Fifths", "Meantone", "Custom"};
    const Array<const char*, 12> names = {"C",  "C#", "D",  "Eb", "E",  "F",
                                          "F#", "G",  "Ab", "A",  "Bb", "B"};
    const double a = menuWest(menu), b = menuNorth(menu), w = menuWidth(menu);
    const int count = menuCount(menu);
    tile(g, a - 3., b - 3., w + 6., count * 27. + 6., rule);
    tile(g, a, b, w, count * 27., 0x1b302c);
    for (int i = 0; i < count; ++i) {
        const bool on = i == setting(menu).index(), hot = i == menuHit();
        const char* item = menu == 1   ? inputs[i]
                           : menu == 5 ? recipes[i]
                           : menu == 6 ? names[i]
                                       : targets[i];
        if (on || hot) tile(g, a, b + 27. * i, w, 27., on ? pine : 0x405c4f);
        caption(g, item, a + 13., b + 13.5 + i * 27., 13., on ? cream : print, TextAlign::Left);
    }
}
