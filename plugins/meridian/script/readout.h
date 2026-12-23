// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

double altitude(double level) const {
    return 408.0 - 247.0 * clamp((level + 54.0) / 57.0, 0.0, 1.0);
}
void scales(Canvas& g) const {
    const double goal = altitude(aim);
    for (int j = 0; j < 3; ++j) {
        const double u = 817 + 26 * j;
        const int slot = j == 2 ? 12 : j;
        const double reading = a[13] > 0.0 ? a[slot] : -120.0;
        const double y0 = altitude(reading);
        g.fillStyle(0xd3d6cf);
        g.fillRoundRect(u, 161, 18, 247, 3);
        g.save();
        g.clip(u, 161, 18, 247);
        g.fillStyle(0x216966);
        if (j < 2) {
            g.fillRect(u, max(y0, goal), 18, 408.0 - max(y0, goal));
            if (y0 < goal) {
                g.fillStyle(0xcc6a31);
                g.fillRect(u, y0, 18, goal - y0);
            }
        } else {
            g.fillStyle(0x283c5a);
            g.fillRect(u, y0, 18, 408 - y0);
            if (reading > 0.0) {
                g.fillStyle(0xca4530);
                g.fillRect(u, y0, 18, altitude(0.0) - y0);
            }
        }
        for (int i = 0; i <= 57; ++i) {
            const double v = altitude(i - 54);
            line(g, u, v, u + 18, v, .7, 0xe0e2d7);
        }
        if (haveB && b[13] > 0.0 && b[slot] > -54) {
            const double mark = altitude(b[slot]);
            line(g, u, mark, u + 18, mark, 5, 0xf3f4e9);
            line(g, u, mark, u + 18, mark, 3, 0x7154bf);
        }
        g.restore();
        caption(g, !j ? "M" : j == 1 ? "S" : "P", u + 9, 424, 11.4, 0x33404d, TextAlign::Center);
    }
    for (int j = 0; j <= 9; ++j) {
        const double v = altitude(-6 * j);
        digits(g, format("%d", -6 * j), 910, v, 10.4, 0x445159, TextAlign::Right);
    }
    line(g, 813, goal, 864, goal, 1.7, 0x252c33);
    line(g, 865, altitude(0.0), 891, altitude(0.0), 1.5, 0xab3f2d);
}
void metrics(Canvas& g) const {
    const bool has = a[13] > 0.0, valid = loudness(a) > -120.0;
    g.fillStyle(0xedeee4);
    g.fillRoundRect(795, 62, 267, 517, 9);
    caption(g, "INTEGRATED", 815, 88, 12, 0x354044, TextAlign::Left);
    digits(g, "LUFS", 1040, 88, 12.7, 0x455058, TextAlign::Right);
    digits(g, valid ? format("%.2f", a[2]) : "—", 816, 124, 37.0, 0x162832, TextAlign::Left);
    if (valid) {
        g.fillStyle(0xd6dfd0);
        g.fillRoundRect(969, 109, 75, 29, 4);
        digits(g, format("%+.1f", a[2] - aim), 1006, 123, 14.4, 0x24423f, TextAlign::Center);
    }
    scales(g);
    const Array<const char*, 5> names = {"Momentary", "Short term", "Range",
                                         peakMode.index() ? "Max dBTP" : "Max dBFS", "Crest"};
    const Array<int, 5> ids = {0, 1, 3, 5, 6};
    for (int i = 0; i < 5; ++i) {
        const double v = 168 + i * 55;
        const double value = a[ids[i]];
        const bool missing = !has || value <= -120.0 || (i == 2 && a[13] < 3.1);
        caption(g, names[i], 931, v, 12, 0x4a595e, TextAlign::Left);
        digits(g, missing ? "—" : format("%.1f", value), 931, v + 24, 19,
               i == 3 && value > 0 && has ? 0xb8322a : 0x172633, TextAlign::Left);
    }
    line(g, 814, 445, 1044, 445, 1, 0xc4ccbf);
    caption(g, "Target", 816, 480, 13.3, 0x394953, TextAlign::Left);
    const bool hot = over(812, 456, 236, 47) || grab == 2 || entry.field;
    g.fillStyle(hot ? 0xcfddc7 : 0xdce2d6);
    g.fillRoundRect(908, 459, 135, 42, 5);
    if (entry.field && !entry.empty())
        entry.draw(g, 975, 480, 17, 0x14222f);
    else
        digits(g, format("%.1f LUFS", aim.value()), 975, 480, 15.5, 0x17312a, TextAlign::Center);
    caption(g, "Headroom at target", 815, 523, 12.2, 0x3a5056, TextAlign::Left);
    const double margin = a[2] - aim - a[5];
    digits(g, valid ? format("%+.2f dB", margin) : "—", 814, 550, 22,
           valid && margin < 0 ? 0xbc3721 : 0x205b4d, TextAlign::Left);
}
