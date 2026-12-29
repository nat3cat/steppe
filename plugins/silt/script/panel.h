// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void band(Canvas& g, double a, double b, double w, double h, const char* text, bool on,
          int tint) const {
    const bool hot = over(a, b, w, h);
    g.fillStyle(on ? (hot ? blend(tint, 0xffffff, .12) : tint) : hot ? 0x4d4042 : 0x372f33);
    g.fillRoundRect(a, b, w - 2, h, 4);
    caption(g, text, a + .5 * (w - 2), b + .5 * h, 12.8, on ? 0x241c1a : 0xf0dfd2,
            TextAlign::Center);
}
void top(Canvas& g) const {
    for (int i = 0; i < 5; ++i) {
        const double v = 20 + 5.4 * i;
        g.beginPath();
        g.moveTo(20, v);
        g.bezierCurveTo(32, v - 11 + i * 3, 42, v + 10 - i, 61, v - 3);
        g.setStroke(blend(0xf8daad, 0xf06939, .25 * i), 3.3);
        g.stroke();
    }
    g.fillStyle(0xffe7c6);
    g.serifFont(33);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.fillText("Silt", 74, 31);
    caption(g, "SPRING SATURATION", 155, 34, 11.6, 0xe3b193, TextAlign::Left);
    const Array<const char*, 3> place = {"Stereo", "Mid", "Side"};
    const Array<const char*, 3> menu = {"Mix", "Change", "Dry"};
    for (int i = 0; i < 3; ++i) {
        band(g, 368 + 87 * i, 13, 87, 38, place[i], target.index() == i, 0xdfb394);
        band(g, 678 + 89 * i, 13, 89, 38, menu[i], listen.index() == i, i ? 0xff9962 : 0x91cbb7);
    }
}
void amount(Canvas& g, int i, double at, int ink) const {
    const bool hot = entry.field == i || grab == i || (inside && under() == i);
    const double v = labelY(i), size = i == 1 ? 16.2 : 13.7;
    if (hot || i == 1) {
        g.fillStyle(i == 1 ? 0x1d1816 : 0x171418);
        g.fillRoundRect(at - 45, v - 13, 90, 26, 4);
        if (entry.field == i) {
            g.setStroke(ink, 1);
            g.strokeRoundRect(at - 45, v - 13, 90, 26, 4);
        }
    }
    if (entry.field == i && !entry.empty())
        entry.draw(g, at, v, size, ink);
    else {
        const bool gain = i == 1 || i == 10 || i == 7;
        const char* label = i == 1 ? format("%+.2f", drive.value())
                            : gain ? format("%+.1f dB", control(i).value())
                                   : control(i).text();
        digits(g, label, at, v, size, hot ? 0xffeedb : ink, TextAlign::Center);
    }
}
void fader(Canvas& g, int i) const {
    const double a = left(i), v = labelY(i), w = length(i);
    const bool hot = grab == i || (inside && under() == i);
    const double u = control(i).normalized();
    const double ref = i == 3 || i == 7 ? .5 : i == 10 ? .6 : 0.0;
    const int tint = i == 9 || i == 11 ? 0xaed7c6 : 0xfaa26f;
    caption(g, control(i).name(), a, v, 13.6, 0xffefdf, TextAlign::Left);
    amount(g, i, a + w - 43, tint);
    const double cy = v + 22;
    g.fillStyle(0x141215);
    g.fillRoundRect(a - 2, cy - 4, w + 4, 9, 4);
    for (int t = 0; t <= 20; ++t) {
        const double q = a + w * t / 20;
        if (t % 5 == 0) line(g, q, cy - 7, q, cy - 5, 1.2, 0x927470);
    }
    line(g, a + w * min(ref, u), cy, a + w * max(ref, u), cy, 3.6, tint);
    if (ref > 0.0) line(g, a + w * ref, cy - 6, a + w * ref, cy + 6, 1.25, 0xe1cdb6);
    const double cx = a + w * u;
    g.fillStyle(hot ? tint : 0xffe4c6);
    g.fillRoundRect(cx - 6.5, cy - 8, 13, 16, 2.6);
    line(g, cx, cy - 5, cx, cy + 5, 1.35, 0x764b37);
}
void rotary(Canvas& g, int i) const {
    const double a = centre(i), v = i == 1 ? labelY(i) : 302;
    const bool large = i == 1;
    const double r = large ? 61.0 : 32.0;
    const bool hot = grab == i || entry.field == i || (inside && under() == i);
    const int tint = i == 4 ? 0xf8bd81 : i == 5 ? 0xe6d0b6 : 0xff9260;
    const double turn = control(i).normalized();
    const double angle = (.75 + 1.5 * turn) * pi;
    const int steps = large ? 60 : 32;
    g.save();
    g.translate(a, v);
    for (int j = 0; j <= steps; ++j) {
        const double t = (.75 + 1.5 * j / steps) * pi;
        const bool longTick = large ? j % 5 == 0 : j % 8 == 0;
        const double outer = r + (longTick ? 17 : 13);
        const double inner = r + 10;
        line(g, cos(t) * inner, sin(t) * inner, cos(t) * outer, sin(t) * outer,
             longTick ? 1.6 : 1.0,
             j <= steps * turn ? tint
             : longTick        ? 0x967a70
                               : 0x5c5052);
    }
    g.setStroke(0x140f13, 5);
    g.dialArc(0, 0, r + 5, 1, 0);
    g.setStroke(tint, 4);
    g.dialArc(0, 0, r + 5, turn, 0.0);
    g.fillStyle(0x181416);
    g.fillCircle(0, 3, r);
    g.linearGradient(0, -r, 0, r, large ? 0xfdb079 : 0x8e7771, large ? 0x833921 : 0x433739);
    g.fillCircle(0, 0, r);
    for (int j = 0; j < 64; ++j) {
        const double t = twoPi * j / 64;
        line(g, (r - 4) * cos(t), (r - 4) * sin(t), r * cos(t), r * sin(t), large ? 1.8 : 1,
             large ? 0x82432b : 0x3b3134);
    }
    if (large) {
        g.linearGradient(-r * .4, -r, r * .3, r, hot ? 0xffc08d : 0xf0ab75, 0xae512d);
        g.fillCircle(0, 0, r - 4);
        g.setStroke(0xfbc194, 1);
        g.strokeCircle(0, 0, r - 5);
    } else {
        g.linearGradient(0, -r, 0, r, hot ? 0x706061 : 0x57484a, 0x2b2427);
        g.fillCircle(0, 0, r - 3);
    }
    const double tail = large ? r - 17 : r - 14;
    line(g, tail * cos(angle), tail * sin(angle), (r - 2) * cos(angle), (r - 2) * sin(angle),
         large ? 4 : 3, large ? 0x3b1c14 : tint);
    if (large) {
        caption(g, "DRIVE", 0, -26, 12.2, 0x46241a, TextAlign::Center);
        caption(g, "dB", 0, 27, 11.6, 0x552918, TextAlign::Center);
    } else
        caption(g, control(i).name(), 0, -60, 13.7, 0xffefdf, TextAlign::Center);
    g.restore();
    amount(g, i, a, large ? 0xffd6ae : tint);
}

void foot(Canvas& g) const {
    line(g, 20, 531, 945, 531, 1, 0x504346);
    caption(g, "OVERSAMPLING", 21, 563, 11.5, 0xc4aba0, TextAlign::Left);
    const Array<const char*, 4> rates = {"Off", "2x", "4x", "8x"};
    for (int i = 0; i < 4; ++i)
        band(g, 146 + 53 * i, 543, 53, 39, rates[i], quality.index() == i, i ? 0xff9b65 : 0xd4b299);
    band(g, 371, 543, 109, 39, "DC block", dc.on(), 0x91cbb7);
    caption(g, "RETURN", 507, 549, 11.4, 0xbda79c, TextAlign::Left);
    digits(g, format("+%.1f dB", calibration.get()), 507, 572, 13.8, 0xfec997, TextAlign::Left);
    fader(g, 11);
    g.fillStyle(0x1a161a);
    g.fillRect(0, 593, 964, 45);
    digits(g, format("PDC  %d smp", kDelay), 782, 616, 12.5, 0xd6c3b9, TextAlign::Right);
    digits(g, peak.value() < -119 ? "OUT    — dB" : format("OUT %+.1f dB", peak.value()), 944, 616,
           13.5, peak.value() > 0 ? 0xff8565 : 0xaed7c6, TextAlign::Right);
    const int i = grab ? grab : under();
    const char* hint =
        i == 12 || onDisplay()
            ? "Across for Drive, up for Bias   /   Wheel zooms   /   P holds the live dots"
        : i == 1 ? "Push the springs harder. The same gain comes off after saturation."
        : i == 2 ? "Bring all twelve stops together at 100% for a hard edge."
        : i == 3
            ? "Positive Bias softens the positive half first. Watch for offset with DC block off."
        : i == 4 ? "Move the anchor on each slip. The two curves show the path in each direction."
        : i == 5 ? "Time for an anchor to return by 63%. A longer return also holds the heat."
        : i == 6 ? "Make the springs yield sooner after high levels. The channels share one heat "
                   "reservoir."
        : i == 7 || i == 8
            ? "Tilt into the springs, then undo the tilt. Positive settings drive the highs harder."
        : i == 9  ? "Restore the predicted loss on a quarter-scale sine. No gain riding."
        : i == 10 ? "Trim only the processed part before blending it in."
        : i == 11 ? "Blend in the change. E solos it and D plays dry. Esc returns to Mix."
        : over(19, 64, 449, 457)
            ? "Rise and Fall show pressure at the springs. Dots include filtering and Trim."
        : over(146, 543, 212, 39)
            ? "Off runs at project rate. Higher rates use more CPU. All rates cost one sample."
            : "Click a value to type   /   Shift fine   /   Double-click resets   /   G for Drive  "
              " /   E for Change";
    g.font(12.4);
    g.fillStyle(0xdcc7b9);
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.fillText(hint, 20, 616);
}
void draw(Canvas& g) {
    if (!paused) samplePlot();
    g.linearGradient(0, 0, 964, 638, 0x2e2627, 0x211c22);
    g.fillRect(0, 0, 964, 638);
    top(g);
    plot(g);
    for (int i = 1; i <= 10; ++i) {
        if (wheelField(i))
            rotary(g, i);
        else
            fader(g, i);
    }
    line(g, 494, 227, 941, 227, 1, 0x4d4043);
    line(g, 494, 382, 941, 382, 1, 0x4d4043);
    foot(g);
}
