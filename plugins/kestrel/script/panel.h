// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void buttons(Canvas& g, double x, double y, double w, double h, const char* label, bool active,
             int color) const {
    const bool hot = over(x, y, w, h);
    g.fillStyle(active ? (hot ? blend(color, 0xffffff, .14) : color) : hot ? 0x423b4d : 0x2b2933);
    g.fillRoundRect(x, y, w, h, 5.0);
    caption(g, label, x + w * .5, y + h * .5, 12.2,
            active ? 0x1d1923
            : hot  ? 0xfff6e8
                   : 0xd6d0d8,
            TextAlign::Center);
}
void falcon(Canvas& g) const {
    // The two leading edges and the divided tail.
    g.fillStyle(0xffc267);
    g.beginPath();
    g.moveTo(17, 15);
    g.lineTo(39, 24);
    g.lineTo(46, 31);
    g.lineTo(56, 28);
    g.lineTo(64, 31);
    g.lineTo(56, 32);
    g.lineTo(45, 39);
    g.lineTo(24, 49);
    g.lineTo(28, 42);
    g.lineTo(18, 42);
    g.lineTo(38, 34);
    g.lineTo(31, 29);
    g.lineTo(27, 24);
    g.lineTo(35, 27);
    g.closePath();
    g.fill();
    g.fillStyle(0xf0a157);
    g.beginPath();
    g.moveTo(42, 23);
    g.lineTo(59, 13);
    g.lineTo(51, 27);
    g.lineTo(47, 28);
    g.fill();
}
void header(Canvas& g) const {
    g.save();
    falcon(g);
    g.fillStyle(0xfff2d8);
    g.serifItalicFont(29);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.fillText("Kestrel", 73, 31);
    caption(g, "PEAK LIMITER", 177, 35, 11, 0xbab2bc, TextAlign::Left);
    const Array<const char*, 4> modes = {"Limit", "Equal gain", "Removed", "Dry"};
    for (int i = 0; i < 4; ++i)
        buttons(g, 284 + i * 103.75, 14, 101.75, 36, modes[i], listen.index() == i,
                i == 0 ? 0x91ceb6 : 0xffbd76);
    buttons(g, 733, 14, 110, 36, "Sample", detect.index() == 0, 0xc9b9db);
    buttons(g, 845, 14, 112, 36, "4x ISP", detect.index() == 1, 0xffc267);
    g.restore();
}

void valueBox(Canvas& g, int f, int accent) const {
    const double x = centre(f), y = printY(f);
    const double size = f < 3 ? 16.0 : 14.4;
    const bool hot = over(x - 47, y - 16, 94, 32) || f == drag || entry.field == f;
    g.fillStyle(hot ? 0x100f15 : 0x1a1920);
    g.fillRoundRect(x - 45, y - 14, 90, 28, 5);
    if (hot) {
        g.setStroke(accent, 1.25);
        g.strokeRoundRect(x - 45, y - 14, 90, 28, 5);
    }
    if (entry.field == f && !entry.empty())
        entry.draw(g, x, y, size, accent);
    else if (f < 3)
        digits(g, format("%+.2f dB", control(f).value()), x, y, 14.8, accent, TextAlign::Center);
    else
        digits(g, control(f).text(), x, y, size, hot ? accent : 0xf7f3e9, TextAlign::Center);
}
void fader(Canvas& g, int f) const {
    const bool rightSide = f == 2;
    const double x = centre(f);
    const double rail = x + (rightSide ? 15.0 : -15.0);
    const double label = rightSide ? x - 28.0 : x + 28.0;
    const int accent = rightSide ? 0xa3e3cb : 0xffbd61;
    const double y = faderY(f);
    const bool hot = drag == f || (inside && atControl(mx, my) == f);
    g.fillStyle(hot ? 0x302d39 : 0x262530);
    g.fillRoundRect(x - 53, 76, 106, 331, 10);
    caption(g, rightSide ? "CEILING" : "GAIN", x, 98, 13, accent, TextAlign::Center);
    const int intervals = rightSide ? 12 : 20;
    for (int i = 0; i <= intervals; ++i) {
        const double cy = 127 + 220.0 * i / intervals;
        const int db = (rightSide ? 0 : 36) - 3 * i;
        const double width = i % 2 ? 5.0 : 11.0;
        const double leftX = rail + (rightSide ? -14.0 : 14.0);
        line(g, leftX, cy, leftX + (rightSide ? -width : width), cy, 1.0,
             db == 0 ? accent : 0x676373);
        if (i % 2 == 0)
            digits(g, db == 0 ? "0" : format("%+d", db), label, cy, 11.7,
                   db == 0 ? accent : 0xb9b3bf, TextAlign::Center);
    }
    g.fillStyle(0x0e0f16);
    g.fillRoundRect(rail - 5, 122, 10, 230, 5);
    g.fillStyle(blend(accent, 0x27232e, .36));
    g.fillRoundRect(rail - 2, y, 4, 350 - y, 2);
    g.fillStyle(0x0e0f16);
    g.fillRoundRect(rail - 18, y - 12, 36, 29, 5);
    g.linearGradient(0, y - 11, 0, y + 13, blend(accent, 0xffffff, .32),
                     blend(accent, 0x1a1320, .24));
    g.fillRoundRect(rail - 17, y - 12, 34, 24, 4);
    line(g, rail - 16, y, rail + 16, y, 2, 0x2b1e25);
    line(g, rail - 13, y - 6, rail + 13, y - 6, 1, blend(accent, 0xffffff, .6));
    valueBox(g, f, accent);
}

void pad(Canvas& g, int f) const {
    const double x = centre(f), y = 467;
    const bool hot = drag == f || (inside && atControl(mx, my) == f);
    const int accent = f < 5 ? 0xffbe69 : f == 5 ? 0xe4a2af : 0x9de1cb;
    if (hot) {
        g.fillStyle(0x393440);
        g.fillRoundRect(x - 56, 426, 112, 104, 7);
    }
    caption(g, control(f).name(), x, 443, 13, 0xede5dd, TextAlign::Center);
    const double u = control(f).normalized();
    for (int j = 0; j < 21; ++j) {
        const double val = j / 20.0;
        const double tall = j % 5 ? 3.5 : 6.2;
        const double xj = x - 42 + j * 4.2;
        line(g, xj, y - tall, xj, y + tall, 2.1, val < u ? accent : 0x605b68);
    }
    const double pos = x - 42 + 84 * u;
    g.fillStyle(accent);
    g.fillRoundRect(pos - 3, y - 10, 6, 20, 2);
    valueBox(g, f, accent);
}
void footer(Canvas& g) const {
    g.fillStyle(0x27252e);
    g.fillRoundRect(16, 419, 942, 118, 10);
    for (int f = 3; f <= 7; ++f) pad(g, f);
    line(g, 621, 433, 621, 524, 1.2, 0x46424e);
    caption(g, "LOOKAHEAD", 637, 438, 11.7, 0xbbafbe, TextAlign::Left);
    digits(g, format("%d samples", framesBehind.get()), 948, 438, 11.5, 0xc6bcca, TextAlign::Right);
    const Array<const char*, 6> times = {"Live", "0.5 ms", "1.5 ms", "4 ms", "9 ms", "18 ms"};
    for (int i = 0; i < 6; ++i)
        buttons(g, 635 + (i % 3) * 106, 453 + idiv(i, 3) * 37, 103, 34, times[i], lead.index() == i,
                0xc2b3d2);
}

void draw(Canvas& g) {
    g.linearGradient(0, 0, 0, 548, 0x24212b, 0x17181e);
    g.fillRect(0, 0, 974, 548);
    line(g, 0, 63, 974, 63, 1, 0x38343d);
    header(g);
    fader(g, 1);
    fader(g, 2);
    footer(g);
    histories(g);
    readings(g);
}
