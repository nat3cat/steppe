// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void hints(Canvas& g) const {
    const int id = grab ? grab : hover;
    const char* prompt =
        id == 31 || id == 32 ? "Drag either mic to change distance and angle. Ctrl locks one axis. "
                               "Shift moves slowly."
        : id == 33 || id == 34 ? "Drag the arm to set radius and park angle. Alt parks this motor "
                                 "and turns it in place."
        : id == 2
            ? "Arrows show rotation of horn and drum. Switch directions to coast through zero."
        : id == 4 || id == 5 ? "Follow listens to Speed. Park stops this motor at its mark. Slow "
                               "and Fast hold one gear."
        : id == 6 || id == 7 || id == 12 || id == 13
            ? "One turn per second is 60 RPM. The rate above includes acceleration and belt play."
        : id == 25 || id == 26 ? "Reflection brings in the rear wall. Move it to change the delay "
                                 "and the depth of the combs."
        : id == 11 ? "Open the second mouth to get two pulses per turn. The extra horn also shifts "
                     "the tone."
        : id == 17
            ? "The bass port keeps the deepest notes still while the opening of the drum turns."
        : id == 20
            ? "Both speakers get half the signal at the crossover. The blend lines up at the axle."
            : "Drag either mic or rotor. Click a value to type. Shift moves slowly. Double-click "
              "resets.";
    caption(g, prompt, 42., 640., 12.1, bronze, TextAlign::Left);
    caption(g, "Space   Slow / Fast        P   Park        H   Guide", 1087., 640., 12.1, bronze,
            TextAlign::Right);
}
void instructions(Canvas& g) const {
    const Array<const char*, 6> titles = {"Change speed",  "Park an opening",  "Set the crossover",
                                          "Move the pair", "Listen in stereo", "Work by ear"};
    const Array<const char*, 18> rows = {"Space switches between slow and fast. P, S and F select",
                                         "Park, Slow and Fast. Both clutches follow unless you",
                                         "select a local gear. R cycles the directions.",
                                         "Drag a rotor to change its radius and park mark. Hold",
                                         "Alt to brake that motor and turn the mark alone. The",
                                         "motor coasts before it settles on the triangle.",
                                         "T solos treble, D solos the drum. B brings both back.",
                                         "Set the blend at Balance. Bring up Port to anchor the",
                                         "bass or Twin for two treble pulses each turn.",
                                         "Drag a mic to set distance and angle on both rotors.",
                                         "Ctrl locks a dimension. Shift gives fine control. Back",
                                         "the mics off to soften the pulses on held notes.",
                                         "R − L shows the direct arrival time difference. At zero",
                                         "input width the mics share one signal. Turn up Angle",
                                         "to hear motion in stereo, even with a mono source.",
                                         "Drag or scroll a control. Click the value and type.",
                                         "Tab steps between numbers, arrows adjust, Delete",
                                         "resets and Enter applies the number. Esc cancels."};
    panel(g, 18., 83., 1092., 392., 6., face);
    for (int i = 0; i < 6; ++i) {
        const double a = i < 3 ? 48. : 590., b = 117. + 125. * (i % 3);
        g.align(TextAlign::Left, TextBaseline::Middle);
        g.fillStyle(hue(i < 3 ? 0 : 1));
        g.serifItalicFont(19.);
        g.fillText(titles[i], a, b);
        g.font(14.5);
        g.fillStyle(label);
        for (int j = 0; j < 3; ++j) g.fillText(rows[3 * i + j], a, b + 26. + 20. * j);
    }
    caption(g, "H    Close", 1084., 450., 13., signal, TextAlign::Right);
}
