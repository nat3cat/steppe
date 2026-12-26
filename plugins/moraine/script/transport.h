// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

double front() const {
    int index = 0;
    for (int i = 1; i < kVoices; ++i)
        if (weight[i] > weight[index]) index = i;
    return weight[index] <= 0.0 ? -1.0 : cursor[index];
}
void reel(Canvas& g, double x, double y, bool reverse) const {
    const double frame = front();
    const double progress =
        frame < 0.0 ? 0.0 : clamp((frame - inFrame()) / max(1, outFrame() - inFrame()), 0.0, 1.0);
    const double spool = sqrt(169.0 + 1540.0 * (reverse ? progress : 1.0 - progress));
    const double side = reverse ? -1.0 : 1.0;
    const double dx = 52.0, dy = 49.0, wheel = 7.0;
    // External tangent from the pack to the guide roller.
    const double square = dx * dx + dy * dy;
    const double diff = spool - wheel, leg = sqrt(square - diff * diff);
    const double u = side * (diff * dx - leg * dy) / square;
    const double v = (leg * dx + diff * dy) / square;
    const double roller = x + side * dx;
    g.fillStyle(well);
    g.fillCircle(x + 1.0, y + 2.5, 50.0);
    g.radialGradient(x - 9, y - 15, 8, 64, 0x44626a, 0x091a24);
    g.fillCircle(x, y, 50);
    g.setStroke(0x90a9ac, 1.0);
    g.strokeCircle(x, y, 47);
    g.radialGradient(x - 8, y - 8, 7, 43, 0xa66847, 0x47271f);
    g.fillCircle(x, y, spool);
    g.setStroke(0x73402d, .7);
    for (double r = 17; r + .5 < spool; r += 2.8) g.strokeCircle(x, y, r);
    g.setStroke(0xb47b56, 1.15);
    g.strokeCircle(x, y, spool);
    line(g, x + spool * u, y + spool * v, roller + wheel * u, y + dy + wheel * v, 1.5, 0xc1774f);
    g.fillStyle(0xc1774f);
    g.fillCircle(roller, y + dy, wheel + .7);
    g.radialGradient(roller - 2, y + dy - 3, 2, 11, steel, 0x738891);
    g.fillCircle(roller, y + dy, wheel - .8);
    g.fillStyle(ink);
    g.fillCircle(roller, y + dy, 2.5);
    const double angle =
        .36 + (reverse ? .8 : .0) + (frame > 0.0 ? side * (41.34 - spool) * .53 : 0.0);
    for (int j = 0; j < 3; ++j) {
        const double a = j * (2.0 * pi / 3.0) + angle;
        const double c = cos(a), s = sin(a);
        // The spokes widen into a chamfered hub.
        g.beginPath();
        g.moveTo(x - 10 * s, y + 10 * c);
        g.lineTo(x + 48 * c - 4 * s, y + 48 * s + 4 * c);
        g.lineTo(x + 48 * c + 4 * s, y + 48 * s - 4 * c);
        g.lineTo(x + 10 * s, y - 10 * c);
        g.closePath();
        g.radialGradient(x - 2, y - 8, 12, 50, 0xb8cdcd, 0x638592);
        g.fill();
        line(g, x + 19 * c, y + 19 * s, x + 40 * c, y + 40 * s, 1.3, steel);
    }
    g.setStroke(0x62818c, 3.8);
    g.strokeCircle(x, y, 48);
    g.setStroke(steel, 1);
    g.strokeCircle(x, y - .5, 48.8);
    g.radialGradient(x - 4, y - 5, 2, 23, steel, 0x617885);
    g.fillCircle(x, y, 17);
    g.setStroke(0x80999d, .8);
    g.strokeCircle(x, y, 15);
    for (int j = 0; j < 3; ++j) {
        const double t = j * (2.0 * pi / 3.0) + angle;
        g.fillStyle(slate);
        g.fillCircle(x + 11 * cos(t), y + 11 * sin(t), 1.65);
    }
    g.fillStyle(ink);
    g.fillCircle(x, y, 7);
    g.fillStyle(steel);
    g.fillCircle(x, y, 3);
}
void tape(Canvas& g) const {
    caption(g, "TAPE", 25, 428, 12, green, TextAlign::Left);
    const double at = front();
    const double duration = (outFrame() - inFrame()) / sampleRate();
    digits(g, format("%.4f s", at < 0.0 ? duration : at / sampleRate()), 364, 428, 13, ice,
           TextAlign::Right);
    line(g, 25, 442, 364, 442, 1.0, rail);
    const double y = 511.0;
    line(g, 138, y + 56, 247, y + 56, 1.45, 0xc1774f);
    reel(g, 86, y, false);
    reel(g, 299, y, true);
    g.fillStyle(held == 28 ? 0x225f55 : hover == 28 ? hoverFill : well);
    g.fillCircle(192, y, 24);
    g.setStroke(hover == 28 ? green : rail, 1.5);
    g.strokeCircle(192, y, 24);
    if (backwards.on())
        triangle(g, 198, y - 10, 198, y + 10, 182, y, mint);
    else
        triangle(g, 187, y - 10, 187, y + 10, 203, y, mint);
    digits(g, "IN", 86, 587, 11, hint, TextAlign::Center);
    digits(g, "OUT", 299, 587, 11, hint, TextAlign::Center);
    const double ratio = exp2((pitch + .01 * fine) / 12.0);
    digits(g, format("%.3f ×", ratio), 192, 551, 12, green, TextAlign::Center);
    digits(g, format("%.3f s", duration / ratio), 192, 586, 12, ice, TextAlign::Center);
    caption(g, "Drag a reel to trim   ·   Hold play to audition", 192, 609, 11, hint,
            TextAlign::Center);
}
void envelopeLine(Canvas& g) const {
    caption(g, "ENVELOPE", 406, 428, 12, green, TextAlign::Left);
    digits(g, format("%.0f ms", attack + decay + release), 691, 428, 11, hint, TextAlign::Right);
    const double x1 = 411 + 70 * attack.normalized(), x2 = x1 + 7 + 75 * decay.normalized(),
                 x3 = 608;
    const double x4 = 615 + 70 * release.normalized();
    const double y = 490 - 44 * sustain;
    g.beginPath();
    g.moveTo(406, 490);
    g.quadraticCurveTo(407, 460, x1, 446);
    g.bezierCurveTo(x1 + 6, y, x1 + (x2 - x1) * .57, y, x2, y);
    g.lineTo(x3, y);
    g.bezierCurveTo(x3 + (x4 - x3) * .15, 490, x4 - 6, 490, x4, 490);
    g.lineTo(691, 490);
    g.setStroke(green, 1.65);
    g.stroke();
    g.lineTo(406, 490);
    g.closePath();
    g.save();
    g.globalAlpha(.17);
    g.fillStyle(green);
    g.fill();
    g.restore();
    g.fillStyle(green);
    g.fillCircle(x1, 446, 4);
    g.fillCircle(x2, y, 4);
    g.fillCircle(x3, y, 4);
    g.fillCircle(x4, 490, 4);
    field(g, 38, "A");
    field(g, 39, "D");
    field(g, 40, "S");
    field(g, 41, "R");
}
void meterPair(Canvas& g) const {
    for (int i = 0; i < 2; ++i) {
        const double v = gainToDb(i == 0 ? peakL.get() : peakR.get());
        for (int k = 0; k < 22; ++k) {
            const int color = k > 19 ? copper : k > 16 ? gold : green;
            g.fillStyle(v >= -40 + 2 * k ? color : rail);
            g.fillRect(1030 + 15 * i, 621 - 2.5 * k, 11, 1.6);
        }
    }
    for (int j = 0; j < 3; ++j)
        digits(g,
               j == 0   ? "0"
               : j == 1 ? "-18"
                        : "-36",
               1061, 571 + 22.5 * j, 9, hint, TextAlign::Left);
}
void pickList(Canvas& g) const {
    const Field& b = ui.box[menu];
    const int n = menu == 29 ? 8 : 6;
    const Array<const char*, 8> clocks = {"Free",    "Half beat", "1 beat",   "2 beats",
                                          "4 beats", "8 beats",   "16 beats", "32 beats"};
    const Array<const char*, 6> stacks = {"Single",     "Octaves", "Open fifth",
                                          "Minor add9", "Major 7", "Fifths"};
    plaque(g, b.x, b.y - n * 25 - 5, b.w, n * 25 + 5, ink);
    g.setStroke(0x4d747e, 1.);
    g.strokeRoundRect(b.x, b.y - n * 25 - 5, b.w, n * 25 + 5, 4.);
    for (int i = 0; i < n; ++i) {
        const double y = b.y - 25 * (n - i);
        if (row == i) plaque(g, b.x + 3, y, b.w - 6, 24, hoverFill);
        caption(g, menu == 29 ? clocks[i] : stacks[i], b.x + 10, y + 12, 12,
                control(menu).index() == i ? mint : ice, TextAlign::Left);
    }
}
void dropdown(Canvas& g, int id, const char* name) const {
    const Field& b = ui.box[id];
    plaque(g, b.x, b.y, b.w, b.h, hover == id ? rail : ink);
    caption(g, name, b.x + 10, b.middle(), 11.5, lit(id) ? ice : dim, TextAlign::Left);
    triangle(g, b.x + b.w - 18, b.middle() - 2, b.x + b.w - 10, b.middle() - 2, b.x + b.w - 14,
             b.middle() + 3, green);
}
void transport(Canvas& g) const {
    g.linearGradient(0, 407, 0, 633, 0x203945, deck);
    g.fillRect(0, 407, 1104, 226);
    line(g, 0, 407, 1104, 407, 1, rail);
    line(g, 385, 424, 385, 618, 1.0, rail);
    line(g, 711, 424, 711, 618, 1.0, rail);
    plaque(g, 724, 414, 364, 136, well);
    if (engine.index() == 0)
        tape(g);
    else {
        const bool cloud = engine.index() == 2;
        caption(g, cloud ? "GRAIN CLOUD" : "STRETCH", 25, 428, 12, green, TextAlign::Left);
        digits(g,
               holding()             ? "Held"
               : timing.index() == 0 ? "Free rate"
                                     : "Follow tempo",
               364, 428, 11, hint, TextAlign::Right);
        const Array<const char*, 8> lengths = {"Free speed", "Half beat", "1 beat",   "2 beats",
                                               "4 beats",    "8 beats",   "16 beats", "32 beats"};
        dropdown(g, 29, lengths[timing.index()]);
        button(g, 30, "Freeze", holding());
        if (cloud) dropdown(g, 31, harmony.text());
        for (int i = 32; i < (cloud ? 38 : 35); ++i) fader(g, i);
        if (!cloud) {
            plaque(g, 25, 559, 339, 57, ink);
            g.fillStyle(ice);
            g.align(TextAlign::Left, TextBaseline::Middle);
            g.font(12);
            g.fillText(holding() ? "Drag the diamond to scrub a held note."
                                 : "Pitch follows the keyboard at any speed.",
                       37, 577);
            g.fillStyle(hint);
            g.fillText("Short grains follow beats. Long ones suit bass.", 37, 597);
        }
    }
    envelopeLine(g);
    segment(g, 42, filter.index(), 0, "Low pass");
    segment(g, 42, filter.index(), 1, "Band");
    segment(g, 42, filter.index(), 2, "High pass");
    segment(g, 42, filter.index(), 3, "Open");
    for (int i = 43; i <= 47; ++i) fader(g, i);
    meterPair(g);
}
