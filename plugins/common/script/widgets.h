// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// The parts the stock effects' editors draw alike: the name over the header's
// meters, buttons, knobs, sliders and their values. Included in a script's
// namespace, after a palette.

// The plugin's name, and what it is a little after it. Returns where that ends.
double title(Canvas& g, const char* name, const char* what, double x, double y = 37.0,
             double gap = 8.0) {
    g.fillStyle(Theme::text);
    g.serifFont(23);
    g.align(TextAlign::Left, TextBaseline::Alphabetic);
    g.fillText(name, x, y);
    const double at = x + gap + g.measureText(name);
    g.fillStyle(Theme::textMuted);
    g.serifItalicFont(13);
    g.fillText(what, at, y);
    const double end = at + g.measureText(what);
    g.textBaseline(TextBaseline::Middle);
    return end;
}

// A stereo meter of the header's, its name before it.
void drawLevel(Canvas& g, double x, double y, double w, double left, double right,
               const char* name) {
    g.label(name, x - 8, y + 4, TextAlign::Right);
    g.stereoMeter(x, y, w, left, right, kInk, kMeterLow, kMeterHigh);
}

// A round-ended button, filled with its colour while lit.
void pill(Canvas& g, double x, double y, double w, double h, const char* text, bool lit, int colour,
          bool hot, double size = 9.5) {
    g.buttonFace(x, y, w, h, h * 0.5, lit ? colour : (hot ? kRaisedHot : Theme::raised), !lit,
                 lit ? kInk : Theme::textMuted, size);
    g.fillText(text, x + w * 0.5, y + h * 0.5 + 0.5);
}

// A pill that dims while its setting does not apply.
void optionalPill(Canvas& g, double x, double y, double w, double h, const char* text, bool lit,
                  int colour, bool enabled) {
    g.globalAlpha(enabled ? 1.0 : 0.35);
    pill(g, x, y, w, h, text, lit, colour, false);
    g.globalAlpha(1.0);
}

// A knob: an arc from 7 to 5 o'clock, lit between two positions on it, 0 to
// 1: from `from` (0.5 for a bipolar knob) to its value. The arc is heavier
// past the radius `large`; the pointer starts `inset` in from it.
void dial(Canvas& g, double x, double y, double r, double value, double from, int colour, bool hot,
          double large = 34.0, double inset = 16.0) {
    const double start = 0.75 * pi, sweep = 1.5 * pi;
    g.lineCap(LineCap::Round);
    g.setStroke(kInk, r > large ? 6 : 5);
    g.strokeArc(x, y, r, start, start + sweep);
    g.setStroke(colour, r > large ? 4.5 : 3.5);
    const double at = g.dialArc(x, y, r, value, from);
    g.radialGradient(x, y - r * 0.25, 2, r - 4, hot ? kKnobHot : kKnobLight, kKnobDark);
    g.fillCircle(x, y, r - 7);
    g.setStroke(Theme::text, 2);
    g.strokeLine(x + cos(at) * (r - inset), y + sin(at) * (r - inset), x + cos(at) * (r - 9),
                 y + sin(at) * (r - 9));
}

// A small horizontal slider: a track lit to the value and a round thumb.
void slider(Canvas& g, double x, double y, double w, double value, int colour) {
    g.fillStyle(kInk);
    g.fillRoundRect(x, y - 3, w, 6, 3);
    const double at = x + w * clamp(value, 0.0, 1.0);
    g.fillStyle(colour);
    g.globalAlpha(0.85);
    g.fillRoundRect(x, y - 3, at - x, 6, 3);
    g.globalAlpha(1.0);
    g.radialGradient(at, y - 2, 1, 7, 0x6B5B4C, kKnobDark);
    g.fillCircle(at, y, 6.5);
    g.setStroke(Theme::text, 1.2);
    g.strokeCircle(at, y, 6.5);
}

// The style of a value under its knob.
void valueStyle(Canvas& g, double size = 10.5) {
    g.fillStyle(Theme::text);
    g.monoFont(size);
    g.align(TextAlign::Center, TextBaseline::Middle);
}

// A signed level; one that rounds to nothing reads 0.0, not -0.0 or +0.0.
void fillDb(Canvas& g, double db, double x, double y) {
    if (abs(db) < 0.05)
        g.fillText("0.0 dB", x, y);
    else
        g.fillText(format("%+.1f dB", db), x, y);
}

void fillHz(Canvas& g, double hz, double x, double y) {
    if (hz < 100.0)
        g.fillText(format("%.1f Hz", hz), x, y);
    else if (hz < 1000.0)
        g.fillText(format("%.0f Hz", hz), x, y);
    else
        g.fillText(format("%.1f kHz", hz * 0.001), x, y);
}

void fillMs(Canvas& g, double ms, double x, double y) {
    if (ms < 1.0)
        g.fillText(format("%.2f ms", ms), x, y);
    else if (ms < 10.0)
        g.fillText(format("%.1f ms", ms), x, y);
    else if (ms < 1000.0)
        g.fillText(format("%.0f ms", ms), x, y);
    else
        g.fillText(format("%.2f s", ms * 0.001), x, y);
}

void fillSeconds(Canvas& g, double s, double x, double y) {
    if (s < 1.0)
        g.fillText(format("%.0f ms", s * 1000.0), x, y);
    else if (s < 10.0)
        g.fillText(format("%.2f s", s), x, y);
    else
        g.fillText(format("%.1f s", s), x, y);
}
