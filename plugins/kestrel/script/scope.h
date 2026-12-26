// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

double crestHeight(double sample, double gain) const {
    const double v = abs(sample) * gain;
    const double height = v <= 1.0 ? 46.0 * v : min(59.0, 46.0 + 18.0 * log10(v));
    return sample >= 0.0 ? height : -height;
}
void histories(Canvas& g) {
    if (!paused) capture();
    const int seconds = zoom;
    const double full = zoom * 512;
    const double scale = dbToGain(-limitDb.value());
    const double base = 241.0;
    const int amber = 0xffba66;
    const int ice = 0xb9f2dc;
    const bool probe = over(173, 111, 650, 190);
    g.fillStyle(0x111117);
    g.fillRoundRect(136, 76, 702, 246, 10);
    g.setStroke(0x3a3642, 1.0);
    g.strokeRoundRect(136, 76, 702, 246, 10);
    buttons(g, 148, 82, 122, 23, format("Reduction  %d dB", depth), false, amber);
    buttons(g, 681, 82, 68, 23, format("%d sec", seconds), false, amber);
    buttons(g, 754, 82, 73, 23, paused ? "Resume" : "Freeze", paused, amber);
    if (!probe) {
        line(g, 306, 94, 322, 94, 3, amber);
        caption(g, "Driven", 329, 94, 11.3, 0xd9ced0, TextAlign::Left);
        line(g, 398, 94, 414, 94, 3, ice);
        caption(g, "Limited", 421, 94, 11.3, 0xd9ced0, TextAlign::Left);
        digits(g, drag == 1 || drag == 2 ? control(drag).text() : "L / R", 620, 94, 12.5, 0xb8afc0,
               TextAlign::Right);
        line(g, 633, 90, 654, 90, 1.7, 0xffc674);
        line(g, 633, 98, 654, 98, 1.7, 0xe88b9b);
    }
    for (int i = 0; i <= 2; ++i) {
        const double y = 115.0 + i * 30.0;
        digits(g, format("%d", idiv(depth * i, 2)), 164, y, 10.9, 0xaca4b3, TextAlign::Right);
        line(g, 174, y, 822, y, 1, i == 0 ? 0x4a4652 : 0x302d37);
    }
    const int labels = seconds == 8 ? 8 : 4;
    for (int i = 0; i <= labels; ++i) {
        const double x = 822.0 - 648.0 * i / labels;
        line(g, x, 115, x, 298, 1.0, 0x2a2831);
        digits(g,
               i == 0        ? "now"
               : seconds < 4 ? format("-%.2fs", seconds * i * 1.0 / labels)
                             : format("-%ds", idiv(seconds * i, labels)),
               x, 309, 10.9, 0xa59bab, i == 0 ? TextAlign::Right : TextAlign::Center);
    }
    line(g, 174, base, 822, base, 1, 0x605561);
    digits(g, "0", 164, base, 11, 0xbfb1be, TextAlign::Right);
    digits(g, "+", 164, 195, 13, 0xbfb1be, TextAlign::Right);
    digits(g, "-", 164, 287, 13, 0xbfb1be, TextAlign::Right);
    for (int y = 0; y < 2; ++y) {
        const double row = base + (y == 0 ? -46.0 : 46.0);
        for (int j = 0; j < 648; j += 9) line(g, 174 + j, row, 179 + j, row, 1.1, 0x594743);
    }

    Array<double, 648> a, b;
    int usedCount = 0;
    View column;
    for (int i = 0; i < 648; ++i) {
        const int first = floorToInt(full * i / 648.0);
        if (first >= tape.count) break;
        const int last = min(tape.count, max(first + 1, floorToInt(full * (i + 1) / 648.0)));
        column.clear();
        for (int t = first; t < last; ++t) {
            const int j = tape.at(t);
            column.add(tape.positive[j], tape.negative[j], tape.inPos[j], tape.inNeg[j],
                       tape.grLeft[j], tape.grRight[j]);
        }
        a[i] = column.a;
        b[i] = column.b;
        ++usedCount;
        const double x = 821.5 - i;
        const double maxPre = crestHeight(column.driveUp, scale);
        const double minPre = crestHeight(column.driveDown, scale);
        if (maxPre > minPre) line(g, x, base - maxPre, x, base - minPre, 1.15, 0xd8834c);
        const double top = crestHeight(column.up, scale);
        const double bottom = crestHeight(column.down, scale);
        if (top <= bottom) continue;
        // Keep the two edges legible even when a dense master fills every column.
        if (top - bottom < 3.0) {
            line(g, x, base - top, x, base - bottom, 1.2, ice);
        } else {
            const int body = blend(0x60b7a6, 0x307d79, (top - bottom) / 92.0);
            line(g, x, base - top, x, base - bottom, 1.2, body);
            g.fillStyle(ice);
            g.fillRect(x - .5, base - top, 1.0, 1.3);
            g.fillRect(x - .5, base - bottom - 1.3, 1.0, 1.3);
        }
    }
    for (int channel = 1; channel >= 0; --channel) {
        if (usedCount < 2) break;
        g.setStroke(channel == 1 ? 0xe889a2 : 0xffc46e, channel == 1 ? 2.5 : 1.5);
        g.lineJoin(LineJoin::Round);
        g.beginPath();
        for (int i = 0; i < usedCount; ++i) {
            const double cut = channel == 1 ? b[i] : a[i];
            const double y = 115 + 60.0 * clamp(cut / depth, 0.0, 1.0);
            if (i == 0)
                g.moveTo(821.5, y);
            else
                g.lineTo(821.5 - i, y);
        }
        g.stroke();
    }
    if (probe) {
        const int p = clamp(floorToInt(822 - mx), 0, 647);
        line(g, 821.5 - p, 112, 821.5 - p, 298, 1, 0xffebcb);
        if (p < usedCount) {
            digits(g, format("%.3f s ago", seconds * p / 648.0), 286, 94, 12, 0xe5d4c6,
                   TextAlign::Left);
            digits(g, format("L  %.2f dB", a[p]), 445, 94, 12, amber, TextAlign::Left);
            digits(g, format("R  %.2f dB", b[p]), 570, 94, 12, 0xeaa0b0, TextAlign::Left);
        } else
            caption(g, "Drag for gain   /   Alt for ceiling", 290, 94, 11.5, 0xbcafbf,
                    TextAlign::Left);
    }
}
void readings(Canvas& g) const {
    const Array<double, 3> v = {max(aHold.get(), bHold.get()), outputPeak.get(), moment.get()};
    const Array<const char*, 3> labels = {"REDUCTION", "OUTPUT PEAK", "MOMENTARY"};
    const Array<const char*, 3> units = {"dB", detect.index() == 0 ? "dBFS" : "dBTP", "LUFS"};
    for (int i = 0; i < 3; ++i) {
        const double x = 136 + 236 * i;
        const int ink = i == 0                 ? 0xffc169
                        : i == 1 && v[i] > 0.0 ? 0xff8281
                        : i == 1               ? 0xb4edd3
                                               : 0xe6d9eb;
        g.fillStyle(0x282631);
        g.fillRoundRect(x, 330, 230, 77, 8);
        caption(g, labels[i], x + 15, 347, 10.8, 0xb3a8b5, TextAlign::Left);
        const bool empty = available.get() == 0;
        const char* value = empty || v[i] <= -100.0 ? "--" : format("%.2f", v[i]);
        digits(g, value, x + 157, 382, 29.4, ink, TextAlign::Right);
        digits(g, units[i], x + 169, 385, 13.2, ink, TextAlign::Left);
        const double amount = empty ? 0.0 : i == 0 ? v[i] / depth : (v[i] + 48.0) / 48.0;
        g.fillStyle(0x45404d);
        g.fillRoundRect(x + 138, 345, 78, 4, 2);
        g.fillStyle(ink);
        if (amount > .01) g.fillRoundRect(x + 138, 345, 78 * min(1.0, amount), 4, 2);
    }
}
