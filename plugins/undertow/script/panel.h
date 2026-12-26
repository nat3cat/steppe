// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void brand(Canvas& g) const {
    // Three crests fold back into the letter U.
    g.setStroke(kPaint, 2.5);
    g.lineCap(LineCap::Round);
    for (int i = 0; i < 3; ++i) {
        g.beginPath();
        g.moveTo(21 + 4.5 * i, 18 + 2 * i);
        g.bezierCurveTo(21 + 4.5 * i, 46 - 5.0 * i, 49 - 4.5 * i, 46 - 5.0 * i, 49 - 4.5 * i,
                        18 + 2 * i);
        g.stroke();
    }
    g.align(TextAlign::Left, TextBaseline::Middle);
    g.serifFont(28);
    g.fillStyle(kInk);
    g.fillText("Undertow", 60, 26);
}

void bank(Canvas& g, double x, double y, double w, double h, int n, int pick, const char* label,
          int chosen, int color) const {
    const double box = w / n;
    const double leftX = x + box * pick;
    const bool on = chosen == pick;
    const bool hot = over(leftX, y, box, h);
    g.fillStyle(on ? color : hot ? kHover : 0x354045);
    g.fillRoundRect(leftX + 1, y, box - 2, h, 4);
    if (on) {
        g.setStroke(color == kMonitor ? kPeach : 0x92d1df, 1.2);
        g.strokeRoundRect(leftX + 1.5, y + .5, box - 3, h - 1, 4);
    }
    caption(g, label, leftX + box * .5, y + h * .5, 11.5, on ? kMilk : kInk, TextAlign::Center);
}

void switches(Canvas& g) const {
    const Array<const char*, 4> modes = {"Stereo", "Mid + Side", "Mid", "Side"};
    const Array<const char*, 4> listen = {"Result", "Key", "Removed", "Bypass"};
    for (int i = 0; i < 4; ++i) {
        bank(g, 253, 11, 361, 32, 4, i, modes[i], mode.index(), kSelected);
        bank(g, 644, 11, 352, 32, 4, i, listen[i], monitor.index(), i == 0 ? kSelected : kMonitor);
    }
}

void valueBox(Canvas& g, int f) const {
    const auto& param = knob(f);
    const bool edit = entry.field == f, keyControl = f >= kHP && f <= kLP;
    const double x = printX(f), y = printY(f), width = keyControl ? 108. : 86.;
    const bool lit = hover && printAt(mouseX, mouseY) == f;
    const bool accented = f == kThreshold || f == kOutput;
    const int ink = edit ? kMilk : lit || drag == f || accented ? kPaint : kInk;
    if (edit || lit) {
        g.fillStyle(edit ? kSelected : kPaper);
        g.fillRoundRect(x - width * .5, y - 12, width, 24, 4);
    }
    if (edit && !entry.empty()) {
        entry.draw(g, x, y, entry.length > 6 ? 11.0 : 13.0, kMilk);
        return;
    }
    const double v = param.value();
    const char* label = param.text();
    if (f == kRatio) label = format("%.2f:1", v);
    if (f == kAttack || f == kRelease || f == kHold)
        label = v < 1.0 && v > 0.0 ? format("%.3f ms", v)
                : v < 100.0        ? format("%.1f ms", v)
                                   : format("%.0f ms", v);
    if (f == kHP && v <= 20.0) label = "HP open";
    if (f == kLP && v >= 22000.0) label = "LP open";
    if ((f == kHP || f == kLP) && v > 20.0 && v < 22000.0)
        label = v >= 1000.0 ? format("%.2f kHz", v * .001) : format("%.0f Hz", v);
    if (f == kLink && !available(f)) label = "—";
    if (f == kTone) label = format("%+.1f dB", v);
    if (isPercent(f) && available(f)) label = format("%.1f %%", 100.0 * v);
    digits(g, label, x, y, keyControl ? 12.5 : 14., ink, TextAlign::Center);
}

void rotary(Canvas& g, int f) const {
    const Array<const char*, 15> labels = {"THRESHOLD", "RATIO",   "KNEE",   "RANGE", "ATTACK",
                                           "HOLD",      "RELEASE", "MEMORY", "MIX",   "OUTPUT",
                                           "",          "",        "",       "RMS",   "LINK"};
    const bool red = f == kThreshold || f == kOutput;
    const double x = arcX(f), y = arcY(f);
    const double v = knob(f).normalized();
    const bool hot = drag == f || (hover && dialAt(mouseX, mouseY) == f);
    const int accent = red || hot ? kPaint : kInk;
    caption(g, labels[f - 1], x, y - 49, 11.25, accent, TextAlign::Center);
    g.lineCap(LineCap::Round);
    for (int i = 0; i <= 24; ++i) {
        const double a = (.75 + 1.5 * i / 24.) * pi;
        const double end = i % 6 ? 36.0 : 39.0;
        line(g, x + 34. * cos(a), y + 34. * sin(a), x + end * cos(a), y + end * sin(a),
             i % 6 ? 1.0 : 1.4, i % 6 ? 0x647276 : kSub);
    }
    g.setStroke(0x465255, 3.);
    g.dialArc(x, y, 30., 1., 0.);
    g.setStroke(red ? kPaint : hot ? 0x9de3ef : 0x78b9c6, 3.);
    const double a = g.dialArc(x, y, 30., v, f == kOutput ? .5 : 0.);
    g.fillStyle(0x14191c);
    g.fillCircle(x + .6, y + 3., 26.);
    g.linearGradient(x, y - 26, x, y + 26, red ? 0xd87154 : 0x51585a, red ? 0x752612 : 0x0d1012);
    g.fillCircle(x, y, 26.);
    for (int i = 0; i < 48; ++i) {
        const double angle = i * pi / 24.;
        line(g, x + 23. * cos(angle), y + 23. * sin(angle), x + 25. * cos(angle),
             y + 25. * sin(angle), 1.25, red ? 0x8e3522 : 0x202426);
    }
    g.linearGradient(x - 12, y - 22, x + 8, y + 22, red ? 0xe37753 : 0x6b7678,
                     red ? 0xad3722 : 0x303739);
    g.fillCircle(x, y - 1.2, 22.5);
    g.setStroke(red ? 0xf69072 : 0x9ca7a9, 1.1);
    g.strokeArc(x, y - 1.2, 22., 1.12 * pi, 1.82 * pi);
    line(g, x + 10 * cos(a), y - 1.2 + 10 * sin(a), x + 21 * cos(a), y - 1.2 + 21 * sin(a), 3.,
         kMilk);
    valueBox(g, f);
}
#include "footer.h"

void draw(Canvas& g) {
    if (!frozen) snapshot();
    g.linearGradient(0, 0, 0, 646, 0x2a3438, 0x212629);
    g.fillRect(0, 0, 1016, 646);
    brand(g);
    switches(g);
    g.fillStyle(0x465155);
    g.fillRoundRect(14, 55, 988, 267, 9);
    g.fillStyle(kDark);
    g.fillRoundRect(14, 53, 988, 267, 9);
    g.fillStyle(kFace);
    g.fillRoundRect(17, 56, 982, 261, 6);
    g.lineJoin(LineJoin::Round);
    g.lineCap(LineCap::Butt);
    transfer(g);
    history(g);
    meters(g);
    line(g, 406, 339, 406, 456, 1., kRule);
    line(g, 800, 339, 800, 456, 1., kRule);
    for (int i = 1; i <= 10; ++i) rotary(g, i);
    line(g, 18, 471, 998, 471, 1., kRule);
    auxiliary(g);
    g.fillStyle(0x161d20);
    g.fillRect(0, 619, 1016, 27);
    g.align(TextAlign::Center, TextBaseline::Middle);
    g.fillStyle(0xaec0c3);
    g.font(12.);
    hint(g);
}
