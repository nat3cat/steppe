// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void badge(Canvas& g) const {
    g.save();
    g.clip(18, 12, 56, 46);
    for (int i = 0; i < 13; ++i) {
        const double x = 20 + 5.3 * i;
        g.setStroke(i < 7 ? 0x67d8c0 : 0x78b6eb, 2.65);
        g.beginPath();
        g.moveTo(x - 16.0, 6);
        g.bezierCurveTo(x - 29, 37, x + 36 - 3.6 * i, 14, x + 3 - 1.45 * i, 42);
        g.quadraticCurveTo(x - 10, 52, x, 68);
        g.stroke();
    }
    g.restore();
    g.fillStyle(0xe1f1ef);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.serifFont(36);
    g.fillText("Rill", 86, 32);
    caption(g, "STEREO", 168, 27, 11.5, 0x99b8bd, TextAlign::Left);
    caption(g, "UTILITY", 168, 42, 11.5, 0x99b8bd, TextAlign::Left);
}
void chip(Canvas& g, double x, double y, double w, double h, const char* label, bool selected,
          int color) const {
    const bool hot = over(x, y, w, h);
    g.fillStyle(selected ? color : hot ? 0x325462 : 0x233b46);
    g.fillRoundRect(x, y, w, h, 5);
    if (selected) {
        g.setStroke(blend(color, 0xffffff, .45), 1.2);
        g.strokeRoundRect(x + .5, y + .5, w - 1, h - 1, 5);
    }
    caption(g, label, x + .5 * w, y + .5 * h, 13, selected ? 0xffffff : 0xc1d8dc,
            TextAlign::Center);
}
void headband(Canvas& g) const {
    badge(g);
    const Array<const char*, 6> labels = {"Stereo", "Mono", "Side", "Left", "Right", "M / S"};
    for (int i = 0; i < 6; ++i)
        chip(g, 275 + i * 94.5, 17, 92, 37, labels[i], listen.index() == i, 0x2c688a);
    chip(g, 855, 17, 85, 37, "Mute", mute.on(), 0xb14436);
}
void glass(Canvas& g, double x, double w, const char* label, bool selected) const {
    const bool hot = over(x, 82, w, 32);
    g.fillStyle(selected ? 0x92cfd2 : hot ? 0x345968 : 0x233f51);
    g.fillRoundRect(x, 83, w - 3, 30, 5);
    caption(g, label, x + .5 * w - 1, 98, 12, selected ? 0x0d2a38 : 0xbfd3d7, TextAlign::Center);
}

double displayed(bool upper, int i) const {
    if (i < 0 || i >= 8192) return 0.0;
    const double x = upper ? readout.a[i] : readout.b[i];
    const double sign = againstKey ? 1.0 : ((upper ? flipA.on() : flipB.on()) ? -1.0 : 1.0);
    return x * readout.scale * sign;
}
void waveform(Canvas& g, bool upper, double start, int color) const {
    const double middle = upper ? 173.0 : 256.0;
    const double w = span() / 560.0;
    line(g, 37, middle, 597, middle, 1, 0x456073);
    g.setStroke(color, w > 1.0 ? 1.12 : 1.65);
    g.lineJoin(LineJoin::Round);
    g.beginPath();
    for (int j = 0; j <= 560; ++j) {
        const double position = start + j * w;
        const int i = floorToInt(position);
        double y = lerp(displayed(upper, i), displayed(upper, i + 1), position - i);
        if (j == 0) g.moveTo(37, middle - 40 * y);
        if (w > 1.0) {
            double lo = y, hi = y;
            const int end = floorToInt(position + .5 * w);
            for (int n = ceilToInt(position - .5 * w); n <= end; ++n) {
                const double v = displayed(upper, n);
                lo = min(lo, v);
                hi = max(hi, v);
            }
            g.lineTo(37 + j, middle - 40 * hi);
            g.lineTo(37 + j, middle - 40 * lo);
        } else
            g.lineTo(37 + j, middle - 40 * y);
    }
    g.stroke();
    if (w <= .3) {
        g.fillStyle(color);
        for (int i = ceilToInt(start); i < start + span(); ++i)
            g.fillCircle(37 + (i - start) / w, middle - 40 * displayed(upper, i), 1.9);
    }
}
void chart(Canvas& g) const {
    g.linearGradient(0, 70, 0, 361, 0x0d2437, 0x0a1e2c);
    g.fillRoundRect(18, 69, 598, 294, 12);
    g.setStroke(0x304b59, 1);
    g.strokeRoundRect(18, 69, 598, 294, 12);
    glass(g, 35, 92, "A  /  B", !againstKey);
    glass(g, 127, 96, "Key  /  Mix", againstKey);
    glass(g, 447, 75, format("Zoom %dx", idiv(4096, span())), zoom != 0);
    glass(g, 523, 78, held ? "Held" : sleeping.get() && readout.sound ? "Last" : "Hold", held);
    digits(g, ms ? format("%.2f ms", samplesToTime(span())) : format("%d samples", span()), 333, 98,
           12.2, 0x9fb8c5, TextAlign::Center);
    for (int i = 0; i <= 40; ++i) {
        const double x = 37 + i * 14;
        if (i % 5 == 0) line(g, x, 126, x, 301, 1, i == 20 ? 0x617c88 : 0x253f51);
        line(g, x, 212, x, i % 5 ? 217 : 220, 1, 0x4d6474);
    }
    for (int i = 0; i < 4; ++i) {
        const double y = 151 + i * 42.5;
        line(g, 37, y, 597, y, 1, 0x203a4b);
    }
    const double adjustBy = againstKey && !precision.on() ? 0.0 : correction();
    const double da = againstKey ? 0.0 : max(0.0, -adjustBy);
    const double db = againstKey ? adjustBy : max(0.0, adjustBy);
    const double middle = readout.anchor + .5 * (da + db);
    const double start = middle - .5 * span();
    g.save();
    g.clip(36, 124, 562, 178);
    waveform(g, true, start - da, 0x77e6d8);
    waveform(g, false, start - db, 0xffbd83);
    if (onPlot() || drag == 10) {
        const double x = clamp(mx, 37.0, 597.0);
        line(g, x, 125, x, 302, 1.15, 0xeceee9);
        const double n = samplesToTime((x - 317) * span() / 560.0);
        g.fillStyle(0x9dc9cf);
        const double l = clamp(x - 43, 39.0, 509.0);
        g.fillRoundRect(l, 204, 86, 22, 3);
        digits(g, ms ? format("%+.3f ms", n) : format("%+.2f smp", n), l + 43, 215, 11.9, 0x173143,
               TextAlign::Center);
    }
    g.restore();
    for (int i = 0; i < 2; ++i) {
        const int color = i ? 0xffbd83 : 0x77e6d8;
        const double y = 136 + i * 84;
        const char* title = againstKey ? (i ? "Mix" : "Key") : (i ? "B" : "A");
        g.fillStyle(0x122d40);
        g.fillRoundRect(29, y - 11, againstKey ? 42 : 25, 21, 5);
        caption(g, title, againstKey ? 50 : 41, y, 12, color, TextAlign::Center);
    }
    const bool ready = possible();
    const bool noKey = againstKey && !keyPresent;
    const bool mono = !againstKey && rateHz.get() > 0 && !stereoIn.get();
    const bool invert =
        againstKey ? readout.inverse : ((flipA.on() != flipB.on()) != readout.inverse);
    const bool aligned = ready && abs(readout.proposed - correction()) < .015 && !invert;
    const char* status = noKey                           ? "Route a reference to the key input"
                         : mono                          ? "Connect a stereo input for a pair"
                         : !readout.sound                ? "Listening for a pair"
                         : !readout.clear                ? "No distinct arrival"
                         : againstKey && !precision.on() ? "Enable Precision to move both"
                         : aligned                       ? "Aligned"
                         : invert                        ? "Align and invert"
                                                         : "Align";
    line(g, 36, 307, 598, 307, 1, 0x35505e);
    g.fillStyle(ready ? 0x70dbb8 : readout.sound ? 0xf1af77 : 0x718893);
    g.fillCircle(42, 333, 4.5);
    caption(g, status, 55, 333, 13, 0xedf4ef, TextAlign::Left);
    if (ready) {
        digits(g,
               ms ? format("%+.3f ms", samplesToTime(readout.proposed))
                  : format("%+.2f samples", readout.proposed),
               293, 333, 14, 0xdbe9e6, TextAlign::Center);
        digits(g, format("r %+.2f", invert ? -abs(readout.match) : abs(readout.match)), 449, 333,
               12.8, 0x9ebdca, TextAlign::Right);
    }
    g.fillStyle(ready ? (over(473, 314, 126, 36) ? 0xaae5d5 : 0x74cbb5) : 0x2b4658);
    g.fillRoundRect(473, 314, 126, 36, 6);
    caption(g, againstKey ? "Match track" : "Match pair", 536, 332, 13, ready ? 0x092c38 : 0x96aeb6,
            TextAlign::Center);
}

void value(Canvas& g, int f, double x, double y, double w) const {
    const bool hot = over(x - .5 * w, y - 15, w, 30) || drag == f || entry.field == f;
    const int ink = !enabled(f) ? 0x728a91 : hot ? 0x90ebd8 : 0xd1e8eb;
    g.fillStyle(enabled(f) && (entry.field == f || hot) ? 0x183d43 : 0x0f222b);
    g.fillRoundRect(x - .5 * w, y - 14, w, 28, 4);
    if (entry.field == f && enabled(f)) {
        g.setStroke(0x6bc6bc, 1.15);
        g.strokeRoundRect(x - .5 * w, y - 14, w, 28, 4);
        if (!entry.empty()) {
            entry.draw(g, x, y, 14.0, ink);
            return;
        }
    }
    const double v = control(f).value();
    const char* label = f == 3 || f == 4
                            ? (ms ? format("%+.3f ms", samplesToTime(v)) : format("%+.2f smp", v))
                        : f == 5               ? format("%+.1f %%", v * 100)
                        : f == 6               ? format("%.1f %%", v * 100)
                        : f == 7               ? format("%.1f Hz", v)
                        : f == 8 && v <= -90.0 ? "Off"
                                               : format("%+.2f dB", v);
    digits(g, label, x, y, f <= 2 ? 12.8 : 14, ink, TextAlign::Center);
}

void wiring(Canvas& g) const {
    g.fillStyle(0x192d36);
    g.fillRoundRect(629, 69, 313, 294, 12);
    caption(g, "INPUT TRIM", 646, 88, 11.5, 0xa5c1c5, TextAlign::Left);
    caption(g, "POLARITY", 932, 88, 10.6, 0xa5c1c5, TextAlign::Right);
    for (int i = 0; i < 2; ++i) {
        const double y = 118 + i * 42;
        const int tone = i == 0 ? 0x77e6d8 : 0xffbd83;
        const double x = 681 + 99 * control(1 + i).normalized();
        g.fillStyle(i == 0 ? 0x1d484b : 0x4f3830);
        g.fillRoundRect(643, y - 14, 29, 28, 4);
        caption(g, i ? "B" : "A", 657.5, y, 14, tone, TextAlign::Center);
        line(g, 681, y, 780, y, 3.8, 0x405762);
        for (int j = 0; j < 9; ++j) {
            const double xx = 681 + 99.0 * j / 8;
            line(g, xx, y - 9, xx, y - 6, 1, j == 4 ? tone : 0x6b858b);
        }
        line(g, 730.5, y, x, y, 3.8, tone);
        g.fillStyle(tone);
        g.fillRoundRect(x - 4, y - 9, 8, 18, 2);
        value(g, i + 1, 832, y, 87);
        const bool on = i ? flipB.on() : flipA.on();
        const int ink = on ? 0xffffff : 0xbcd5da;
        g.fillStyle(on ? 0xb54935 : over(879, y - 18, 53, 36) ? 0x325462 : 0x233b46);
        g.fillRoundRect(883, y - 14, 47, 28, 5);
        g.setStroke(ink, 1.9);
        g.strokeCircle(906.5, y, 6.3);
        line(g, 898.5, y + 8, 914.5, y - 8, 1.9, ink);
    }
    chip(g, 643, 190, 138, 32, "Decode M / S", decode.on(), 0x2c688a);
    chip(g, 787, 190, 143, 32, "Swap L / R", swap.on(), 0x2c688a);
    chip(g, 643, 232, 138, 29, "Precision", precision.on(), 0x176c66);
    const bool isHot = over(792, 229, 142, 34);
    g.fillStyle(isHot ? 0x314f59 : 0x233f4b);
    g.fillRoundRect(788, 232, 142, 29, 5);
    g.fillStyle(0x426672);
    g.fillRoundRect(ms ? 874 : 790, 234, ms ? 54 : 82, 25, 4);
    caption(g, "Samples", 831, 246, 12, ms ? 0xadc6c8 : 0xe8f5f6, TextAlign::Center);
    caption(g, "ms", 901, 246, 12, ms ? 0xe8f5f6 : 0xadc6c8, TextAlign::Center);
    for (int j = 0; j < 2; ++j) {
        const int f = 3 + j;
        const int color = enabled(f) ? 0xd7e5e8 : 0x789096;
        const double y = 288 + 43 * j;
        caption(g, j ? "Offset" : "Skew", 646, y, 14, color, TextAlign::Left);
        value(g, f, 792, y, 138);
        for (int k = 0; k < 2; ++k) {
            const double x = 871 + 32 * k;
            g.fillStyle(over(x, y - 14, 30, 28) && enabled(f) ? 0x375764 : 0x233f4b);
            g.fillRoundRect(x, y - 14, 28, 28, 4);
            line(g, x + 8, y, x + 20, y, 1.7, color);
            if (k) line(g, x + 14, y - 6, x + 14, y + 6, 1.7, color);
        }
    }
}

void field(Canvas& g) const {
    caption(g, "STEREO FIELD", 34, 396, 11.5, 0xa5c1c5, TextAlign::Left);
    const double mid = 180 + balance.value() * 63.0;
    const double reach = width.value() * 65.0;
    const double l = max(34.0, mid - reach), r = min(326.0, mid + reach);
    const double rise = 433 - 10 * width.value();
    line(g, 34, 490, 326, 490, 1, 0x3b535d);
    line(g, 180, 414, 180, 495, 1, 0x3b535d);
    for (int i = 0; i < 21; ++i) {
        const double x = 34 + 14.6 * i;
        line(g, x, 496, x, 496 - (i % 5 == 0 ? 10 : 6), 1, 0x57737c);
    }
    // A fan of rays follows two orthogonal gestures. Only the top
    // edge can reach the walls, even at a hard balance.
    for (int i = 0; i < 37; ++i) {
        const double u = i / 36.0;
        const double x = lerp(l, r, u);
        const double y = rise + 16 * pow(2 * u - 1, 2.0);
        const int color = blend(0x51d7c3, 0x72b3ef, u);
        g.setStroke(blend(color, 0x192d36, (i % 6 ? 0.63 : 0.14)), i % 6 ? 1.3 : 1.9);
        g.beginPath();
        g.moveTo(180, 486);
        g.quadraticCurveTo(lerp(180.0, mid, .73) + .44 * (x - mid), 471, x, y);
        g.stroke();
    }
    g.setStroke(0x81d2dd, 2.2);
    g.beginPath();
    g.moveTo(l, rise + 16);
    g.quadraticCurveTo(.5 * (l + r), rise - 16, r, rise + 16);
    g.stroke();
    g.fillStyle(0x59e6c7);
    g.fillCircle(l, rise + 16, 4.5);
    g.fillStyle(0x79bdff);
    g.fillCircle(r, rise + 16, 4.5);
    g.fillStyle(0xe2fcf5);
    g.fillCircle(mid, 470, over(28, 406, 301, 94) || drag == 9 ? 7 : 5);
    caption(g, "L", 37, 422, 11, 0xa4bfc5, TextAlign::Center);
    caption(g, "R", 323, 422, 11, 0xa4bfc5, TextAlign::Center);
    caption(g, "Bal", 33, 524, 13, 0xc3d8da, TextAlign::Left);
    value(g, 5, 116, 524, 95);
    caption(g, "Width", 182, 524, 13, 0xc3d8da, TextAlign::Left);
    value(g, 6, 281, 524, 95);
}

void rotary(Canvas& g, int f, double cx, double cy) const {
    const bool on = enabled(f);
    const bool hot = on && (drag == f || (inside && atControl(mx, my) == f));
    const int color = f == 7 ? 0x63dbc2 : 0x7cbcee;
    const double centre = f == 7 ? 0.0 : 90.0 / 114;
    const double radius = f == 7 ? 29.0 : 36.0;
    const double u = control(f).normalized();
    const double from = .75 * pi;
    const double theta = from + 1.5 * pi * u;
    for (int i = 0; i <= 24; ++i) {
        const double angle = from + 1.5 * pi * i / 24;
        const double r = radius + 10.0;
        const double reach = i % 4 ? 3 : 6;
        line(g, cx + r * cos(angle), cy + r * sin(angle), cx + (r + reach) * cos(angle),
             cy + (r + reach) * sin(angle), 1.25, i % 4 ? 0x3f5962 : 0x81a0a7);
    }
    g.setStroke(0x344e59, 4.5);
    g.strokeArc(cx, cy, radius + 5, from, from + 1.5 * pi);
    if (on && u != centre) {
        g.setStroke(color, 4.5);
        g.strokeArc(cx, cy, radius + 5, from + 1.5 * pi * min(u, centre),
                    from + 1.5 * pi * max(u, centre));
    }
    g.fillStyle(0x0d1d25);
    g.fillCircle(cx, cy + 2.5, radius);
    g.linearGradient(cx, cy - radius, cx, cy + radius, on ? (hot ? 0x356984 : 0x2d5264) : 0x2a4249,
                     on ? 0x132f41 : 0x1b313b);
    g.fillCircle(cx, cy, radius);
    g.setStroke(on ? 0x759aaa : 0x37515a, 1.3);
    g.strokeCircle(cx, cy, radius - 1.1);
    const double a = radius - 14, b = radius - 4;
    line(g, cx + a * cos(theta), cy + a * sin(theta), cx + b * cos(theta), cy + b * sin(theta), 3,
         on ? 0xf6fff8 : 0x66828c);
    value(g, f, cx, 524, 117);
}

void metering(Canvas& g) const {
    caption(g, "OUTPUT", 705, 396, 11.5, 0xa5c1c5, TextAlign::Left);
    const double top = available.get() ? max(aHigh.get(), bHigh.get()) : -120.0;
    digits(g, top <= -110.0 ? "-inf dB" : format("%+.1f dB", top), 923, 396, 13,
           top >= 0 ? 0xff8a70 : 0xc9e4e9, TextAlign::Right);
    for (int ch = 0; ch < 2; ++ch) {
        const double y = 417 + ch * 18;
        const double db = available.get() ? (ch ? bHigh.get() : aHigh.get()) : -120.0;
        caption(g, ch ? "R" : "L", 705, y + 5, 11.5, 0xa5bec4, TextAlign::Left);
        for (int j = 0; j < 51; ++j) {
            const int tone = j > 47 ? 0xf28060 : j > 41 ? 0xeeb961 : 0x53cbaa;
            g.fillStyle(db >= j - 48.0 ? tone : 0x314b53);
            g.fillRect(721 + j * 4, y, 3, 11);
        }
    }
    for (int i = 0; i <= 4; ++i)
        digits(g, format("%d", 12 * i - 48), 723 + 48 * i, 460, 10.8, 0x91aeb4, TextAlign::Center);
    caption(g, "CORRELATION", 705, 491, 11.5, 0xa5c1c5, TextAlign::Left);
    digits(g, format("%+.2f", corr.value()), 922, 491, 13, corr.value() < 0 ? 0xff8a70 : 0xc9e4e9,
           TextAlign::Right);
    for (int i = 0; i < 41; ++i) {
        const double x = 708 + 5.25 * i;
        line(g, x, 513, x, i % 5 ? 521 : 528, 2, i < 20 ? 0xce885e : 0x5abcad);
    }
    const double x = 813 + 105 * corr.value();
    g.fillStyle(0xe4f4ef);
    g.fillRoundRect(x - 3, 509, 6, 23, 2.5);
}

void hint(Canvas& g) const {
    if (entry.field) {
        g.fillText("Enter a value   /   Tab moves to the next control   /   Esc cancels", 25, 565);
        return;
    }
    if (onPlot() || drag == 10) {
        g.fillText(
            "Drag either wave to align   /   Wheel zooms   /   Shift fine   /   Ctrl snaps   /   P "
            "holds a take",
            25, 565);
        return;
    }
    if (over(473, 314, 126, 36)) {
        g.fillText(
            "Match changes time and corrects reversed polarity   /   A applies the current "
            "suggestion",
            25, 565);
        return;
    }
    if (over(28, 406, 301, 94) || drag == 9) {
        g.fillText(
            "Drag across for balance or up for width   /   Alt locks width   /   Ctrl during the "
            "drag locks balance",
            25, 565);
        return;
    }
    if (over(640, 259, 295, 98)) {
        g.fillText(
            "Skew delays A at negative values and B at positive values   /   Offset moves both "
            "inputs",
            25, 565);
        return;
    }
    if (over(642, 228, 138, 34)) {
        g.fillText(
            "Precision reserves 2064 samples for track advances and full interpolation at every "
            "delay",
            25, 565);
        return;
    }
    if (over(128, 82, 95, 32)) {
        g.fillText(
            "Compare the aligned pair with the key input   /   Precision allows earlier arrivals",
            25, 565);
        return;
    }
    if (over(350, 380, 164, 166)) {
        g.fillText(
            "Mono bass filters the side signal only   /   The centre and mono sum keep their full "
            "bandwidth",
            25, 565);
        return;
    }
    if (over(275, 17, 565, 37)) {
        g.fillText(
            "M for mono   /   S for side   /   Esc for stereo   /   M/S sends mid left and side "
            "right",
            25, 565);
        return;
    }
    g.fillText(
        "Click a value to type   /   Shift for fine moves   /   Double-click resets   /   G for "
        "gain",
        25, 565);
}

void draw(Canvas& g) {
    samplePair();
    g.linearGradient(0, 0, 0, 584, 0x14262e, 0x0e1b21);
    g.fillRect(0, 0, 960, 584);
    headband(g);
    chart(g);
    wiring(g);
    g.fillStyle(0x192d36);
    g.fillRoundRect(18, 375, 924, 175, 12);
    line(g, 346, 390, 346, 536, 1, 0x354c56);
    line(g, 522, 390, 522, 536, 1, 0x354c56);
    line(g, 683, 390, 683, 536, 1, 0x354c56);
    field(g);
    chip(g, 366, 383, 137, 30, "Mono bass", low.on(), 0x176c66);
    rotary(g, 7, 434, 461);
    caption(g, "GAIN", 602, 396, 11.5, 0xa5c1c5, TextAlign::Center);
    rotary(g, 8, 602, 457);
    metering(g);
    g.font(12);
    g.fillStyle(0x9bb7bd);
    g.align(TextAlign::Left, TextBaseline::Middle);
    hint(g);
    digits(g, precision.on() ? "PDC   2064" : "LIVE     0", 932, 565, 11.6, 0x96b2b8,
           TextAlign::Right);
}
