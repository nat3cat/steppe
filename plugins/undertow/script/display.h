// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void transfer(Canvas& g) const {
    CurveLaw curve;
    curve.set(threshold, slope, knee, range);
    caption(g, "TRANSFER", kCurveX, 74, 11.5, kMilk, TextAlign::Left);
    digits(g, format("%.2f:1", slope.value()), kCurveX + kSize, 74, 12, kPeach, TextAlign::Right);
    for (int db = -60; db <= 0; db += 12) {
        const double x = slopeX(db), y = slopeY(db);
        line(g, x, kCurveY, x, kCurveY + kSize, 1.0, kNet);
        line(g, kCurveX, y, kCurveX + kSize, y, 1.0, kNet);
        digits(g, format("%d", db), kCurveX - 7, y, 10.0, kFaint, TextAlign::Right);
        digits(g, format("%d", db), x, kCurveY + kSize + 12.0, 10.0, kFaint, TextAlign::Center);
    }
    const double x = slopeX(threshold), y = slopeY(threshold);
    const double rx = slopeX(6);
    const double ry = slopeY(threshold + (6.0 - threshold) / slope);
    g.save();
    g.clip(kCurveX, kCurveY, kSize, kSize);
    const double w = 1.5 * knee;
    g.fillStyle(0x2a353a);
    g.globalAlpha(.65);
    g.fillRect(x - w, kCurveY, 2. * w, kSize);
    g.globalAlpha(1);
    line(g, kCurveX, kCurveY + kSize, rx, kCurveY, 1.1, kSoft);
    line(g, x, y, rx, ry, 1.2, kSoft);
    line(g, x, kCurveY, x, kCurveY + kSize, 1.2, kAmber);
    dots(g, kCurveX, y, kSize, kSoft);
    g.beginPath();
    for (int i = 0; i <= 220; ++i) {
        const double db = -60.0 + i * .30;
        const double at = slopeY(db - curve.reduction(db));
        if (i == 0)
            g.moveTo(kCurveX, at);
        else
            g.lineTo(slopeX(db), at);
    }
    g.setStroke(kMilk, 2.2);
    g.stroke();
    if (keyLevel > -60) {
        // The little stroke is the instantaneous gain computer, including
        // timing. It will leave the static curve when a hit first arrives.
        const double db = min(6., keyLevel.value());
        line(g, slopeX(db), slopeY(db), slopeX(db), slopeY(db - reduction), 2.0, kPeach);
        g.fillStyle(kPeach);
        g.fillCircle(slopeX(db), slopeY(db - reduction), 4.0);
    }
    g.restore();
    g.fillStyle(kAmber);
    g.fillCircle(x, slopeY(threshold - curve.reduction(threshold)), drag == kThreshold ? 6.0 : 4.5);
    g.fillStyle(kPeach);
    g.fillCircle(rx, ry, drag == kRatio ? 6.0 : 4.5);
}

void envelopeLine(Canvas& g, int which, int n) const {
    const double x = kTimeX + kTimeW;
    g.beginPath();
    const double bottom = kTimeY + kTimeH;
    for (int i = 0; i < n; ++i) {
        const double db = passage.point(which, i * span, span);
        const double y = which == 2 ? cutY(db) : levelY(db);
        const double at = x - i * kTimeW / 511.0;
        if (i == 0)
            g.moveTo(at, y);
        else
            g.lineTo(at, y);
    }
    if (which == 0) {
        g.lineTo(x - (n - 1) * kTimeW / 511.0, bottom);
        g.lineTo(x, bottom);
        g.closePath();
        g.fillStyle(0x38535e);
        g.fill();
    } else {
        g.setStroke(which == 2 ? kPeach : kMilk, which == 2 ? 2.0 : 1.25);
        g.stroke();
    }
}

void legend(Canvas& g, double x, int color, const char* name) const {
    g.fillStyle(color);
    g.fillCircle(x, 74, 3.25);
    caption(g, name, x + 9.0, 74, 11.0, kMilk, TextAlign::Left);
}
void history(Canvas& g) const {
    line(g, 269, 67, 269, 307, 1.0, kNet);
    legend(g, kTimeX + 4, 0x70949f, "IN");
    legend(g, kTimeX + 52, kMilk, "KEY");
    legend(g, kTimeX + 115, kPeach, "REDUCTION");
    g.fillStyle(over(487, 60, 66, 28) ? kSoft : kNet);
    g.fillRoundRect(487, 62, 66, 24, 4);
    digits(g, format("%d dB", depth), 520, 74, 11.0, kPeach, TextAlign::Center);
    const bool hasTime = over(kTimeX, 89, kTimeW, 211) && !drag;
    const int column = clamp(roundToInt(511.0 * (1.0 - (mouseX - kTimeX) / kTimeW)), 0, 511);
    const int oldest = column * span;
    const bool cursor = hasTime && oldest < passage.valid;
    if (cursor) {
        const double input = passage.point(0, oldest, span);
        const double sense = passage.point(1, oldest, span);
        const double gr = passage.point(2, oldest, span);
        digits(g, format("%+.1f %+.1f -%.1f", input, sense, gr), 695, 74, 10.5, kMilk,
               TextAlign::Right);
    } else if (key.index() == 1 && !connected.get()) {
        caption(g, "NO EXTERNAL KEY", 691, 74, 10.5, kAmber, TextAlign::Right);
    } else {
        digits(g, reduction < .05 ? "0.0 dB" : format("-%.1f dB", reduction.value()), 691, 74, 14.5,
               kPeach, TextAlign::Right);
    }
    g.fillStyle(over(706, 60, 77, 28) ? kSoft : kNet);
    g.fillRoundRect(706, 62, 76, 24, 4);
    digits(g, format("%d sec", span * 2), 744, 74, 11.0, kMilk, TextAlign::Center);
    g.fillStyle(frozen ? kAmber : over(788, 60, 70, 28) ? kSoft : kNet);
    g.fillRoundRect(788, 62, 72, 24, 4);
    caption(g, frozen ? "RESUME" : "PAUSE", 824, 74, 10.0, frozen ? kDark : kMilk,
            TextAlign::Center);
    const double rightX = kTimeX + kTimeW;
    for (int i = 0; i <= 4; ++i) {
        const double x = kTimeX + .25 * i * kTimeW;
        line(g, x, kCurveY, x, kTimeY + kTimeH, 1., kNet);
        if (cursor && abs(x - mouseX) < 45.0) continue;
        if (i == 4)
            digits(g, "0 s", x, 307, 10.5, kFaint, TextAlign::Center);
        else
            digits(g, format("-%.1f", .5 * span * (4 - i)), x, 307, 10.5, kFaint,
                   TextAlign::Center);
    }
    for (int i = 0; i <= depth; i += idiv(depth, 3)) {
        const double y = cutY(i);
        line(g, kTimeX, y, rightX, y, 1., kNet);
        digits(g, format("%d", i), rightX + 9, y, 10.0, kPeach, TextAlign::Left);
    }
    for (int i = 0; i >= -60; i -= 12) {
        const double y = levelY(i);
        line(g, kTimeX, y, rightX, y, 1., kNet);
        digits(g, format("%d", i), rightX + 9, y, 10.0, kFaint, TextAlign::Left);
    }
    const int n = min(512, idiv(passage.valid + span - 1, span));
    if (n > 1) {
        envelopeLine(g, 0, n);
        envelopeLine(g, 1, n);
        envelopeLine(g, 2, n);
    }
    line(g, kTimeX, levelY(threshold), rightX, levelY(threshold), 1.2, kAmber);
    if (range <= depth) dots(g, kTimeX, cutY(range), kTimeW, 0x975e48);
    g.fillStyle(kAmber);
    g.fillCircle(kTimeX, levelY(threshold), 4);
    g.fillStyle(kPeach);
    if (range <= depth) g.fillCircle(kTimeX, cutY(range), 4);
    if (cursor) {
        line(g, mouseX, kCurveY, mouseX, kTimeY + kTimeH, 1.0, kMint);
        g.fillStyle(kDark);
        g.fillRoundRect(mouseX - 31, 298, 62, 17, 3);
        digits(g, format("-%.2f s", oldest / 256.), mouseX, 306.5, 10., kMint, TextAlign::Center);
    }
}

void meter(Canvas& g, double x, double level, bool gain) const {
    const double height = kTimeY + kTimeH - kCurveY;
    const double f = gain ? clamp(level / depth, 0.0, 1.0) : clamp((60.0 + level) / 66.0, 0.0, 1.0);
    const double start = gain ? kCurveY : kCurveY + height * (1.0 - f);
    g.fillStyle(kDark);
    g.fillRoundRect(x, kCurveY, 9, height, 2);
    g.fillStyle(gain ? kPeach : kMint);
    g.fillRect(x, start, 9, height * f);
    if (!gain && level > 0.0) {
        g.fillStyle(kPeach);
        g.fillRect(x, start, 9, height * (f - 60.0 / 66.0));
    }
}
void meters(Canvas& g) const {
    line(g, 879, 67, 879, 307, 1., kNet);
    caption(g, "GR", 905, 74, 11., kPeach, TextAlign::Center);
    caption(g, "OUT", 970, 74, 11., kMint, TextAlign::Center);
    meter(g, 894, firstGain.get(), true);
    meter(g, 907, secondGain.get(), true);
    meter(g, 959, meterL.get(), false);
    meter(g, 972, meterR.get(), false);
    for (int i = 0; i >= -60; i -= 12) {
        const double y = slopeY(i);
        line(g, 954, y, 986, y, 1., kDark);
        digits(g, format("%d", i), 938, y, 10.0, kFaint, TextAlign::Center);
    }
    for (int i = 0; i <= 36; i += 3) {
        const double y = kCurveY + 5.5 * i;
        line(g, 889, y, 920, y, 1., kDark);
    }
    const bool ms = mode.index() > 0;
    digits(g, ms ? "M S" : "L R", 905, 307, 10., kFaint, TextAlign::Center);
    digits(g, "L R", 970, 307, 10., kFaint, TextAlign::Center);
}
