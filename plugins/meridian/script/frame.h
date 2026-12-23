// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void keycap(Canvas& g, double px, double py, double w, double h, const char* text, bool selected,
            int hue) const {
    const bool hot = over(px, py, w, h);
    g.fillStyle(selected ? (hot ? blend(hue, 0xffffff, .18) : hue) : hot ? 0x414658 : 0x2b3042);
    g.fillRoundRect(px, py, w - 2, h, 4);
    caption(g, text, px + .5 * (w - 2), py + .5 * h, 12.4, selected ? 0x181b24 : 0xd7dfec,
            TextAlign::Center);
}
void header(Canvas& g) const {
    g.save();
    g.translate(39, 30.5);
    g.rotate(-.33);
    g.setStroke(0xcbeb91, 1.6);
    g.strokeCircle(0, 0, 17.4);
    g.beginPath();
    g.ellipse(0, 0, 8, 17.4);
    g.stroke();
    line(g, -23, 0, 23, 0, 1.7, 0xcbeb91);
    line(g, 0, -21, 0, 21, 1.3, 0xcbeb91);
    g.fillStyle(0xe0f9b8);
    g.fillCircle(-13.4, -11.2, 3.8);
    g.restore();
    g.fillStyle(0xf2f5ef);
    g.serifFont(28.5);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.fillText("Meridian", 74, 30);
    const Array<const char*, 3> tabs = {"Spectrum", "Image", "History"};
    const Array<const char*, 3> modes = {"Always", "Play", "Hold"};
    for (int i = 0; i < 3; ++i) {
        keycap(g, 232 + 113 * i, 12, 113, 37, tabs[i], screen.index() == i, 0xd2ea99);
        keycap(g, 650 + 93 * i, 12, 93, 37, modes[i], run.index() == i,
               i == 2 ? 0xffba8a : 0xd8dfed);
    }
    keycap(g, 951, 12, 111, 37, "Reset", false, 0xffc58b);
}
void selection(Canvas& g) const {
    line(g, 34, 86, 56, 86, 2, 0xf9fbff);
    caption(g, "Mix", 63, 86, 12.4, 0xf9fbff, TextAlign::Left);
    if (haveB) {
        line(g, 116, 86, 138, 86, 2, 0xb0a2ff);
        caption(g, snapshot ? "Pinned" : "Reference", 145, 86, 12.4, 0xc6b7ff, TextAlign::Left);
        if (reference.on() && screen.index() == 0)
            digits(g, format("%+.1f dB", matchDb), 229, 86, 12.2, 0xc6b7ff, TextAlign::Left);
    } else if (screen.index() == 0 && !locked && !onChart())
        caption(g, "Pin this pass or route a reference to the key input", 117, 86, 12.4, 0xa5b4cc,
                TextAlign::Left);
    keycap(g, 586, 72, 84, 29, snapshot ? "Unpin" : "Pin", snapshot, 0xc9bbff);
    if (screen.index() == 1)
        keycap(g, 675, 72, 93, 29, "Broad", broad.on(), 0xd4ec98);
    else
        keycap(g, 675, 72, 93, 29, "Match", reference.on(), haveB ? 0xc9bbff : 0xc5cbda);
}
void frame(Canvas& g) const {
    g.fillStyle(0x171b27);
    g.fillRect(0, 0, 1080, 660);
    header(g);
    g.fillStyle(0x0d121e);
    g.fillRoundRect(18, 62, 765, 398, 9);
    selection(g);
}
void summary(Canvas& g) const {
    g.fillStyle(0x232838);
    g.fillRoundRect(18, 470, 765, 109, 7);
    const Array<const char*, 7> labels = {"LUFS I", "PEAK", "PLR", "CORR", "SIDE", "MONO", "DC"};
    const Array<int, 7> columns = {2, 5, 5, 7, 8, 10, 11};
    for (int j = 0; j < 7; ++j) {
        const double u = 145 + j * 96;
        caption(g, labels[j], u, 490, 11.6, 0xa3afc5, TextAlign::Center);
        for (int i = 0; i < 2; ++i) {
            const int at = columns[j];
            const double n = i ? b[at] : a[at];
            const double integrated = i ? loudness(b) : loudness(a);
            const bool data = i ? haveB && b[13] > 0.0 : a[13] > 0.0;
            const bool empty =
                !data || (j <= 2 && integrated <= -120.0 && j != 1) || (j == 1 && n <= -120.0);
            const int tone = i ? 0xc1b3fb : 0xf1f4f8;
            const char* s = empty    ? "—"
                            : j == 1 ? (i && snapshot ? peakSaved : peakMode.index() == 1)
                                           ? format("%.1f TP", n)
                                           : format("%.1f SP", n)
                            : j == 2 ? format("%.1f", n - integrated)
                            : j == 3 ? format("%+.2f", n)
                            : j == 4 ? format("%.1f%%", 100.0 * n)
                            : j == 5 ? format("%.1f dB", n)
                            : j == 6 && n <= -120.0 ? "<−120"
                                                    : format("%.1f", n);
            digits(g, s, u, 521 + 34 * i, 13.7,
                   empty             ? 0x65708a
                   : j == 3 && n < 0 ? 0xff977e
                                     : tone,
                   TextAlign::Center);
        }
    }
    caption(g, "Mix", 35, 521, 12.2, 0xffffff, TextAlign::Left);
    caption(g, snapshot ? "Pin" : "Ref", 35, 555, 12.2, 0xc7b7ff, TextAlign::Left);
    line(g, 34, 537, 766, 537, 1, 0x343a50);
}
void footer(Canvas& g) const {
    caption(g, "PEAK", 19, 606, 11.3, 0xa8b4c8, TextAlign::Left);
    keycap(g, 81, 590, 84, 33, "Sample", peakMode.index() == 0, 0xd2dae4);
    keycap(g, 165, 590, 84, 33, "4x ISP", peakMode.index() == 1, 0xffbc91);
    if (screen.index() == 2) {
        caption(g, "HISTORY", 268, 606, 11.3, 0xa8b4c8, TextAlign::Left);
        const Array<const char*, 3> times = {"15 s", "1 min", "5 min"};
        for (int j = 0; j < 3; ++j)
            keycap(g, 348 + 85 * j, 590, 85, 33, times[j], scale.index() == j, 0xd2dae4);
    } else {
        caption(g, "AVERAGE", 268, 606, 11.3, 0xa8b4c8, TextAlign::Left);
        const Array<const char*, 3> times = {"Live", "1 s", "5 s"};
        for (int j = 0; j < 3; ++j)
            keycap(g, 348 + 74 * j, 590, 74, 33, times[j], average.index() == j, 0xd2dae4);
    }
    if (screen.index() == 0) {
        caption(g, "RANGE", 596, 606, 11.3, 0xa8b4c8, TextAlign::Left);
        keycap(g, 670, 590, 91, 33, span.text(), false, 0xc8d7e5);
        caption(g, "TILT", 791, 606, 11.3, 0xa8b4c8, TextAlign::Left);
        keycap(g, 838, 590, 127, 33, tilt.text(), false, 0xc8d7e5);
    }
    const char* help =
        over(81, 590, 168, 33) ? "4x measures peaks between samples. A change resets the readings. "
                                 "Neither setting delays the audio."
        : over(650, 12, 279, 37) ? "Always includes all input. Play starts a new measurement with "
                                   "the transport. Hold pauses the meters."
        : over(586, 72, 84, 29)  ? "Pin the current curves and readings until Unpin or closing the "
                                   "editor. Reset keeps the comparison."
        : over(675, 72, 93, 29) && screen.index() == 1
            ? "Smooth balance and correlation across neighbouring frequencies. Mono loss always "
              "keeps full detail."
        : over(675, 72, 93, 29) ? "Line up reference curves by integrated loudness, within "
                                  "30 dB. The numbers and sound stay untouched."
        : over(812, 456, 236, 47)
            ? "Set a loudness target. Headroom estimates the peak margin left after that gain."
        : screen.index() == 1 ? "The left scope shows the mix. The lower strip shows what survives "
                                "in mono. Shift finds a peak."
        : screen.index() == 2 ? "Click to hold a moment. Arrows move in seconds. Shift steps by "
                                "tenths. Esc releases the cursor."
                              : "Shift finds a peak   /   Click locks   /   Esc releases   /   1–3 "
                                "views   /   A pins   /   P holds   /   G for target";
    g.fillStyle(0xa6b2c8);
    g.font(12.5);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.fillText(help, 20, 642);
    digits(g, format("%.1f s", a[13]), 1058, 642, 12.7, 0xc4d49a, TextAlign::Right);
}
