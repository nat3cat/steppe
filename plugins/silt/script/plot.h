// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// A triangular pressure cycle at the material, independent of source
// spectrum. Draw the third excursion so reversing loads can leave a loop.
void study(Canvas& g, double full) const {
    Material material;
    const double d = dbToGain(drive.value());
    material.tune(knee.value(), bias.value(), drag.value(), time.value(), sag.value(),
                  60.0 * 512.0);
    const double limit = 1.0 - hottest.get();
    const double restore =
        material.recover(d, recover.value()) * dbToGain(trim.value()) / (12.0 * d);
    Array<double, 12> anchor;
    anchor.fill(0.0);
    for (int half = 0; half < 6; ++half) {
        const bool up = half % 2 == 0;
        if (half >= 4) {
            g.setStroke(up ? 0xff9466 : 0xd3a3d7, up ? 2.5 : 1.9);
            g.beginPath();
        }
        for (int i = 0; i <= 256; ++i) {
            const double u = (up ? 1.0 : -1.0) * (i / 128.0 - 1.0);
            const double level = d * full * u;
            double sum = 0.0;
            for (int j = 0; j < 12; ++j) {
                const double force = material.scale[j] * limit;
                const double depth = force * material.grip;
                const double reaction = clamp(level - anchor[j], -force * (1.0 + material.symmetry),
                                              force * (1.0 - material.symmetry));
                if (i < 256) anchor[j] = material.hold * clamp(level - reaction, -depth, depth);
                sum += reaction;
            }
            if (half >= 4) {
                const double px = 252.0 + 191.0 * u;
                const double py = 252.0 - 130.0 * restore * sum / full;
                if (!i)
                    g.moveTo(px, py);
                else
                    g.lineTo(px, py);
            }
        }
        if (half >= 4) g.stroke();
    }
}
void plot(Canvas& g) const {
    const double full = dbToGain(-6.0 * span);
    g.linearGradient(21, 64, 470, 526, 0x211d22, 0x181719);
    g.fillRoundRect(19, 64, 449, 457, 7);
    g.setStroke(0x56413e, 1.);
    g.strokeRoundRect(19, 64, 449, 457, 7);
    g.save();
    g.clip(61, 122, 382, 260);
    for (int i = -16; i <= 16; ++i) {
        const double px = 252.0 + 191.0 * i / 16.0;
        const double py = 252.0 + 130.0 * i / 16.0;
        if (i % 4 == 0) {
            line(g, px, 122, px, 382, i ? 1 : 1.4, i ? 0x42343a : 0x70534a);
            line(g, 61, py, 443, py, i ? 1 : 1.4, i ? 0x42343a : 0x70534a);
        } else {
            g.fillStyle(0x574541);
            for (int j = -15; j <= 15; ++j)
                if (j % 4) g.fillCircle(px, 252.0 + 130.0 * j / 16.0, .71);
        }
    }
    for (int i = 0; i < 52; ++i) {
        const double px = 61 + 382.0 * i / 52;
        const double py = 382 - 260.0 * i / 52;
        line(g, px, py, px + 3.5, py - 2.4, 1.1, 0x957565);
    }
    for (int i = 0; i < history; ++i) {
        const int j = (last - 1 - i) & 2047;
        const double u = before[j], v = after[j];
        if (abs(u) + abs(v) < .0001) continue;
        const double a = 252.0 + 191.0 * u / full;
        const double b = 252.0 - 130.0 * v / full;
        if (a < 59 || a > 445 || b < 120 || b > 384) continue;
        g.fillStyle(i < 150 ? 0x8ce3cf : 0x53c1ac);
        g.globalAlpha(.14 + .65 * (1.0 - i / 2048.0) * (1.0 - i / 2048.0));
        g.fillCircle(a, b, i < 150 ? 1.55 : 1.1);
    }
    g.globalAlpha(1.0);
    study(g, full);
    g.restore();
    g.setStroke(0x6b534a, 1);
    g.strokeRect(61, 122, 382, 260);
    for (int i = -2; i <= 2; ++i) {
        const char* label = i == 0 ? "0" : format("%.2f", i * .5 * full);
        digits(g, label, 252 + 95.5 * i, 399, 11.3, 0xd7b59e, TextAlign::Center);
        digits(g, label, 56, 252 - 65.0 * i, 10.6, 0xd7b59e, TextAlign::Right);
    }
    caption(g, "60 Hz", 37, 91, 13, 0xf6d7b6, TextAlign::Left);
    line(g, 90, 91, 107, 91, 2.8, 0xff9466);
    caption(g, "Rise", 114, 91, 12.4, 0xff9466, TextAlign::Left);
    line(g, 153, 91, 170, 91, 2.4, 0xd3a3d7);
    caption(g, "Fall", 177, 91, 12.4, 0xd3a3d7, TextAlign::Left);
    g.fillStyle(0x8ce3cf);
    g.fillCircle(224, 91, 2.8);
    caption(g,
            target.index() == 0   ? "Left"
            : target.index() == 1 ? "Mid"
                                  : "Side",
            234, 91, 12.4, 0x8ce3cf, TextAlign::Left);
    g.fillStyle(over(294, 76, 80, 30) ? 0x5d4744 : 0x443533);
    g.fillRoundRect(294, 76, 80, 30, 4);
    digits(g, span ? format("−%d dB", 6 * span) : "0 dB", 334, 91, 12.7, 0xf4d4ba,
           TextAlign::Center);
    g.fillStyle(paused ? 0x8ce3cf : over(379, 76, 73, 30) ? 0x5d4744 : 0x443533);
    g.fillRoundRect(379, 76, 73, 30, 4);
    caption(g, paused ? "Run" : "Hold", 415, 91, 12.5, paused ? 0x152926 : 0xf4d4ba,
            TextAlign::Center);
    line(g, 36, 418, 451, 418, 1, 0x58433f);
    caption(g, "SPRING LOAD", 35, 442, 11.4, 0xe7c5a5, TextAlign::Left);
    digits(g, "01", 149, 428, 11.5, 0xc1a08a, TextAlign::Right);
    digits(g, "12", 449, 428, 11.5, 0xc1a08a, TextAlign::Right);
    caption(g, "HEAT", 35, 490, 11.4, 0xe7c5a5, TextAlign::Left);
    digits(g, format("%.0f%%", 100.0 * heatMeter.value()), 117, 490, 12.5, 0xedb385,
           TextAlign::Right);
    for (int j = 0; j < 12; ++j) {
        const double xn = 132 + j * 26.6;
        const double stress = slip[j];
        for (int t = 0; t < 6; ++t) {
            g.fillStyle(stress >= (t + 1.0) / 6.0
                            ? (t == 5 ? 0xf26a36 : blend(0x70cbb5, 0xf26a36, t / 6.0))
                            : 0x443631);
            g.fillRect(xn, 466 - t * 6, 23.2, 4.1);
        }
    }
    const double v = heatMeter.value();
    g.fillStyle(0x443631);
    g.fillRoundRect(132, 486, 316, 8, 4);
    g.linearGradient(132, 486, 448, 486, 0xd49b6c, 0xf45a21);
    g.fillRoundRect(132, 486, 316 * v, 8, min(4.0, 158 * v));
}
