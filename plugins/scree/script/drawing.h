// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

struct Display {
    Array<double, 681> in, cut, extra;
    double age = 0.0;
    void read(const Page& p) {
        if (p.age == age) return;
        const double diff = p.age > age && age > 0.0 ? p.age - age : 4.0;
        age = p.age;
        int k = 0;
        for (int j = 0; j <= 680; ++j) {
            const double f = 20.0 * exp2(j / 68.0);
            double a = p.read(f, 0), b = p.read(f, 1), c = p.read(f, 2);
            // In the treble a pixel can contain many narrow lines.
            // Retain their maxima even when the pointer falls between bins.
            const double end = f * 1.00511;
            while (k <= p.end && k * p.step <= end) {
                if (k * p.step >= 19.9) {
                    a = max(a, p.main[k] * 1.0);
                    b = max(b, p.cut[k] * 1.0);
                    c = max(c, p.aux[k] * 1.0);
                }
                ++k;
            }
            in[j] = a;
            cut[j] = max(b, cut[j] - diff * 55.0);
            extra[j] = c;
        }
    }
};
Display lines;
double chartY(double db) const { return 111.0 - 1.92 * db; }
double cutY(double db) const { return 111.0 + db * 180.0 / max(12.0, depth.value()); }
void grid(Canvas& g) const {
    for (int i = 0; i <= 8; ++i) {
        const double v = chartY(-12 * i);
        line(g, 68, v, 748, v, 1.0, i % 2 ? 0x352e37 : 0x483e46);
        digits(g, i ? format("−%d", 12 * i) : "0", 54, v, 11, 0xcabcc3, TextAlign::Right);
    }
    const Array<int, 18> labels = {20,  30,   50,   70,   100,  150,  200,  300,   500,
                                   700, 1000, 1500, 2000, 3000, 5000, 7000, 10000, 20000};
    for (int i = 0; i < 18; ++i) {
        const int hz = labels[i];
        const double u = xAt(hz);
        const bool strong = i % 2 == 0 || i == 17;
        line(g, u, 111, u, 295, 1, strong ? 0x463b44 : 0x342c36);
        if (strong)
            digits(g, hz < 1000 ? format("%d", hz) : format("%dk", idiv(hz, 1000)), u, 312, 11.5,
                   0xdacdd1, TextAlign::Center);
    }
}
void spectrum(Canvas& g) const {
    grid(g);
    g.save();
    g.clip(68, 110, 680, 186);
    if (page.age > 0.0) {
        g.beginPath();
        g.moveTo(68, 111);
        for (int i = 0; i <= 680; ++i) g.lineTo(68 + i, cutY(lines.cut[i]));
        g.lineTo(748, 111);
        g.closePath();
        g.linearGradient(68, 111, 68, 249, 0x7b4136, 0x492f35);
        g.globalAlpha(.62);
        g.fill();
        g.globalAlpha(1.0);
        g.setStroke(0xff9566, 1.7);
        g.beginPath();
        g.moveTo(68, cutY(lines.cut[0]));
        for (int i = 1; i <= 680; ++i) g.lineTo(68 + i, cutY(lines.cut[i]));
        g.stroke();
        if (mode.index() == 3 || (mode.index() == 2 && page.key)) {
            g.setStroke(0x81dae4, 1.4);
            g.beginPath();
            g.moveTo(68, chartY(lines.extra[0]));
            for (int i = 1; i <= 680; ++i) g.lineTo(68 + i, chartY(lines.extra[i]));
            g.stroke();
        }
        g.setStroke(0xfdf9f5, 1.55);
        g.beginPath();
        g.moveTo(68, chartY(lines.in[0]));
        for (int i = 1; i <= 680; ++i) g.lineTo(68 + i, chartY(lines.in[i]));
        g.stroke();
    }
    if (mode.index() == 0 || mode.index() == 2) {
        const double v = chartY(threshold);
        for (int j = 0; j < 62; ++j)
            line(g, 68 + 11 * j, v, 74 + 11 * j, v, 1, mode.index() == 2 ? 0x81dae4 : 0xca9d96);
    }
    if (mode.index() == 1) {
        const double u = xAt(edge);
        line(g, u, 113, u, 295, 1.4, 0x95dbdc);
        g.fillStyle(0x95dbdc);
        g.fillCircle(u, 125, 5.5);
        g.fillCircle(u, 281, 5.5);
    }
    if ((over(60, 107, 696, 304) || grab >= 21) && grab != 24) {
        const double u = clamp(x, 68.0, 748.0);
        line(g, u, 111, u, 295, 1.0, 0xfee3b7);
        if (page.age > 0.0) {
            g.fillStyle(0xffb28b);
            g.fillCircle(u, cutY(lines.cut[roundToInt(u - 68)]), 3.5);
            g.fillStyle(0xffffff);
            g.fillCircle(u, chartY(lines.in[roundToInt(u - 68)]), 3.5);
        }
    }
    g.restore();
}
void contourBars(Canvas& g) const {
    g.fillStyle(0x392f38);
    g.fillRoundRect(60, 331, 696, 80, 4);
    for (int i = 0; i <= 40; ++i) {
        const double u = columnX(i), weight = contour[i].weight;
        const double v = 408.0 - 72.0 * weight;
        const bool overBar = (over(60, 107, 696, 304) || grab >= 21) && i == atX(x);
        const double active =
            page.age > 0.0 ? clamp(lines.cut[i * 17] / max(depth.value(), .1), 0.0, 1.0) : 0.0;
        if (weight > 0.0) {
            g.fillStyle(overBar ? 0xfbb083 : blend(0x80616a, 0xe57850, active));
            g.fillRoundRect(u - 7, v, 14, max(1.0, 408.0 - v), 1.5);
        }
        line(g, u - 6.5, v, u + 6.5, v, 1.5, overBar ? 0xfff2d0 : 0xfab992);
        if (i % 4 == 0) line(g, u, 412, u, 415, 1.2, 0xb69395);
    }
    for (int i = 0; i < 3; ++i)
        digits(g, format("%d", 100 - 50 * i), 54, 337 + i * 35, 11, 0xdacdd1, TextAlign::Right);
    caption(g, "WEIGHT", 33, 431, 11.7, 0xe6ced3, TextAlign::Left);
    if (over(60, 107, 696, 304) || grab >= 21) {
        const int k = atX(x);
        digits(g, format("%.0f Hz   %.0f%%", lineHz(k), 100.0 * contour[k].weight.value()), 105,
               431, 12.7, 0xffc096, TextAlign::Left);
    } else
        caption(g, "Paint the range above", 105, 431, 12.2, 0xbfaeb7, TextAlign::Left);
    const Array<const char*, 5> operations = {"All", "Clear", "Smooth", "Invert", "Undo"};
    for (int i = 0; i < 5; ++i) darkButton(g, 304 + 91 * i, 417, 91, 27, operations[i], false);
}
void legend(Canvas& g) const {
    line(g, 35, 87, 55, 87, 2, 0xfffbf7);
    caption(g, "Input", 64, 87, 12.4, 0xfffbf7, TextAlign::Left);
    line(g, 116, 87, 136, 87, 2, 0xff9369);
    caption(g, "Cut", 145, 87, 12.4, 0xffaa80, TextAlign::Left);
    if (!over(60, 107, 696, 304) && grab < 21) {
        digits(g, format("0…−%.0f dB", max(depth.value(), 12.0)), mode.index() == 1 ? 217 : 326, 87,
               11.8, 0xe4ab93, TextAlign::Left);
    }
    if (mode.index() >= 2) {
        line(g, 192, 87, 212, 87, 2, 0x90d9de);
        caption(g, mode.index() == 3 ? "Noise" : "Key", 220, 87, 12.4, 0x9fdde0, TextAlign::Left);
    }
    if (over(60, 107, 696, 304) || grab >= 21) {
        const int i = clamp(roundToInt(x - 68), 0, 680);
        digits(g, format("%.1f Hz", frequencyAt(x)), 395, 87, 12.8, 0xf9d3ad, TextAlign::Right);
        if (page.age > 0.0) {
            digits(g, format("%.1f dBFS", lines.in[i]), 520, 87, 12.8, 0xfdf6ee, TextAlign::Right);
            digits(g, format("−%.2f dB", lines.cut[i]), 642, 87, 12.8, 0xffac78, TextAlign::Right);
        }
    } else if (mode.index() == 1) {
        digits(g, format("%.0f%%  aperiodic", 100.0 * page.random), 324, 87, 12.3, 0xa0dce1,
               TextAlign::Left);
    } else if (mode.index() == 2 && !page.key)
        caption(g, "Route a key to start", 645, 87, 12.1, 0xf2c0ac, TextAlign::Right);
    else if (page.step > 0.0)
        digits(g, format("%.1f Hz / bin", page.step), 644, 87, 12.2, 0xd7c6cd, TextAlign::Right);
    darkButton(g, 669, 73, 92, 29, frozen ? "Frozen" : "Freeze", frozen);
}
void footer(Canvas& g) const {
    const char* text =
        over(60, 327, 696, 85) ? "Drag to paint   /   Shift locks height   /   Ctrl erases   /   "
                                 "Alt isolates a band   /   Wheel adjusts one point   /   Z undoes"
        : over(60, 107, 696, 190) ? "Drag on the spectrum to isolate a range. Scroll to change "
                                    "Depth. R restores the full range. D plays the difference."
        : over(571, 551, 308, 40) ? "Longer windows resolve lower notes. Changing Window asks the "
                                    "host to restart processing."
        : over(800, 302, 232, 68) && mode.index() == 3
            ? "Play the noise alone, then print it. P freezes the picture. Adjust Floor if the "
              "noise changes level."
        : under() ? "Drag up or right. Shift for fine changes. Click to type, Tab to move between "
                    "values. Double-click to reset."
        : mode.index() == 0 ? "Cut protruding tones. Protect lets attacks through. Drag across the "
                              "spectrum to set a range, or paint the weights."
        : mode.index() == 1 ? "Drag the blue Edge to aim at sibilants. Lower Excess for softer "
                              "consonants. Listen to Removed as you adjust."
        : mode.index() == 2 ? "Insert on the backing track. Send the lead to the sidechain. The "
                              "lead’s frequencies make space in the backing."
                            : "Play the background alone for a few seconds and click Print noise. "
                              "Lower Floor if you hear the music in Removed.";
    g.fillStyle(0x51474a);
    g.font(12.6);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.fillText(text, 20, 615);
    digits(g, "P  Freeze    D  Removed    X  Dry", 1040, 615, 11.7, 0x723c33, TextAlign::Right);
}
void draw(Canvas& g) {
    copyPage();
    lines.read(page);
    header(g);
    g.fillStyle(0x2b252e);
    g.fillRoundRect(18, 64, 756, 388, 8);
    legend(g);
    spectrum(g);
    contourBars(g);
    controls(g);
    footer(g);
}
