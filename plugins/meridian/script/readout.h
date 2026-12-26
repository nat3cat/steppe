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
        g.fillStyle(0x111928);
        g.fillRoundRect(u, 161, 18, 247, 3);
        g.save();
        g.clip(u, 161, 18, 247);
        g.fillStyle(0x67c7ad);
        if (j < 2) {
            g.fillRect(u, max(y0, goal), 18, 408.0 - max(y0, goal));
            if (y0 < goal) {
                g.fillStyle(0xf5b062);
                g.fillRect(u, y0, 18, goal - y0);
            }
        } else {
            g.fillStyle(0x779fd7);
            g.fillRect(u, y0, 18, 408 - y0);
            if (reading > 0.0) {
                g.fillStyle(0xfc6959);
                g.fillRect(u, y0, 18, altitude(0.0) - y0);
            }
        }
        for (int i = 0; i <= 57; ++i) {
            const double v = altitude(i - 54);
            line(g, u, v, u + 18, v, .7, 0x273147);
        }
        if (haveB && b[13] > 0.0 && b[slot] > -54) {
            const double mark = altitude(b[slot]);
            line(g, u, mark, u + 18, mark, 5, 0x211931);
            line(g, u, mark, u + 18, mark, 3, 0xd6b7ff);
        }
        g.restore();
        caption(g, !j ? "M" : j == 1 ? "S" : "P", u + 9, 424, 11.4, 0xc5d3ef, TextAlign::Center);
    }
    for (int j = 0; j <= 9; ++j) {
        const double v = altitude(-6 * j);
        digits(g, format("%d", -6 * j), 910, v, 10.4, 0xa6b4cc, TextAlign::Right);
    }
    line(g, 813, goal, 864, goal, 3.8, 0x172433);
    line(g, 813, goal, 864, goal, 1.7, 0xeafcbf);
    line(g, 865, altitude(0.0), 891, altitude(0.0), 1.5, 0xf2765a);
}
void metrics(Canvas& g) const {
    const bool has = a[13] > 0.0, valid = loudness(a) > -120.0;
    g.fillStyle(0x232838);
    g.fillRoundRect(795, 62, 267, 517, 9);
    caption(g, "INTEGRATED", 815, 88, 12, 0xc3d1e3, TextAlign::Left);
    digits(g, "LUFS", 1040, 88, 12.7, 0xacc0d5, TextAlign::Right);
    digits(g, valid ? format("%.2f", a[2]) : "—", 816, 124, 37.0, 0xdaf5a2, TextAlign::Left);
    if (valid) {
        g.fillStyle(a[2] > aim ? 0x4d3335 : 0x32463e);
        g.fillRoundRect(969, 109, 75, 29, 4);
        digits(g, format("%+.1f", a[2] - aim), 1006, 123, 14.4, a[2] > aim ? 0xffba90 : 0xbcf3d7,
               TextAlign::Center);
    }
    scales(g);
    const Array<const char*, 5> names = {"Momentary", "Short term", "Range",
                                         peakMode.index() ? "Max dBTP" : "Max dBFS", "Crest"};
    const Array<int, 5> ids = {0, 1, 3, 5, 6};
    for (int i = 0; i < 5; ++i) {
        const double v = 168 + i * 55;
        const double value = a[ids[i]];
        const bool missing = !has || value <= -120.0 || (i == 2 && a[13] < 3.1);
        caption(g, names[i], 931, v, 12, 0xaebed7, TextAlign::Left);
        digits(g, missing ? "—" : format("%.1f", value), 931, v + 24, 19,
               i == 3 && value > 0 && has ? 0xff9176 : 0xe7edf6, TextAlign::Left);
    }
    line(g, 814, 445, 1044, 445, 1, 0x404b62);
    caption(g, "Target", 816, 480, 13.3, 0xc7d6e9, TextAlign::Left);
    const bool hot = over(812, 456, 236, 47) || grab == 2 || entry.field;
    g.fillStyle(hot ? 0x324559 : 0x141d2e);
    g.fillRoundRect(908, 459, 135, 42, 5);
    if (entry.field && !entry.empty())
        entry.draw(g, 975, 480, 17, 0xf3fbd1);
    else
        digits(g, format("%.1f LUFS", aim.value()), 975, 480, 15.5, 0xcef0a0, TextAlign::Center);
    caption(g, "Headroom at target", 815, 523, 12.2, 0xb5c4da, TextAlign::Left);
    const double margin = a[2] - aim - a[5];
    digits(g, valid ? format("%+.2f dB", margin) : "—", 814, 550, 22,
           valid && margin < 0 ? 0xff9e89 : 0x95dfbd, TextAlign::Left);
}
