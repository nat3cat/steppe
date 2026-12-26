// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void dial(Canvas& g, int j) const {
    const int id = knob(page, j);
    const double a = knX(j);
    const double b = 439.;
    const Array<const char*, 20> names = {
        "Swell",  "Tone",    "Key click", "Release", "Attack",    "Decay",   "Scan rate",
        "Width",  "Cabinet", "Drive",     "Inertia", "Output",    "Touch",   "Leakage",
        "Pickup", "Runout",  "Gear",      "A4",      "Mic angle", "Distance"};
    const bool hot = selected(id);
    const int col = id == 12 || id == 1 ? honey : mint;
    const int label = hot ? cream : available(id) ? bone : steel;
    caption(g, names[id - 1], a, 387., 13.5, label, TextAlign::Center);
    for (int t = 0; t <= 12; ++t) {
        const double rot = pi * (.75 + .125 * t), rad = t % 3 ? 32. : 34.;
        line(g, a + cos(rot) * 30., b + sin(rot) * 30., a + cos(rot) * rad, b + sin(rot) * rad,
             t % 3 ? 1. : 1.6, t % 3 ? dull : steel);
    }
    const double v = control(id).normalized();
    g.fillStyle(dark);
    g.fillCircle(a, b + 3., 27.);
    g.setStroke(hot ? cream : col, 1.85);
    const double theta = g.dialArc(a, b, 27., v, 0.);
    g.linearGradient(0., b - 23., 0., b + 25., steel, 0x394b3e);
    g.fillCircle(a, b, 24.);
    g.setStroke(dark, 1.);
    g.strokeCircle(a, b, 23.);
    g.linearGradient(0., b - 22., 0., b + 22., hot ? 0x71887a : 0x4c6658, 0x162722);
    g.fillCircle(a, b, 21.5);
    g.setStroke(dull, 1.);
    g.strokeCircle(a, b, 16.);
    g.save();
    g.translate(a, b);
    g.rotate(theta);
    plate(g, 6., -2., 17., 4., 1.5, hot ? cream : col);
    line(g, 7., -2.5, 22., -2.5, 1., cream);
    g.restore();
    if (hot) plate(g, a - 39., 474., 78., 25., 3., dark);
    valueAt(g, id, a, 486., hot ? cream : available(id) ? col : steel);
}
void wiring(Canvas& g) const {
    const Array<const char*, 9> names = {"16", "5 1/3", "8",     "4", "2 2/3",
                                         "2",  "1 3/5", "1 1/3", "1"};
    bool standard = true;
    for (int i = 0; i < 9; ++i) {
        const int id = pullID(2, i);
        const int value = control(id).index();
        const double a = wireX(i);
        const bool hot = selected(id);
        const int col = value == stepOf(i) ? mint : honey;
        if (value != stepOf(i)) standard = false;
        plate(g, a - 42., 379., 84., 119., 4., hot ? teal : bark);
        caption(g, names[i], a, 393., 13., steel, TextAlign::Center);
        line(g, a - 28., 408., a + 28., 408., 2., dull);
        const double point = a - 28. + 56. * control(id).normalized();
        line(g, a - 28., 408., point, 408., 2., col);
        g.fillStyle(col);
        g.fillCircle(point, 408., 3.6);
        if (typed.field == id)
            typed.draw(g, a, 436., 17., cream);
        else
            digits(g, format("%+d", value), a, 436., 21., col, TextAlign::Center);
        line(g, a - 23., 456., a + 23., 456., .8, dull);
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.monoFont(14.);
        g.fillStyle(cream);
        fillNote(g, 24 + pitchWheel(60 + value), a, 477.);
    }
    const Array<const char*, 4> jobs = {"Standard", "Skylight", "Fourth stack", "Split overtone"};
    for (int j = 0; j < 4; ++j) {
        bool active = j == 0 ? standard : true;
        for (int i = 0; i < 9; ++i)
            if (pull(2, i).index() != wireSet(j, i)) active = false;
        plate(g, 908., 384. + j * 28., 206., 25., 3.,
              active            ? mint
              : hover == 68 + j ? teal
                                : bark);
        caption(g, jobs[j], 1011., 396. + j * 28., 12.2, active ? bark : cream, TextAlign::Center);
    }
}
void strip(Canvas& g) const {
    g.linearGradient(0., 368., 0., 505., green, 0x16332d);
    g.fillRoundRect(16., 369., 1116., 138., 6.);
    frame(g, 16., 369., 1116., 138., 6., dull);
    pin(g, 26., 380., -.45);
    pin(g, 1122., 496., 1.);
    if (page == 2)
        wiring(g);
    else
        for (int j = 0; j < 12; ++j) dial(g, j);
}
void status(Canvas& g) const {
    const int id = grab ? grab : hover;
    const char* hint =
        guide ? "Click anywhere to return to the console."
        : digitsFor >= 0
            ? "Type 0 to 8    ·    Arrows move    ·    Enter applies    ·    Esc cancels"
        : typed.field         ? "Enter sets the value    ·    Tab moves on    ·    Esc cancels"
        : id >= 23 && id < 41 ? "Pull down or sweep across bars    ·    Shift locks one bar    ·   "
                                " Alt moves both sets"
        : id == 59 ? "Play and slide across the keyboard    ·    Strike near the front edge for a "
                     "sharper attack"
        : id == 62 || id == 63
            ? "Click the digits and type a registration    ·    Nine digits apply at once"
        : id == 64 || id == 65
            ? "Copy this registration to the other set    ·    Shift swaps the two sets"
        : id == 66 || id == 67
            ? "Close all nine bars    ·    Shift restores the initial registration"
        : id == 60 || id == 61 ? "Hear this set on its own    ·    Returns to Blend mode"
        : id == 51 || id == 52 ? "Phrase recharges after all upper keys lift    ·    Every key has "
                                 "its own attack in Each"
        : id == 53 ? "V scans a delay line    ·    C mixes in the straight signal    ·    1 to 3 "
                     "sets the depth"
        : id == 54 ? "Change both belts    ·    Space switches speed    ·    P parks both rotors"
        : id >= 1 && id <= 22 ? "Drag or scroll to change    ·    Shift for fine control    ·    "
                                "Click to type    ·    Double-click to reset"
        : page == 2 ? "Semitones for each contact    ·    Bottom row shows the wheel played by "
                      "middle C    ·    Takes effect on the next note"
                    : "Click a registration to type it    ·    Space switches speed    ·    P "
                      "parks    ·    H shows controls";
    caption(g, hint, 22., 646., 12.6, steel, TextAlign::Left);
    const double pk = outputLevel.get();
    const int n = pk > 0. ? floorToInt(27. + gainToDb(pk) / 1.8) : 0;
    for (int j = 0; j < 29; ++j) {
        const int on = j >= 27 ? 0xff7552 : j >= 23 ? honey : mint;
        plate(g, 910. + j * 7.4, 642., 5.2, 8., 1., n > j ? on : 0x2a4a41);
    }
}
