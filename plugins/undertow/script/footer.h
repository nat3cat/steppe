// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void keyGraph(Canvas& g) const {
    const double rate = rateForDrawing();
    KeySettings shape;
    shape.read(rate, lowCut, highCut, tilt);
    g.fillStyle(kFace);
    g.fillRoundRect(21, 515, 355, 74, 6);
    for (int i = 0; i < 4; ++i) {
        const double x = filterX(30.0 * pow(8.0, i));
        line(g, x, kKeyY, x, kKeyY + kKeyH, 1., kNet);
    }
    line(g, kKeyX, filterY(0), kKeyX + kKeyW, filterY(0), 1., kSoft);
    g.save();
    g.clip(kKeyX - 2, kKeyY - 3, kKeyW + 4, kKeyH + 6);
    g.beginPath();
    for (int i = 0; i <= 192; ++i) {
        const double hz = 20. * pow(1100., i / 192.);
        const double x = kKeyX + kKeyW * i / 192.;
        const double y = filterY(shape.response(rate, hz));
        if (i == 0)
            g.moveTo(x, y);
        else
            g.lineTo(x, y);
    }
    g.setStroke(kMilk, 1.75);
    g.stroke();
    g.restore();
    for (int i = 0; i < 3; ++i) {
        const int f = kHP + i;
        const double hz = i == 0 ? lowCut.value() : i == 1 ? 1500.0 : highCut.value();
        const int color = i == 1 ? kAmber : kPeach;
        const double x = filterX(hz), y = filterY(shape.response(rate, hz));
        line(g, x, y, x, kKeyY + kKeyH + 1., 1., color);
        g.fillStyle(color);
        g.fillCircle(x, y, drag == f ? 6. : 4.);
        caption(g,
                i == 0   ? "LOW CUT"
                : i == 1 ? "TILT"
                         : "HIGH CUT",
                printX(f), 575, 10., kFaint, TextAlign::Center);
        valueBox(g, f);
    }
}
void auxiliary(Canvas& g) const {
    caption(g, "DETECTOR", 23, 497, 11.5, kInk, TextAlign::Left);
    for (int i = 0; i < 2; ++i)
        bank(g, 119, 483, 252, 27, 2, i, i == 0 ? "Input" : "External", key.index(),
             key.index() && !connected.get() ? kMonitor : kSelected);
    keyGraph(g);
    rotary(g, kRms);
    g.globalAlpha(available(kLink) ? 1.0 : .43);
    rotary(g, kLink);
    g.globalAlpha(1.0);
    line(g, 594, 485, 594, 607, 1.0, kRule);
    caption(g, "LOOKAHEAD", 613, 497, 11.5, kInk, TextAlign::Left);
    const Array<int, 5> timesMs = {0, 1, 3, 6, 12};
    const int latency = roundToInt(timesMs[lookahead.index()] * rateForDrawing() * .001);
    digits(g, format("%d samples", latency), 991, 497, 11.5, kSub, TextAlign::Right);
    for (int i = 0; i < 5; ++i)
        bank(g, 611, 513, 383, 34, 5, i, i == 0 ? "Off" : format("%d ms", timesMs[i]),
             lookahead.index(), kSelected);
    const bool hot = over(611, 557, 179, 42);
    g.fillStyle(match.on() ? 0x255f54 : hot ? kHover : 0x354045);
    g.fillRoundRect(612, 560, 178, 39, 5);
    g.fillStyle(match.on() ? kMint : 0x667377);
    g.fillCircle(633, 579.5, 4.0);
    caption(g, "GAIN MATCH", 702, 579.5, 11.5, match.on() ? kMilk : kInk, TextAlign::Center);
    caption(g, "MAKEUP", 812, 579.5, 11.5, kSub, TextAlign::Left);
    digits(g, format("%+.2f dB", makeup.value()), 991, 579.5, 16., match.on() ? kPaint : kSub,
           TextAlign::Right);
}

void hint(Canvas& g) const {
    if (entry.field) {
        g.fillText(
            "Enter to apply     •     Tab to advance     •     Up / Down to nudge     •     Esc "
            "to cancel",
            508, 632.5);
        return;
    }
    if (over(kTimeX, 90, kTimeW, 211)) {
        g.fillText(
            "Drag the upper plot to limit reduction or the lower to set threshold. Scroll to "
            "zoom time. P holds this passage.",
            508, 632.5);
        return;
    }
    if (over(kCurveX - 14, 90, kSize + 29, kSize + 16)) {
        g.fillText(
            "Drag the gold point for threshold or the orange point for ratio. Scroll for knee. "
            "Ctrl + scroll for range.",
            508, 632.5);
        return;
    }
    if (over(487, 60, 66, 28)) {
        g.fillText(
            "Set the scale of the reduction plot and meters. Shift + click cycles backwards.", 508,
            632.5);
        return;
    }
    if (over(21, 515, 355, 74)) {
        g.fillText(
            "Drag the orange points left or right for cutoffs. Drag the gold point vertically "
            "for tilt. K listens to this signal.",
            508, 632.5);
        return;
    }
    if (over(611, 483, 383, 64)) {
        g.fillText(
            "Lookahead delays the audio and keeps the key ahead of it. Changing this restarts "
            "playback of the effect.",
            508, 632.5);
        return;
    }
    if (over(611, 557, 383, 52)) {
        g.fillText(
            "Match compares input and mixed power before Output and returns up to 12 dB of "
            "makeup.",
            508, 632.5);
        return;
    }
    const int f = drag ? drag : hover ? dialAt(mouseX, mouseY) : 0;
    if (f == kMemory) {
        g.fillText(
            "Memory extends release after sustained notes while letting single hits recover "
            "faster.",
            508, 632.5);
        return;
    }
    if (f == kRms) {
        g.fillText(
            "Turn left for peak detection or right to follow mean energy. A sine reads 3 dB "
            "lower at full RMS.",
            508, 632.5);
        return;
    }
    if (f == kLink) {
        g.fillText(
            "At full link both channels follow the stronger reduction. Turn left for "
            "independent envelopes.",
            508, 632.5);
        return;
    }
    if (f == kRange) {
        g.fillText("Cap gain reduction. Even the loudest hit can only lose this many dB.", 508,
                   632.5);
        return;
    }
    if (f == kMix) {
        g.fillText(
            "Blend against the aligned dry signal. D auditions what the compressor removes at "
            "this mix.",
            508, 632.5);
        return;
    }
    if (f) {
        g.fillText(
            "Click a value to type. Drag up or scroll to raise. Shift for fine changes. "
            "Double-click to reset.",
            508, 632.5);
        return;
    }
    {
        g.fillText(
            "T  Threshold        K  Listen to key        D  Hear removed audio        B  Bypass    "
            " "
            "   P  Pause display",
            508, 632.5);
        return;
    }
}
