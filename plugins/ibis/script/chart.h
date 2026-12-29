// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

int energyColor(double db) const {
    if (db < -88) return 0x0d202b;
    if (db < -64) return blend(0x0e2331, 0x254663, (db + 88) / 24.0);
    if (db < -42) return blend(0x254663, 0x238384, (db + 64) / 22.0);
    if (db < -27) return blend(0x238384, 0xd3a052, (db + 42) / 15.0);
    return blend(0xd3a052, 0xfa735d, (db + 27) / 17.0);
}
void overview(Canvas& g) const {
    g.fillStyle(0x11232d);
    g.fillRoundRect(18, 62, 716, 384, 8);
    caption(g, "KEY", 32, 87, 11.4, 0xa3bbc7, TextAlign::Left);
    caption(g, "Detector", 74, 87, 12.2, 0xdceef0, TextAlign::Left);
    digits(g, meter.value() <= -120 ? "— dB" : format("%+.1f dB", meter.value()), 214, 87, 13.2,
           0xdceef0, TextAlign::Right);
    const bool cursorOn = over(64, 110, 654, 322);
    if (cursorOn && grab != 15) {
        const int age = roundToInt(ageAt(x));
        digits(g, format("−%.3f s", age / 256.0), 242, 87, 12.6, 0xb8e6db, TextAlign::Left);
        if (age < page.count)
            digits(g, format("%.1f dB", page.score[page.at(age)]), 422, 87, 12.6, 0xcde0d9,
                   TextAlign::Right);
    } else if (!exists(0) && !exists(1))
        caption(g, "Drag to capture a sound", 252, 87, 12.2, 0x7fdccb, TextAlign::Left);
    else if (grab == 15) {
        digits(g, format("%.1f ms", (end - begin + 1) * 1000.0 / 256.0), 243, 87, 13.2,
               accent(example), TextAlign::Left);
        caption(g,
                blending  ? "Blend"
                : example ? "Reject"
                          : "Keep",
                426, 87, 12.6, accent(example), TextAlign::Right);
    } else {
        line(g, 245, 87, 264, 87, 2, 0xf9ce72);
        caption(g, "Open", 272, 87, 12, 0xf4d28c, TextAlign::Left);
        if (mode.index() != 1) {
            line(g, 330, 87, 349, 87, 1.5, 0xff927d);
            caption(g, "Close", 357, 87, 12, 0xffad98, TextAlign::Left);
        }
    }
    button(g, 452, 72, 56, 30, "2 s", span == 2, 0x9fcada);
    button(g, 508, 72, 56, 30, "4 s", span == 4, 0x9fcada);
    button(g, 564, 72, 57, 30, "8 s", span == 8, 0x9fcada);
    button(g, 629, 72, 90, 30, paused ? "Resume" : "Pause", paused, 0xffc37d);
    for (int j = 0; j < 12; ++j) {
        const double v = 110 + (11 - j) * 11;
        g.fillStyle(0x0d202b);
        g.fillRect(64, v, 654, 10.5);
        if (j % 2 == 1 || j == 0) {
            const double f = centreHz(j);
            if (j != 1)
                digits(g, f > 1000 ? format("%.1fk", f * .001) : format("%.0f", f), 56, v + 5.5,
                       10.4, 0x96aeba, TextAlign::Right);
        }
        for (int k = 0; k < 327; ++k) {
            const int a = idiv(k * 256 * span, 327);
            const int b = idiv((k + 1) * 256 * span, 327);
            if (a >= page.count) break;
            double e = 0.0;
            for (int i = a; i < b; ++i) e = max(e, page.energy(i, j));
            if (e > 1.5e-9) {
                g.fillStyle(energyColor(10.0 * log10(e)));
                g.fillRect(716 - k * 2, v, 2.12, 10.2);
            }
        }
    }
    if (grab == 15 || (marked && paused)) {
        const double a = eventX(end) - 1, b = eventX(begin) + 1;
        g.fillStyle(accent(example));
        g.globalAlpha(.24);
        g.fillRect(a, 110, b - a, 132);
        g.globalAlpha(1);
        g.setStroke(accent(example), 1.6);
        g.strokeRect(a, 110, b - a, 132);
    }
}
void contour(Canvas& g) const {
    g.fillStyle(0x0a1922);
    g.fillRect(64, 253, 654, 138);
    for (int i = 0; i <= 7; ++i) {
        const double v = yAt(-12 * i);
        line(g, 64, v, 718, v, 1, i % 2 ? 0x142b39 : 0x203745);
        if (i % 2 == 0 || i == 7)
            digits(g, format("%d", -12 * i), 56, v, 11, 0x98b3bd, TextAlign::Right);
    }
    for (int j = 1; j < 8; ++j) {
        const double a = 64 + 654.0 * j / 8;
        line(g, a, 110, a, 391, 1, j % 2 ? 0x234047 : 0x355055);
    }
    const bool duck = mode.index() == 2;
    caption(g,
            mode.index() == 3 ? "HIT"
            : duck            ? "DUCK"
                              : "OPEN",
            55, 414, 10.4, 0x9fb8c4, TextAlign::Right);
    g.fillStyle(0x0b1a22);
    g.fillRect(64, 399, 654, 31);
    g.save();
    g.clip(64, 253, 654, 177);
    for (int k = 0; k < 654; ++k) {
        const int a = idiv(k * 256 * span, 654);
        if (a >= page.count) break;
        const int b = min(page.count, max(a + 1, idiv((k + 1) * 256 * span, 654)));
        double high = -144.0, gr = 0.0;
        int state = 0;
        for (int t = a; t < b; ++t) {
            const int id = page.at(t);
            high = max(high, page.input[id]);
            state = max(state, page.state[id]);
            if (abs(page.gain[id]) > abs(gr)) gr = page.gain[id];
        }
        const double u = 717 - k;
        const double y0 = clamp(yAt(high), 253.0, 391.0);
        if (y0 < 391) line(g, u + .5, y0, u + .5, 391, 1.1, 0x274555);
        const double db = mode.index() == 3 ? clamp(.5 + gr / 48.0, 0.0, 1.0)
                                            : clamp(-gr / max(1.0, depth.value()), 0.0, 1.0);
        const double h = mode.index() == 3 || duck ? db : 1.0 - db;
        if (h > .01) line(g, u + .5, 430, u + .5, 430 - 28 * h, 1.07, state ? 0x4bbfae : 0x386375);
        if (state == 2) line(g, u + .5, 399, u + .5, 430, 1.5, 0xffc67c);
    }
    g.restore();
    g.save();
    g.clip(64, 253, 654, 138);
    const double lo = yAt(threshold - gap), hi = yAt(threshold);
    if (mode.index() != 1) {
        g.fillStyle(0xff8c70);
        g.globalAlpha(.075);
        g.fillRect(64, hi, 654, lo - hi);
        g.globalAlpha(1.0);
        for (int i = 0; i < 55; ++i) line(g, 64 + i * 12, lo, 71 + i * 12, lo, 1.5, 0xff9c88);
    }
    g.setStroke(0xeaf9f8, 1.5);
    g.beginPath();
    for (int i = 0; i < min(page.count, 256 * span); ++i) {
        const double a = eventX(i);
        const double b = clamp(yAt(page.score[page.at(i)]), 251.0, 394.0);
        if (!i)
            g.moveTo(a, b);
        else
            g.lineTo(a, b);
    }
    g.stroke();
    line(g, 64, hi, 718, hi, 1.5, 0xf9cf70);
    g.fillStyle(0xf9cf70);
    g.fillRoundRect(665, clamp(hi - 10, 253.0, 371.0), 53, 20, 3);
    digits(g, format("%.1f", threshold.value()), 691, clamp(hi, 263.0, 381.0), 11.6, 0x13202a,
           TextAlign::Center);
    g.restore();
    if (over(64, 110, 654, 322) && grab != 15) line(g, x, 110, x, 431, 1, 0xd1eae8);
}
