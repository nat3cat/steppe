// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void scope(Canvas& g) const {
    g.save();
    g.translate(164, 231);
    g.fillStyle(0x101827);
    g.fillCircle(0, 0, 108);
    g.setStroke(0x2a384c, 1);
    for (int j = 1; j <= 4; ++j) g.strokeCircle(0, 0, j * 27.0);
    for (int i = 0; i < 48; ++i) {
        const double angle = i * twoPi / 48;
        const double u = cos(angle), v = sin(angle);
        const bool main = i % 6 == 0;
        line(g, main ? 0.0 : u * 103, main ? 0.0 : v * 103, u * 108, v * 108, 1,
             main ? 0x394762 : 0x34405a);
    }
    caption(g, "M", 0, -119, 11, 0xcce7a0, TextAlign::Center);
    caption(g, "S", 123, 0, 11, 0xffb09b, TextAlign::Center);
    caption(g, "S", -123, 0, 11, 0xffb09b, TextAlign::Center);
    caption(g, "L", -87, -88, 11, 0xdce3f0, TextAlign::Center);
    caption(g, "R", 87, -88, 11, 0xdce3f0, TextAlign::Center);
    const int stage = fullStage(rate.get());
    const int pointer = idiv(clockA.get(), roundToInt(exp2(stage)));
    double peak2 = 1e-10;
    for (int i = 0; i < 4096; ++i) {
        const double l = samples[i], r = samples[4096 + i];
        peak2 = max(peak2, l * l + r * r);
    }
    const double scale = 106.0 / sqrt(2.0 * peak2);
    if (peak2 > 1e-10) {
        double u = 0.0, v = 0.0;
        for (int i = 0; i < 4096; ++i) {
            const int at = (pointer + i) & 4095;
            const double l = samples[at], r = samples[4096 + at];
            const double xx = (r - l) * scale, yy = -(r + l) * scale;
            if (i > 0) {
                const bool bad = l * r < 0.0;
                g.globalAlpha(.08 + .53 * (i / 4096.0) * (i / 4096.0));
                line(g, u, v, xx, yy, i < 3980 ? .9 : 1.25,
                     bad        ? 0xff9479
                     : i < 3980 ? 0x85cbc4
                                : 0xe9ffb2);
            }
            u = xx;
            v = yy;
        }
    }
    g.restore();
    digits(g, "MIX", 164, 361, 11.1, 0x9fb4ca, TextAlign::Center);
}
void imageCurve(Canvas& g, const Panorama& p, bool balance, int color) const {
    if (!p.valid) return;
    bool drawing = false;
    g.setStroke(color, 1.7);
    g.beginPath();
    for (int j = 0; j < kColumns; ++j) {
        if (p.db[j] < -90.0) {
            drawing = false;
            continue;
        }
        const double u = xAt(plane.fft.hz(j), 351, 758);
        const double v = balance ? 300 - 50 * p.leaning(j) : 178 - 45 * p.correlation(j);
        if (!drawing)
            g.moveTo(u, v);
        else
            g.lineTo(u, v);
        drawing = true;
    }
    g.stroke();
}
void stereoField(Canvas& g) const {
    scope(g);
    if (!inspecting())
        caption(g, "Mix scope and stereo by frequency", 565, 86, 11.6, 0x91a8be, TextAlign::Right);
    for (int chart = 0; chart < 2; ++chart) {
        const double center = chart ? 300 : 178;
        const double half = chart ? 50 : 45;
        const double top = center - half;
        const double bottom = center + half;
        caption(g, chart ? "BALANCE" : "CORRELATION", 351, top - 11, 10.6, 0xbccbdc,
                TextAlign::Left);
        for (int j = -1; j <= 1; ++j) {
            const double v = center - j * half;
            const char* label = chart   ? (j ? j > 0 ? "R" : "L" : "C")
                                : j > 0 ? "+1"
                                : j < 0 ? "−1"
                                        : "0";
            digits(g, label, 339, v, 11.2, 0xa2b4c8, TextAlign::Right);
            line(g, 351, v, 758, v, 1, j == 0 ? 0x374562 : 0x252e41);
        }
        hzGrid(g, 351, top, bottom, chart == 1);
        g.save();
        g.clip(351, top - 2, 407, half * 2 + 4);
        if (haveB) imageCurve(g, imageB, chart == 1, 0xb4a4f5);
        imageCurve(g, imageA, chart == 1, 0xf2fafb);
        if (inspecting()) {
            const double f = focusHz();
            const int k = columnAt(f);
            const double v =
                chart ? 300 - 50 * imageA.leaning(k) : 178 - 45 * imageA.correlation(k);
            pointerLine(g, 351, top, bottom, f);
            if (imageA.valid && imageA.db[k] > -90.0) {
                g.fillStyle(0xd5f59b);
                g.fillCircle(xAt(f, 351, 758), v, 3.3);
            }
        }
        g.restore();
    }
    coordinates(g);
    ribbon(g, false);
}
