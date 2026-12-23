// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void draw(Canvas& g) {
    face.place();
    calculate();
    g.fillStyle(charcoal);
    g.fillRect(0, 0, 1136, 690);
    lid(g);
    const Array<const char*, 9> labels = {"Drive",  "Tight",  "Bias",  "Bass", "Middle",
                                          "Centre", "Treble", "Power", "Sag"};
    for (int j = 0; j < 9; ++j) knob(g, j + 2, labels[j]);
    knob(g, 28, "Output");
    voltage(g);
    mapRoom(g);
    caption(g, "CABINET", 700., 239., 13.6, paper, TextAlign::Left);
    digits(g, "A", 700., 256., 12., amber, TextAlign::Left);
    digits(g, "B", 723., 256., 12., aqua, TextAlign::Left);
    digits(g, "MONO SUM", 746., 256., 11.4, cream, TextAlign::Left);
    response(g);
    readout(g);
    small(g, 12, "Brake");
    small(g, 13, "Breakup");
    small(g, 14, "Edge");
    for (int i = 0; i < 2; ++i) {
        const int id = micId(i);
        keyCap(g, 34 + i, i ? "B" : "A", chosen == i || listen.index() == i + 1, inkFor(i));
        small(g, id + 1, "Radius");
        small(g, id + 2, "Distance");
        small(g, id + 3, "Angle");
        fader(g, 25 + i);
    }
    segments(g, 11, amber);
    segments(g, 15, amber);
    segments(g, 19, aqua);
    keyCap(g, 23, "Align", align.on(), straw);
    keyCap(g, 24, "Flip B", invert.on(), aqua);
    keyCap(g, 30, "Pin", reference, 0xaba0ef);
    if (guide) helpPanel(g);
    notes(g);
}
