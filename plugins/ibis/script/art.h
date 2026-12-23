// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void button(Canvas& g, double a, double b, double w, double h, const char* text, bool on,
            int tint) const {
    const bool hot = over(a, b, w, h);
    g.fillStyle(on ? (hot ? blend(tint, 0xffffff, .15) : tint) : hot ? 0x2d4654 : 0x1e323e);
    g.fillRoundRect(a, b, w - 2, h, 5);
    caption(g, text, a + .5 * (w - 2), b + .5 * h, 12.4, on ? 0x0d2530 : 0xd7e5ec,
            TextAlign::Center);
}
int accent(int i) const { return i == 0 ? 0x77ead6 : 0xff9579; }
void heading(Canvas& g) const {
    // Wading ibis, with a downcurved bill.
    g.fillStyle(0xff896d);
    g.beginPath();
    g.moveTo(14, 30);
    g.bezierCurveTo(29, 30, 32, 21, 44, 27);
    g.bezierCurveTo(50, 31, 41, 17, 51, 13);
    g.bezierCurveTo(58, 10, 61, 14, 63, 17);
    g.bezierCurveTo(52, 14, 53, 22, 54, 29);
    g.bezierCurveTo(55, 45, 32, 47, 24, 34);
    g.lineTo(14, 35);
    g.fill();
    g.setStroke(0xffb38f, 1.8);
    g.beginPath();
    g.moveTo(62, 16);
    g.quadraticCurveTo(76, 19, 77, 35);
    g.stroke();
    line(g, 34, 41, 33, 50, 1.5, 0xff987a);
    line(g, 43, 41, 44, 50, 1.5, 0xff987a);
    g.fillStyle(0x0c1921);
    g.fillCircle(57, 15, 1.3);
    g.beginPath();
    g.moveTo(27, 34);
    g.quadraticCurveTo(40, 36, 45, 32);
    g.quadraticCurveTo(37, 41, 27, 34);
    g.fill();
    g.serifItalicFont(33);
    g.fillStyle(0xfcf3e1);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.fillText("Ibis", 91, 31);
    const Array<const char*, 4> modes = {"Gate", "Expand", "Duck", "Shape"};
    const Array<const char*, 4> taps = {"Result", "Key", "Change", "Dry"};
    for (int i = 0; i < 4; ++i) {
        button(g, 196 + 84.5 * i, 13, 84.5, 36, modes[i], mode.index() == i, 0xff9979);
        button(g, 731 + 75.25 * i, 13, 75.25, 36, taps[i], listen.index() == i,
               i ? 0xffcd8a : 0xaad9f2);
    }
    button(g, 551, 13, 81, 36, "Input", key.index() == 0, 0x9ce3d1);
    button(g, 632, 13, 81, 36, "External", key.index() == 1, plugged.get() ? 0x9ce3d1 : 0xffca81);
}

void number(Canvas& g, int i, double a, double b, double font, int color) const {
    const bool hot = under() == i || grab == i || entry.field == i;
    if (hot) {
        g.fillStyle(0x0b171f);
        g.fillRoundRect(a - 48, b - 14, 96, 28, 5);
        if (entry.field == i) {
            g.setStroke(color, 1);
            g.strokeRoundRect(a - 48, b - 14, 96, 28, 5);
        }
    }
    if (entry.field == i && !entry.empty())
        entry.draw(g, a, b, font, color);
    else {
        const char* text = i == 3 && depth >= 96.0 ? "Mute" : control(i).text();
        digits(g, text, a, b, font, hot ? 0xffffff : color, TextAlign::Center);
    }
}
void controlsRow(Canvas& g) const {
    const double w = width();
    g.fillStyle(0x172a35);
    g.fillRoundRect(18, 457, 1012, 99, 7);
    for (int i = 0; i < controls(); ++i) {
        const int f = field(i);
        const double a = 18 + (i + .5) * w;
        const double r = .5 * w - 18;
        const int hue = f == 1             ? 0xf3ce76
                        : f <= 3 || f == 7 ? 0xa4d4e6
                        : f == 8 || f == 9 ? 0xff9579
                                           : 0x87dece;
        const double u = control(f).normalized();
        if (i) line(g, a - .5 * w, 472, a - .5 * w, 541, 1, 0x29404e);
        caption(g, control(f).name(), a, 478, 13, 0xe9f0f0, TextAlign::Center);
        number(g, f, a, 507, controls() > 6 ? 13.3 : 15.5, hue);
        line(g, a - r, 536, a + r, 536, 4, 0x0a1721);
        const double ref = f == 8 ? 24.0 / 42.0 : f == 9 ? 30.0 / 48.0 : 0.0;
        line(g, a - r + 2 * r * min(u, ref), 536, a - r + 2 * r * max(u, ref), 536, 3, hue);
        g.fillStyle(hue);
        g.fillCircle(a - r + 2 * r * u, 536, 4.7);
    }
}
void hint(Canvas& g) const {
    const int f = grab > 0 && grab < 15 ? grab : under();
    const char* line1 =
        grab == 15 ? (blending ? "Blend this passage into the selected profile."
                               : "Release to teach the selected profile.")
        : key.index() == 1 && !plugged.get()
            ? "External key disconnected. The input passes through until a key arrives."
        : over(64, 110, 654, 134)
            ? "Drag to learn   /   Alt rejects   /   Ctrl blends   /   P pauses   /   Wheel zooms"
        : f == 12
            ? "Higher Selectivity costs mismatched sounds more dB. Zero ignores both profiles."
        : f == 7 ? "Each decibel below Threshold now loses the displayed amount at the output."
        : f == 8 || f == 9 || f == 10
            ? "Strike moves towards Body over Length. Each new onset restarts the shape."
        : f == 11 ? "Rise above the recent level that counts as another hit during a sustain."
        : f == 2 || grab == 18
            ? "The lower line ends a note. Hold begins when the key drops below it."
        : f == 3 ? "Range limits the cut. A fully shut gate at 96 dB gives silence."
        : mode.index() == 1 && (f == 1 || grab == 17 || over(58, 248, 665, 148))
            ? "Drag Threshold to change where expansion starts."
        : f == 1 || grab == 17 || over(58, 248, 665, 148)
            ? "Drag the gold line to set Threshold. Alt-drag to lower the closing point."
        : f >= 13 || grab >= 19 || over(757, 308, 263, 90)
            ? "Move either corner to filter the key level. K lets you hear the key."
        : over(746, 64, 284, 174) || grab == 16 ? "Draw across the bands   /   W selects Keep   /  "
                                                  " R selects Reject   /   Delete clears"
        : over(134, 565, 355, 34)
            ? "Longer waits let the key identify the body before the attack arrives."
            : "Drag over a sound to learn it   /   Click a value to type   /   Shift fine   /   T "
              "for Threshold   /   K for Key";
    g.font(12.4);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.fillStyle(0xb0c9d4);
    g.fillText(line1, 19, 615);
}
void footer(Canvas& g) const {
    caption(g, "LOOKAHEAD", 20, 582, 11.8, 0xb3cbd4, TextAlign::Left);
    const Array<const char*, 5> times = {"Live", "3 ms", "9 ms", "18 ms", "36 ms"};
    for (int i = 0; i < 5; ++i)
        button(g, 134 + 71 * i, 565, 71, 34, times[i], preview.index() == i, 0xe8d5a6);
    digits(g, format("%d samples", delay.get()), 507, 582, 12.6, 0x9fb9c5, TextAlign::Left);
    hint(g);
    digits(g, format("REJECT  %5.1f dB", discount.value()), 1019, 615, 12, 0xffad90,
           TextAlign::Right);
    caption(g, "GAIN", 683, 582, 11.8, 0xb4cbd3, TextAlign::Left);
    const double db = gain.value();
    g.fillStyle(0x213b48);
    g.fillRoundRect(739, 578, 192, 8, 4);
    const double end = 883 + clamp(db, -54.0, 18.0) * 8 / 3.0;
    line(g, min(883.0, end), 582, max(883.0, end), 582, 6, db < 0 ? 0xff977c : 0x88ead6);
    line(g, 883, 574, 883, 590, 1.5, 0xd8e9e6);
    digits(g, db <= -95.98 ? "Mute" : format("%+.1f dB", db), 1026, 582, 13.8, 0xf0ece0,
           TextAlign::Right);
}
