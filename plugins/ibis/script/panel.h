// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void examples(Canvas& g) const {
    g.fillStyle(0x142833);
    g.fillRoundRect(746, 62, 284, 176, 7);
    button(g, 762, 72, 86, 30, "Keep", example == 0, accent(0));
    button(g, 848, 72, 87, 30, "Reject", example == 1, accent(1));
    button(g, 942, 72, 73, 30, "Clear", false, 0xdbebe9);
    for (int i = 0; i < 12; ++i) {
        const double a = 772.5 + 21 * i;
        g.fillStyle(over(a - 10.5, 108, 21, 100) ? 0x2c4555 : 0x0c1d29);
        g.fillRoundRect(a - 8.8, 113, 17.6, 88, 2);
        const double val = amount(example, i);
        if (val > -60) {
            const double h = 88 + val * 88 / 60;
            g.linearGradient(a, 113, a, 201, accent(example),
                             blend(0x13242d, accent(example), .28));
            g.fillRoundRect(a - 8.8, 201 - h, 17.6, h, min(2.0, h * .5));
        }
        const double other = amount(1 - example, i);
        if (other > -60) {
            const double b = 113 - other * 88 / 60;
            line(g, a - 8.7, b, a + 8.7, b, 2.1, accent(1 - example));
        }
        if (i % 3 == 0 || i == 11) {
            const double f = centreHz(i);
            digits(g, f > 1000 ? format("%.1fk", f * .001) : format("%.0f", f), a, 218, 10.7,
                   0xa4c2ce, TextAlign::Center);
        }
    }
    if (!exists(0) && !exists(1)) {
        g.fillStyle(0x152b39);
        g.fillRoundRect(781, 130, 214, 54, 6);
        caption(g, "Drag over the history", 888, 147, 12.8, 0xccece7, TextAlign::Center);
        caption(g, "or draw the bands here", 888, 166, 12.8, 0xccece7, TextAlign::Center);
    }
}
void detect(Canvas& g) const {
    g.fillStyle(0x142833);
    g.fillRoundRect(746, 246, 284, 200, 7);
    caption(g, "Selectivity", 763, 265, 13, 0xd3e1e9, TextAlign::Left);
    number(g, 12, 972, 265, 13, 0x74e5c9);
    line(g, 766, 289, 1010, 289, 5, 0x07141a);
    line(g, 766, 289, 766 + 244 * focus.value(), 289, 3.5, 0x78d6c7);
    g.fillStyle(0x9be7d8);
    g.fillCircle(766 + 244 * focus.value(), 289, 6);
    caption(g, "KEY FILTER", 763, 321, 11, 0x99b9c6, TextAlign::Left);
    const double a = freqX(hp), b = freqX(lp);
    g.fillStyle(0x0c1b24);
    g.fillRect(766, 337, 244, 58);
    for (int i = 0; i < 4; ++i) line(g, 766, 344 + i * 15, 1010, 344 + i * 15, 1, 0x1b3341);
    for (int i = 0; i < 3; ++i) {
        const double f = i == 0 ? 100 : i == 1 ? 1000 : 10000;
        line(g, freqX(f), 337, freqX(f), 395, 1, 0x284453);
    }
    g.save();
    g.clip(766, 337, 244, 58);
    g.setStroke(0x9dd8ec, 2.2);
    g.beginPath();
    for (int j = 0; j <= 122; ++j) {
        const double u = 766 + 2 * j;
        const double low = hp <= 20 ? 0 : pow(hp / hzAt(u), 4.0);
        const double high = lp >= 22000 ? 0 : pow(hzAt(u) / lp, 4.0);
        const double v = 345.0 + 15.0 * log10((1.0 + low) * (1.0 + high));
        if (!j)
            g.moveTo(u, v);
        else
            g.lineTo(u, v);
    }
    g.stroke();
    g.restore();
    for (int i = 0; i < 2; ++i) {
        const double handle = i ? b : a;
        line(g, handle, 340, handle, 395, 1.5, 0xffcb90);
        g.fillStyle(0xfecd8d);
        g.fillCircle(handle, 350, 5);
        digits(g, i ? "LP" : "HP", i ? 908 : 763, 420, 11.3, 0xa0bbc7, TextAlign::Left);
        number(g, i ? 14 : 13, i ? 971 : 834, 420, 12.7, 0xffce93);
    }
    if (over(763, 337, 250, 58)) {
        digits(g, format("%.0f Hz", hzAt(x)), 1012, 321, 11.5, 0xcce8ec, TextAlign::Right);
    } else if (over(762, 108, 252, 100) || grab == 16) {
        digits(g, format("%.1f dB", amount(example, binAt(x))), 1012, 321, 11.5, accent(example),
               TextAlign::Right);
    }
}

void draw(Canvas& g) {
    if (!paused && grab != 15) capture();
    g.fillStyle(0x09161e);
    g.fillRect(0, 0, 1048, 636);
    heading(g);
    overview(g);
    contour(g);
    examples(g);
    detect(g);
    controlsRow(g);
    footer(g);
}
