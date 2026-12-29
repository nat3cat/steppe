// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

double amplitude(const AudioFile& sound, int a, int b) const {
    const double l = sound.peak(0, a, b);
    return sound.channels() > 1 ? max(l, sound.peak(1, a, b)) : l;
}
void miniature(Canvas& g, int i, int fg) const {
    const AudioFile& sound = fileAt(i);
    const double x = padX(i) + 10, y = padY(i) + 42;
    const int n = sound.frames();
    if (n <= 0) {
        caption(g, "Drop a sound", x + 60, y, 11, fg, TextAlign::Center);
        return;
    }
    const double scale = 1.0 / max(.01, amplitude(sound, 0, n));
    const int first = zones[i].first(n), past = zones[i].past(n);
    g.save();
    g.fillStyle(fg);
    for (int j = 0; j < 60; ++j) {
        const int a = floorToInt(j * (n / 60.0));
        const int b = ceilToInt((j + 1) * (n / 60.0));
        const double v = 12.6 * sqrt(amplitude(sound, a, b) * scale);
        g.globalAlpha(b > first && a < past ? .91 : .24);
        g.fillRect(x + 2 * j, y - v, 1.31, 1 + 2 * v);
    }
    g.restore();
}
void pads(Canvas& g) const {
    card(g, 15, 68, 599, 440, 7, face);
    for (int i = 0; i < kZones; ++i) {
        const double x = padX(i), y = padY(i);
        const Zone& z = zones[i];
        const bool selected = i == current || linked[i];
        const bool muted = z.monitor.index() == 0;
        const bool over = desk.padAt(mx, my) == i;
        const bool firing = pulse[i] > .008;
        const int light = muted ? 0xb9b6ab : colour(i);
        const int under = blend(floorColor, light, muted ? .12 : .35);
        const double amount = (over ? .04 : 0.) + (selected ? .06 : 0.) + min(.18, pulse[i] * .22);
        const int top = blend(floorColor, light, (muted ? .08 : .16) + amount);
        card(g, x, y, 140, 72, 6, under);
        g.linearGradient(x, y, x, y + 68, top, blend(top, keyGap, .44));
        g.fillRoundRect(x, y, 140, 68, 6);
        if (selected) rim(g, x - 1.5, y - 1.5, 143, 75, 7, light, 1.85);
        if (i == current) rim(g, x + 2, y + 2, 136, 64, 5, paper, 1.0);
        digits(g, format("%02d", i + 1), x + 9, y + 15, 10.5, light, TextAlign::Left);
        caption(g, z.role.text(), x + 32, y + 15, 13, muted ? light : paper, TextAlign::Left);
        g.monoFont(11.5);
        g.align(TextAlign::Right, TextBaseline::Middle);
        g.fillStyle(light);
        if (muted)
            g.fillText("M", x + 129, y + 15);
        else if (z.monitor.index() == 2)
            g.fillText("S", x + 129, y + 15);
        else
            fillNote(g, clamp(z.root.index(), z.keyLow(), z.keyHigh()), x + 130, y + 15);
        line(g, x + 10, y + 25, x + 130, y + 25, 1, under);
        miniature(g, i, light);
        const int n = fileAt(i).frames();
        const double marker = playhead[i];
        if (n > 0 && marker >= .0) {
            const double u = x + 10 + 120 * marker / n;
            line(g, u, y + 27, u, y + 58, 1.5, paper);
        }
        if (firing) card(g, x + 10, y + 60, 120 * min(1., sqrt(pulse[i])), 2.9, 1.4, light);
    }
}
void window(Canvas& g) const {
    const AudioFile& sound = fileAt(current);
    const Zone& z = zones[current];
    const int n = sound.frames();
    card(g, sampleX, sampleY, sampleW, sampleH, 5, floorColor);
    if (!sound.loaded()) {
        caption(g, "Choose a recording in this pad's file slot", sampleX + sampleW * .5,
                sampleY + 48, 13, letter, TextAlign::Center);
        return;
    }
    const double x1 = fx(20), x2 = fx(21);
    const bool loop = z.mode.index() >= 2;
    const double y0 = sampleY, y1 = sampleY + sampleH;
    card(g, x1, y0 + 1, x2 - x1, sampleH - 2, 2, 0x32332e);
    if (loop) card(g, fx(22), y0 + 1, fx(23) - fx(22), sampleH - 2, 0, 0x4b4230);
    for (int i = 1; i < 16; ++i) {
        const double x = sampleX + i * sampleW / 16.0;
        line(g, x, y0 + 4, x, y1 - 4, 1, i % 4 == 0 ? 0x58594e : 0x414239);
    }
    const double scale = 1. / max(.001, amplitude(sound, 0, n));
    const int nc = min(2, sound.channels());
    for (int c = 0; c < nc; ++c) {
        const double y = y0 + sampleH * (.5 + (nc == 1 ? 0.0 : c == 0 ? -.188 : .188));
        const double height = 32.0 / nc;
        for (int j = 1; j < 501; ++j) {
            const double x = sampleX + j;
            const int a = floorToInt(j * (n / sampleW)), b = ceilToInt((j + 1.0) * n / sampleW);
            const double v = height * sound.peak(c, a, b) * scale;
            const int tip = x >= x1 && x < x2 ? colour(current) : 0x827f74;
            g.fillStyle(blend(tip, floorColor, .36 * v / height));
            g.fillRect(x, y - v, 1, 1 + 2 * v);
            if (v > 1) {
                g.fillStyle(tip);
                g.fillRect(x, y - v, 1, 1);
                g.fillRect(x, y + v, 1, 1);
            }
        }
    }
    for (int i = 20; i <= (loop ? 23 : 21); ++i) {
        const bool first = i % 2 == 0;
        const double x = fx(i), y = i <= 21 ? y0 : y1 - 15;
        const int color = target == i || edge == i || edgeAt(mx, my) == i ? paper
                          : i >= 22                                       ? corn
                                                                          : colour(current);
        const double w = i >= 22 ? 17 : 27;
        const double u = clamp(first ? x : x - w, sampleX, sampleX + sampleW - w);
        card(g, u, y, w, 15, 2, color);
        caption(g,
                i == 20   ? "IN"
                : i == 21 ? "OUT"
                : i == 22 ? "A"
                          : "B",
                u + w * .5, y + 7.5, 9.5, ink, TextAlign::Center);
        line(g, x, y0, x, y1, 1.25, color);
    }
    if (playhead[current] >= 0.0) {
        const double x = sampleX + sampleW * playhead[current] / n;
        line(g, x, y0, x, y1, 1.5, paper);
    }
    digits(g, format("%.4f s", (z.past(n) - z.first(n)) / sampleRate()), sampleX + sampleW * .5,
           y0 + 9, 10.75, paper, TextAlign::Center);
}
