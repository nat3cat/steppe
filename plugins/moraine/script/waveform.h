// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

double edge(int i) const {
    if (i < 0) return 0.0;
    if (i == 0) return inFrame();
    if (i == 1) return outFrame();
    if (i == 2 || i == 3) {
        const int l =
            clamp(roundToInt(source.frames() * loopIn), inFrame(), max(inFrame(), outFrame() - 2));
        return i == 2 ? l
                      : clamp(roundToInt(source.frames() * loopOut), min(outFrame(), l + 2),
                              outFrame());
    }
    if (i == 4) return lerp(inFrame(), outFrame() - 1.0, scan);
    return boundary(i - 4);
}
void timeGrid(Canvas& g) const {
    const double length = (zoom.b - zoom.a) / sampleRate();
    const double span = pow(10.0, floor(log10(max(1.e-9, length * .105))));
    const double targetStep = length * .105 / span;
    const double tick = span * (targetStep < 1.5   ? 1.0
                                : targetStep < 3.5 ? 2.0
                                : targetStep < 7.5 ? 5.0
                                                   : 10.0);
    const bool samples = sampleView();
    const double stride = samples ? max(1.0, ceil((zoom.b - zoom.a) / 10.0)) : tick * sampleRate();
    const double start = ceil(zoom.a / stride) * stride;
    for (int i = 0; i < 24; ++i) {
        const double t = start + i * stride;
        if (t > zoom.b + .001) break;
        const double x = zoom.x(t);
        line(g, x, 86, x, 267, 1, 0x1b303a);
        line(g, x, 80, x, 86, 1, slate);
        const double seconds = t / sampleRate();
        if (x <= east - 55)
            digits(g,
                   samples       ? format("%d", roundToInt(t))
                   : tick > 1.0  ? format("%.1f s", seconds)
                   : tick > .009 ? format("%.2f s", seconds)
                                 : format("%.2f ms", seconds * 1000),
                   x + 4, 72, 10.5, hint, TextAlign::Left);
    }
}
void waveform(Canvas& g, int channel, double y, double size, double normal, int color,
              bool overview) const {
    const double first = overview ? 0.0 : zoom.a;
    const double last = overview ? source.frames() * 1.0 : zoom.b;
    const int bins = 1060;
    const double stride = (last - first) / bins;
    line(g, west, y, east, y, 1, 0x32505d);
    if (stride < 1.1) {
        // A steep oscillation can paint the whole panel at one sample per pixel.
        g.setStroke(blend(color, well, .34 * clamp(stride - .16, 0.0, 1.0)), 1.6);
        g.beginPath();
        const int a = max(0, floorToInt(first)), b = min(source.frames() - 1, ceilToInt(last));
        for (int i = a; i <= b; ++i) {
            const double x = west + (i - first) / stride,
                         v = y - size * normal * source.sample(channel, i);
            if (i == a)
                g.moveTo(x, v);
            else
                g.lineTo(x, v);
        }
        g.stroke();
        if (stride < .16) {
            g.fillStyle(color);
            for (int i = a; i <= b; ++i)
                g.fillCircle(west + (i - first) / stride,
                             y - size * normal * source.sample(channel, i), 2.5);
        }
        return;
    }
    // Peak outlines reveal transients. A separate energy trace inside
    // them shows where a sustained sound is actually loud.
    Array<double, 1060> outer, inner;
    double coverage = 0.0;
    for (int i = 0; i < bins; ++i) {
        const int a = floorToInt(first + i * stride), b = ceilToInt(first + (i + 1) * stride);
        double value = source.peak(channel, a, b);
        if (overview && source.channels() > 1) value = max(value, source.peak(1, a, b));
        outer[i] = size * normal * value;
        if (!overview) {
            inner[i] = min(outer[i], size * normal * source.rms(channel, a, b) * 1.37);
            coverage += inner[i];
        }
    }
    // Let quiet detail glow. A sustained note covers substantially more of the screen.
    const double shade = .14 + .24 * coverage / (bins * size);
    for (int pass = 0; pass < (overview ? 1 : 2); ++pass) {
        g.beginPath();
        g.moveTo(west, y);
        for (int i = 0; i < bins; ++i)
            g.lineTo(west + i + .5, y - max(.5, pass == 0 ? outer[i] : inner[i]));
        for (int i = bins - 1; i >= 0; --i)
            g.lineTo(west + i + .5, y + max(.5, pass == 0 ? outer[i] : inner[i]));
        g.closePath();
        if (overview)
            g.fillStyle(slate);
        else if (pass == 0)
            g.fillStyle(channel == 0 ? 0x275d5e : 0x2c516b);
        else
            g.linearGradient(0, y - size, 0, y + size, blend(color, well, shade),
                             blend(channel == 0 ? 0x40baab : 0x6594cf, well, shade));
        g.fill();
    }
}

void edgeFlag(Canvas& g, int id, int color, bool bottom, bool right, const char* title) const {
    const double x = zoom.x(edge(id));
    if (x < west - 1.0 || x > east + 1.0) return;
    const double dx = (right && x > west + 35) || x > east - 35 ? -1.0 : 1.0;
    const double y = bottom ? 256.0 : 86.0;
    line(g, x, 86, x, 274, (target == id || flag == id) ? 2.4 : 1.4, color);
    g.fillStyle(color);
    g.fillRect(dx < 0 ? x - 32 : x, y, 32, 18);
    caption(g, title, x + dx * 16, y + 9, 10, well, TextAlign::Center);
}
void displayCuts(Canvas& g) const {
    for (int i = 0; i < parts.index(); ++i) {
        const double x = zoom.x(boundary(i)), next = zoom.x(boundary(i + 1));
        if (next < west || x > east) continue;
        const bool on = selected == i;
        if (on || i % 2 == 1) {
            g.save();
            g.globalAlpha(on ? .14 : .045);
            g.fillStyle(on ? violet : ice);
            g.fillRect(x, 86, next - x, 188);
            g.restore();
        }
        if (x >= west - 1 && i > 0)
            line(g, x, 86, x, 274, flag == 4 + i || target == 4 + i ? 2.4 : 1.1, violet);
        if (next - x >= 18 && x >= west - 2) {
            const double w = min(38.0, next - x - 1.0);
            g.fillStyle(on ? violet : mark);
            g.fillRect(x, 254, w, 20);
            digits(g, format("%02d", i + 1), x + w * .5, 264, 11, on ? ink : ice,
                   TextAlign::Center);
        }
    }
}
void overview(Canvas& g, double normal) const {
    g.fillStyle(well);
    g.fillRect(west, 282, spanX, 25);
    waveform(g, 0, 294, 11, normal, slate, true);
    const double x = zoom.bar(zoom.a), y = zoom.bar(zoom.b);
    g.save();
    g.globalAlpha(.18);
    g.fillStyle(blue);
    g.fillRect(x, 282, max(1.0, y - x), 25);
    g.restore();
    g.setStroke(blue, 1);
    g.strokeRect(x, 282, max(1.0, y - x), 25);
    for (int i = 0; i < kVoices; ++i)
        if (weight[i] > 0.0) line(g, zoom.bar(cursor[i]), 282, zoom.bar(cursor[i]), 307, 1.75, ice);
}

void wave(Canvas& g) const {
    g.fillStyle(well);
    g.fillRect(0, 60, 1104, 250);
    if (!source.loaded()) {
        caption(g, "Choose or drop a sound in the file strip above", 552, 165, 17, ice,
                TextAlign::Center);
        digits(g, "WAV   /   AIFF   /   FLAC", 552, 193, 12, mint, TextAlign::Center);
        return;
    }
    const double normal = 1.0 / max(.001, max(source.peak(0, 0, source.frames()),
                                              source.peak(1, 0, source.frames())));
    timeGrid(g);
    g.save();
    g.clip(west - 1, 85, spanX + 2, 190);
    if (map.index() == 0 && looping()) {
        const double a = zoom.x(edge(2)), b = zoom.x(edge(3));
        g.save();
        g.globalAlpha(.075);
        g.fillStyle(gold);
        g.fillRect(a, 86, b - a, 188);
        g.restore();
        line(g, a, 273, b, 273, 2, gold);
    }
    if (source.channels() < 2)
        waveform(g, 0, 180, 84, normal, mint, false);
    else {
        waveform(g, 0, 132, 42, normal, mint, false);
        waveform(g, 1, 225, 42, normal, blue, false);
    }
    const double a = zoom.x(edge(0)), b = zoom.x(edge(1));
    g.save();
    g.globalAlpha(.74);
    g.fillStyle(well);
    if (a > west) g.fillRect(west, 86, a - west, 188);
    if (b < east) g.fillRect(b, 86, east - b, 188);
    g.restore();
    if (map.index() == 1) displayCuts(g);
    for (int i = 0; i < kVoices * kHeads; ++i) {
        if (light[i] < .001) continue;
        const double x = zoom.x(grains[i]), y = 177 + 23 * sin(i * 1.74),
                     r = 3.0 + 7.0 * sqrt(light[i]);
        g.save();
        g.globalAlpha(.55 * light[i]);
        g.fillStyle(violet);
        g.fillCircle(x, y, r + 3.0);
        g.restore();
        g.fillStyle(ice);
        g.fillCircle(x, y, r * .45);
    }
    for (int i = 0; i < kVoices; ++i) {
        if (weight[i] <= 0.0) continue;
        const double x = zoom.x(cursor[i]);
        line(g, x, 86, x, 274, 1.3, ice);
        triangle(g, x - 5, 86, x + 5, 86, x, 94, ice);
    }
    if (mouse >= west && mouse <= east && heightAt >= 86 && heightAt <= 275 && !guide)
        line(g, mouse, 86, mouse, 274, 1, hint);
    if (holding() && map.index() == 0) {
        const double x = zoom.x(edge(4));
        line(g, x, 86, x, 274, 2, violet);
        triangle(g, x - 8, 179, x + 8, 179, x, 168, violet);
        triangle(g, x - 8, 179, x + 8, 179, x, 190, violet);
    }
    edgeFlag(g, 0, mint, false, false, "IN");
    edgeFlag(g, 1, mint, false, true, "OUT");
    if (looping() && map.index() == 0) {
        edgeFlag(g, 2, gold, true, false, "A");
        edgeFlag(g, 3, gold, true, true, "B");
    }
    g.restore();
    if (source.channels() > 1) {
        digits(g, "L", 11, 132, 10, mint, TextAlign::Center);
        digits(g, "R", 11, 225, 10, blue, TextAlign::Center);
    }
    overview(g, normal);
}
