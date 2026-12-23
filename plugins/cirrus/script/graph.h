// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

Plot plot;

void traceResponse(int active) {
    plot.active = 0;
    plot.highlight = -1;
    plot.split = false;
    plot.ms = false;
    for (int i = 0; i < kBands; ++i) {
        const auto& b = bands[i];
        if (!b.enabled.on() || b.bypass.on()) continue;
        const int type = b.shape.index(), where = b.channel.index();
        if (where != kStereo) plot.split = true;
        if (where == kMid || where == kSide) plot.ms = true;
        const int j = plot.active;
        plot.positions[j] = where;
        const double db = clamp(b.gain * amount.value() + movement[i].value(), -36.0, 36.0);
        plot.filters[j].design(type, b.freq / sr(), b.q, db, b.slope.index());
        if (i == active) plot.highlight = j;
        ++plot.active;
    }
    if (active >= 0 && bands[active].channel.index() >= kLeft) plot.ms = false;
    plot.compute(loHz(), hiHz(), sr());
}

void gridLines(Canvas& g) const {
    g.linearGradient(0.0, 57.0, 0.0, 439.0, 0x111f2c, 0x0b141f);
    g.fillRect(0, 57, kWidth, 381);
    const double octaves = log2(hiHz() / loHz());
    double last = -200.0;
    for (int decade = 0; decade <= 3; ++decade) {
        const double base = 10.0 * pow(10.0, decade);
        for (int j = 10; j < 100; ++j) {
            if (imod(j, 10) && octaves > 3.5 && (imod(j, 5) || octaves > 7.0)) continue;
            const double f = 0.1 * base * j;
            const double x = xAt(f);
            if (x < kX - 0.1 || x > kX + kW) continue;
            const bool prominent =
                j == 10 || j == 20 || j == 50 || (octaves < 6.0 && imod(j, 10) == 0);
            const bool show = prominent || j == 30 || j == 70 || octaves < 3.5;
            line(g, x, kY, x, kY + kH, 0.85, prominent ? 0x263744 : 0x192b38);
            if (show && x - last > 38.0) {
                const char* text = f < 1000                         ? format("%.0f", f)
                                   : imod(roundToInt(f), 1000) == 0 ? format("%.0fk", f / 1000.0)
                                                                    : format("%.1fk", f / 1000.0);
                digits(g, text, x, 424, 11.5, prominent ? kSoft : kFaint, TextAlign::Center);
                last = x;
            }
        }
    }
    for (int j = -4; j <= 4; ++j) {
        const double db = j * span() / 4.0;
        const double y = yAt(db);
        line(g, kX, y, kX + kW, y, j == 0 ? 1.2 : 0.7, j == 0 ? 0x496071 : 0x22333f);
        digits(g,
               j == 0                    ? "0"
               : zoom == 0 && imod(j, 2) ? format("%+.1f", db)
               : zoom == 2 && imod(j, 2) ? format("%+.1f", db)
                                         : format("%+.0f", db),
               38.0, y, 11.5, j == 0 ? kInk : kSoft, TextAlign::Right);
    }
    for (int i = 0; i <= 6; ++i)
        digits(g, i == 0 ? "0" : format("%.0f", -15.0 * i), 1014.0, kY + kH * i / 6.0, 10.5, kFaint,
               TextAlign::Right);
}
double analyzerDb(int i) const { return spectrum.shown[i] + tilt * log2(spectrum.hz(i) / 1000.0); }
void drawSpectrum(Canvas& g) const {
    if (!spectrum.valid || source.index() == 3) return;
    g.setStroke(0xffffff, 1.5);
    g.lineJoin(LineJoin::Round);
    g.lineCap(LineCap::Round);
    g.beginPath();
    double x0 = 0.0, y0 = 0.0;
    for (int i = 0; i < kColumns; ++i) {
        const double x = xAt(spectrum.hz(i));
        const double db = analyzerDb(i);
        const double y = kY + kH * clamp(-db / 90.0, -0.1, 1.1);
        if (i == 0)
            g.moveTo(x, y);
        else
            g.quadraticCurveTo(x0, y0, 0.5 * (x0 + x), 0.5 * (y0 + y));
        x0 = x;
        y0 = y;
    }
    g.lineTo(x0, y0);
    g.stroke();
}
void responseLine(Canvas& g, const Array<double, 937>& data, int colour, double thickness) const {
    g.setStroke(colour, thickness);
    g.beginPath();
    for (int x = 0; x <= kCurve; ++x) {
        const double y = clamp(yAt(data[x]), kY - kH, kY + kH * 2);
        if (x == 0)
            g.moveTo(kX, y);
        else
            g.lineTo(kX + x, y);
    }
    g.stroke();
}
void drawNode(Canvas& g, int i, bool highlight) const {
    const auto& b = bands[i];
    const double x = pointX(i), y = pointY(i);
    if (x < kX - 1 || x > kX + kW + 1) return;
    const int color = b.bypass.on() ? kFaint : hue(i);
    const bool lit = highlight || chosen(i) || (hovering && hypot(mouseX - x, mouseY - y) < 16);
    const double radius = lit ? 11.0 : 8.5;
    if (b.dynamic.on() && hasGain(b.shape.index())) {
        const double end = endY(i);
        const bool handle = hovering && rangeAt(mouseX, mouseY) == i;
        line(g, x, y, x, end, 1.45, color);
        line(g, x - 5, end, x + 5, end, handle ? 4.0 : 2.2, handle ? kInk : color);
        const double motion = amount.value() > 0.0 ? movement[i] / amount.value() : 0.0;
        const double now = clamp(yAt(b.gain + motion), kY, kY + kH);
        g.fillStyle(color);
        g.fillCircle(x, now, 4.0);
    }
    if (lit) {
        g.globalAlpha(0.16);
        g.fillStyle(color);
        g.fillCircle(x, y, radius + 6);
        g.globalAlpha(1);
    }
    if (solo.index() == i + 1 || chosen(i)) {
        g.setStroke(solo.index() == i + 1 ? kInk : color, 1.25);
        g.strokeCircle(x, y, radius + 3.4);
    }
    g.fillStyle(kBlack);
    g.fillCircle(x, y, radius + 1.8);
    g.fillStyle(b.bypass.on() ? kPanel : color);
    g.fillCircle(x, y, radius);
    if (b.bypass.on()) {
        g.setStroke(kFaint, 1.0);
        g.strokeCircle(x, y, radius);
    }
    caption(g, format("%d", i + 1), x, y, lit ? 11.0 : 9.0, b.bypass.on() ? kSoft : kBlack,
            TextAlign::Center);
    if (b.channel.index() != kStereo) {
        const Array<const char*, 5> route = {"", "M", "S", "L", "R"};
        caption(g, route[b.channel.index()], x, y + (y > kY + 26 ? -23 : 23), 10.0, color,
                TextAlign::Center);
    }
}

void drawCursor(Canvas& g) const {
    if (box) {
        g.setStroke(kAqua, 1.0);
        g.strokeRect(min(startX, mouseX), min(startY, mouseY), abs(mouseX - startX),
                     abs(mouseY - startY));
        return;
    }
    if (!hovering || menu || help || mouseX < kX || mouseX > kX + kW || mouseY < kY ||
        mouseY > kY + kH)
        return;
    const int hit = nearest(mouseX, mouseY);
    const int node = dragBand >= 0 ? dragBand : hit;
    const double hz = node >= 0 ? bounded(node, kFrequency) : freqAt(mouseX);
    const int key = roundToInt(ftom(hz));
    if (hit < 0 && dragBand < 0) {
        g.globalAlpha(0.6);
        line(g, mouseX, kY, mouseX, kY + kH, 0.75, 0x8298a9);
        line(g, mouseX - 7, mouseY, mouseX + 7, mouseY, 1.0, kInk);
        g.setStroke(kInk, 1.0);
        g.strokeCircle(mouseX, mouseY, 4.2);
        g.globalAlpha(1.0);
    }
    const bool signal = spectrum.valid && source.index() != 3 && spectrum.level(hz) > -110.0;
    const double peak = peakAtPointer();
    if (node < 0 && peak > 0.0) {
        const double x = xAt(peak);
        const double y = kY - kH * (spectrum.level(peak) + tilt * log2(peak / 1000.0)) / 90.0;
        if (y > kY && y < kY + kH) {
            g.fillStyle(kBlack);
            g.fillCircle(x, y, 3.75);
            g.setStroke(kInk, 1.5);
            g.strokeCircle(x, y, 3.75);
        }
    }
    const double width = signal ? 315.0 : 227.0;
    const double pos = clamp(mouseX - width * 0.5, kX + 3, kX + kW - width - 3);
    const double y = mouseY < kY + 55.0 ? kY + kH - 32.0 : kY + 4.0;
    g.fillStyle(0x213341);
    g.fillRoundRect(pos, y, width, 27, 5);
    digits(g, format("%.1f Hz", hz), pos + 9, y + 13, 11.5, kInk, TextAlign::Left);
    g.fillStyle(kAqua);
    g.textAlign(TextAlign::Center);
    fillNote(g, key, pos + 104, y + 13);
    const int cents = roundToInt(100.0 * (ftom(hz) - key));
    digits(g, format("%+dc", cents), pos + 140, y + 13, 11, kAqua, TextAlign::Center);
    const double db = node < 0                             ? gainAt(mouseY)
                      : reach                              ? bands[node].range.value()
                      : hasGain(bands[node].shape.index()) ? bands[node].gain.value()
                                                           : 0.0;
    digits(g, format("%+.1f dB", db), pos + 216, y + 13, 11.5, kLemon, TextAlign::Right);
    if (signal) {
        line(g, pos + 225, y + 6, pos + 225, y + 21, 1, 0x435562);
        digits(g, format("%.1f dBFS", spectrum.level(hz)), pos + 305, y + 13, 11.5, kInk,
               TextAlign::Right);
    }
}
void graph(Canvas& g, int active) {
    if (source.index() != 3) spectrum.advance(samples, written.get(), sr(), pin);
    traceResponse(active);
    gridLines(g);
    g.save();
    g.clip(kX, kY - 1, kW, kH + 2);
    drawSpectrum(g);
    if (plot.highlight >= 0 && (plot.active > 1 || plot.split)) {
        g.globalAlpha(0.74);
        responseLine(g, plot.node, hue(active), 1.25);
        g.globalAlpha(1.0);
    }
    if (monitor.index() == 1) g.globalAlpha(0.42);
    if (plot.split) responseLine(g, plot.secondary, 0x88adff, 2.0);
    responseLine(g, plot.primary, kLemon, 2.1);
    g.restore();
    for (int i = 0; i < kBands; ++i)
        if (i != active && bands[i].enabled.on()) drawNode(g, i, false);
    if (active >= 0) drawNode(g, active, true);
    drawCursor(g);
    for (int j = 0; j < 2; ++j) {
        const double x = 1027.0 + 11.0 * j;
        const double peak = written.get() == 0 && source.index() != 3 ? -120.0
                            : j == 0                                  ? meterL.get()
                                                                      : meterR.get();
        const double fill = kH * clamp((peak + 90.0) / 90.0, 0.0, 1.0);
        g.fillStyle(kBorder);
        g.fillRoundRect(x, kY, 6.0, kH, 3.0);
        if (fill > 1.0) {
            g.linearGradient(0, kY, 0, kY + kH, 0xcef4b1, 0x2c9eb1);
            g.fillRoundRect(x, kY + kH - fill, 6.0, fill, 2.0);
        }
        if (peak > 0.0) {
            g.fillStyle(kRose);
            g.fillRect(x, kY, 6, 5);
        }
    }
    digits(g, "L R", 1035.5, 424, 10.0, kSoft, TextAlign::Center);
}
