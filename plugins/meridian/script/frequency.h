// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

double spectY(double f, double db) const {
    const double axis = 24.0 * (span.index() + 2);
    return 116.0 + (6.0 - db - tilt.index() * 1.5 * log2(f / 1000.0)) * 239.0 / axis;
}
void hzGrid(Canvas& g, double left, double top, double bottom, bool labels) const {
    const Array<int, 20> marks = {20,   30,   50,   70,   100,  150,  200,   300,   500,   700,
                                  1000, 1500, 2000, 3000, 5000, 7000, 10000, 12000, 15000, 20000};
    for (int i = 0; i < 20; ++i) {
        const int f = marks[i];
        if (f > highHz()) break;
        const double u = xAt(f, left, 758.0);
        const bool primary = i == 0 || i == 4 || i == 6 || i == 10 || i == 12 || i == 16 || i == 19;
        const bool half = i == 2 || i == 8 || i == 14;
        if (!primary && !half && left > 100) continue;
        line(g, u, top, u, bottom, 1, primary ? 0x293347 : 0x1c2537);
        if (labels && (primary || (half && left < 100)))
            digits(g, f >= 1000 ? format("%dk", idiv(f, 1000)) : format("%d", f), u, bottom + 15,
                   10.8, 0xa5b6cd, TextAlign::Center);
    }
}
void frequencyCurve(Canvas& g, const Panorama& p, double add, int color, double width) const {
    if (!p.valid) return;
    g.setStroke(color, width);
    g.beginPath();
    for (int i = 0; i < kColumns; ++i) {
        const double f = plane.fft.hz(i);
        const double u = xAt(f, 69, 758);
        const double v = clamp(spectY(f, p.db[i] + add), 100.0, 380.0);
        if (!i)
            g.moveTo(u, v);
        else
            g.lineTo(u, v);
    }
    g.stroke();
}
bool inspecting() const { return locked || onChart(); }
double focusHz() const { return locked ? anchor : atCursor(); }
void pointerLine(Canvas& g, double left, double t, double bottom, double f) const {
    const double u = xAt(f, left, 758);
    line(g, u, t, u, bottom, 1, locked ? 0xd6ef91 : 0x99a5bf);
}
void coordinates(Canvas& g) const {
    if (!inspecting()) return;
    const double f = focusHz();
    const int j = columnAt(f);
    const double db = dbAt(mix, f);
    const int key = roundToInt(69.0 + 12.0 * log2(f / 440.0));
    digits(g, format("%.1f Hz", f), 385, 86, 12.6, 0xeaf0f6, TextAlign::Right);
    g.fillStyle(0xd4ed96);
    g.monoFont(13);
    g.align(TextAlign::Center, TextBaseline::Middle);
    fillNote(g, key, 411, 86);
    if (db > -120) {
        if (screen.index() == 0) {
            digits(g, format("%.1f", db), 496, 86, 13.1, 0xfcfcfc, TextAlign::Right);
            const double ref = dbAt(live, f);
            if (haveB && ref > -120.0)
                digits(g, format("%.1f", ref), 562, 86, 13, 0xcbbfff, TextAlign::Right);
        } else {
            digits(g, format("%+.2f", imageA.correlation(j)), 493, 86, 12.5, 0xe2edf8,
                   TextAlign::Right);
            digits(g, format("%.1f", mix.mono(j)), 562, 86, 12.5, 0xffc28d, TextAlign::Right);
        }
    }
}
void ribbon(Canvas& g, bool compare) const {
    g.save();
    g.clip(69, 388, 689, 56);
    g.fillStyle(0x141c2d);
    g.fillRect(69, 388, 689, 56);
    const double centre = compare ? 416.0 : 388.0;
    line(g, 69, 416, 758, 416, 1, 0x303952);
    for (int i = 0; i < 344; ++i) {
        const double u = 70 + 2 * i;
        const double f = fAt(u, 69.0, 758.0);
        const double main = dbAt(mix, f);
        if (main < -100.0) continue;
        const double ref = dbAt(live, f);
        if (compare && ref < -100.0) continue;
        const double delta = compare ? main - ref - matchDb : mix.mono(columnAt(f));
        const double end = clamp(centre - delta * (compare ? 2.25 : 4.5), 388.0, 444.0);
        const int c = compare        ? (delta > 0 ? 0xcaed94 : 0xb39cf3)
                      : delta < -6.0 ? 0xff987c
                                     : 0x7dadd3;
        if (abs(end - centre) > .08) line(g, u, centre, u, end, 1.65, c);
    }
    if (inspecting()) pointerLine(g, 69, 388, 444, focusHz());
    g.restore();
    if (screen.index() == 1) {
        const Array<int, 7> labels = {20, 100, 200, 1000, 2000, 10000, 20000};
        for (int j = 0; j < 7; ++j) {
            const int f = labels[j];
            if (f < highHz())
                digits(g, f < 1000 ? format("%d", f) : format("%dk", idiv(f, 1000)),
                       xAt(f, 69, 758), 452, 10.0, 0x8595ae, TextAlign::Center);
        }
    }
    digits(g, compare ? "+12" : "0", 58, 394, 11, 0x95a7c0, TextAlign::Right);
    digits(g, "−12", 58, 439, 11, 0x95a7c0, TextAlign::Right);
    caption(g, compare ? "A−B" : "MONO", 58, 416, 10, 0xbdc8e1, TextAlign::Right);
}
void spectrum(Canvas& g) const {
    const int axis = 24 * (span.index() + 2);
    const int spacing = axis >= 96 ? 24 : 12;
    for (int d = 0; d < axis; d += spacing) {
        const double v = 116.0 + (6 + d) * 239.0 / axis;
        if (v > 355.0) break;
        line(g, 69, v, 758, v, 1, d ? 0x202a3e : 0x394459);
        digits(g, d ? format("−%d", d) : "0", 58, v, 11, 0x9faec6, TextAlign::Right);
    }
    hzGrid(g, 69, 116, 355, true);
    g.save();
    g.clip(69, 116, 689, 239);
    if (haveB) frequencyCurve(g, live, matchDb, 0xb7a3fa, 1.55);
    frequencyCurve(g, mix, 0.0, 0xf5fbff, 1.9);
    if (inspecting()) {
        const double f = focusHz(), u = xAt(f, 69, 758);
        pointerLine(g, 69, 116, 355, f);
        g.fillStyle(0xd7f096);
        g.fillCircle(u, spectY(f, dbAt(mix, f)), 4.1);
        if (haveB) {
            g.fillStyle(0xd2c8ff);
            g.fillCircle(u, spectY(f, dbAt(live, f) + matchDb), 3.6);
        }
    }
    g.restore();
    if (!inspecting() && haveB)
        caption(g, "Mix minus reference below", 561, 86, 11.4, 0x8d9fbc, TextAlign::Right);
    coordinates(g);
    ribbon(g, haveB);
}
