// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// A monotone cubic between each pair of points. Adjacent secants of
// opposite sign give a level tangent at a turn. Otherwise their harmonic
// mean keeps the curve inside the two values, even on very steep edits.
double tangent(double left, double right) {
    return left * right > 0.0 ? 2.0 * left * right / (left + right) : 0.0;
}

struct Segment {
    double a = 0.0, b = 0.0, c = 0.0, d = 0.0;

    void fit(double before, double start, double end, double after, double smooth) {
        const double rise = end - start;
        const double m = lerp(rise, tangent(start - before, rise), smooth);
        const double n = lerp(rise, tangent(rise, after - end), smooth);
        a = start;
        b = m;
        c = 3.0 * rise - 2.0 * m - n;
        d = m + n - 2.0 * rise;
    }

    double value(double t) { return a + t * (b + t * (c + t * d)); }
    double derivative(double t) { return b + t * (2.0 * c + t * 3.0 * d); }
};

struct DrawCurve : Module {
    static constexpr ModuleInfo info = {
        .name = "Draw Curve",
        .id = "com.suppleaudio.rack.curve",
        .vendor = "Supple Audio",
        .description =
            "Draw a transfer curve for audio or CV and take its local slope as a signal.",
        .tags = {"shaper", "distortion", "curve", "waveshaper"}};

    Param p1 = continuous("-1", -1, 1, -0.94)
                   .smoothed(5)
                   .in("Points")
                   .help(
                       "Output at -1 or below. Drag across the graph to paint. Shift adjusts a "
                       "single point.");
    Param p2 = continuous("-2/3", -1, 1, -0.84)
                   .smoothed(5)
                   .in("Points")
                   .help("Output at minus two thirds.");
    Param p3 = continuous("-1/3", -1, 1, -0.54)
                   .smoothed(5)
                   .in("Points")
                   .help("Output at minus one third.");
    Param p4 = continuous("Zero", -1, 1, 0)
                   .smoothed(5)
                   .in("Points")
                   .help("Output at silence. Move off zero to add a DC offset.");
    Param p5 =
        continuous("+1/3", -1, 1, 0.54).smoothed(5).in("Points").help("Output at one third.");
    Param p6 =
        continuous("+2/3", -1, 1, 0.84).smoothed(5).in("Points").help("Output at two thirds.");
    Param p7 = continuous("+1", -1, 1, 0.94)
                   .smoothed(5)
                   .in("Points")
                   .help("Output at 1 or above. Double-click a point on the graph to restore it.");
    Param drive =
        decibels("Drive", -24, 24, 0)
            .smoothed(5)
            .in("Shape")
            .help("Gain in dB before the curve. The outermost points hold beyond the ends.");
    Param smooth = percent("Smooth", 100)
                       .smoothed(5)
                       .in("Shape")
                       .help("Fade from straight lines to smooth bends without overshoot.");

    Input in =
        audioIn("In").help("Audio or a bipolar control signal. Left to right spans -1 to 1.");
    Output out = audioOut("Out").help("The curve height at the driven input.");
    Output slope = cvOut("Slope").help(
        "Slope at the driven input, limited to -1 to 1. Flat outside the graph.");

    Shared<double> cursor;
    Shared<bool> played;

    const Param& node(int j) {
        if (j == 0) return p1;
        if (j == 1) return p2;
        if (j == 2) return p3;
        if (j == 3) return p4;
        if (j == 4) return p5;
        if (j == 5) return p6;
        return p7;
    }

    void process(int frames) {
        for (int c = 0; c < channels(); ++c)
            for (int i = 0; i < frames; ++i) {
                const double raw = in[c][i];
                const double x = isFinite(raw) ? raw * dbToGain(drive.at(i, c)) : 0.0;
                const double pos = 3.0 * (clamp(x, -1.0, 1.0) + 1.0);
                const int j = min(floorToInt(pos), 5);
                const double left = node(j).at(i, c);
                const double right = node(j + 1).at(i, c);
                const double before = j == 0 ? 2.0 * left - right : node(j - 1).at(i, c);
                const double after = j == 5 ? 2.0 * right - left : node(j + 2).at(i, c);
                Segment segment;
                segment.fit(before, left, right, after, smooth.at(i, c));
                out[c][i] = segment.value(pos - j);
                slope[c][i] =
                    abs(x) > 1.0 ? 0.0 : clamp(3.0 * segment.derivative(pos - j), -1.0, 1.0);
                if (c == 0 && i == frames - 1) cursor.set(pos);
            }
        played.set(true);
    }

    void factoryPatches(Patches& p) {
        p.add("Straight")
            .set(p1, -1)
            .set(p2, -0.6666666666666666)
            .set(p3, -0.3333333333333333)
            .set(p5, 0.3333333333333333)
            .set(p6, 0.6666666666666666)
            .set(p7, 1);
        p.add("Inside out")
            .set(p1, 0.42)
            .set(p2, -0.44)
            .set(p3, -1)
            .set(p5, 1)
            .set(p6, 0.44)
            .set(p7, -0.42);
        p.add("Octave up")
            .set(p1, 1)
            .set(p2, 0.72)
            .set(p3, 0.26)
            .set(p5, 0.26)
            .set(p6, 0.72)
            .set(p7, 1);
        p.add("Broken edge")
            .set(p1, -0.1)
            .set(p2, -1)
            .set(p3, -0.18)
            .set(p5, 0.8)
            .set(p6, 0.2)
            .set(p7, 0.75)
            .set(smooth, 20);
    }

    void panel(Panel& p) {
        p.size(336, 322);
        p.display(8, 32, 320, 156);
        for (int j = 0; j < 7; ++j) p.knob(node(j), 30 + j * 46, 212, 24);
        p.input(in, 30, 278);
        p.knob(drive, 99, 273);
        p.knob(smooth, 168, 273);
        p.output(out, 260, 278);
        p.output(slope, 306, 278);
    }

    int held = -1;
    double lastX = 0, lastHeight = 0;

    void draw(Canvas& g) {
        g.shadedWell(8, 32, 320, 156, Theme::ground, Theme::recess);
        for (int j = 0; j < 7; ++j) {
            g.setStroke(j == 3 ? Theme::lineLit : Theme::line, 1);
            g.strokeLine(30 + j * 46, 44, 30 + j * 46, 176);
            g.strokeLine(30, 44 + j * 22, 306, 44 + j * 22);
        }
        g.setStroke(Theme::textFaint, 1);
        g.strokeLine(30, 176, 306, 44);
        g.monoFont(9);
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.fillStyle(Theme::textMuted);
        g.fillText("+1", 18, 44);
        g.fillText("0", 18, 110);
        g.fillText("-1", 18, 176);
        const double pos = cursor.get();
        double mark = 0.0;
        g.beginPath();
        g.moveTo(30, 110.0 - 66.0 * p1.value());
        for (int j = 0; j < 6; ++j) {
            const double left = node(j).value(), right = node(j + 1).value();
            const double before = j == 0 ? 2.0 * left - right : node(j - 1).value();
            const double after = j == 5 ? 2.0 * right - left : node(j + 2).value();
            Segment segment;
            segment.fit(before, left, right, after, smooth.value());
            if (pos >= j && pos <= j + 1) mark = segment.value(pos - j);
            for (int k = 1; k <= 24; ++k) {
                const double t = k / 24.0;
                g.lineTo(30.0 + 46.0 * (j + t), 110.0 - 66.0 * segment.value(t));
            }
        }
        g.setStroke(Theme::accent, 2);
        g.stroke();
        for (int j = 0; j < 7; ++j) {
            const double y = 110.0 - 66.0 * node(j).value();
            g.fillStyle(j == held ? Theme::text : Theme::recess);
            g.fillCircle(30 + j * 46, y, 4);
            g.setStroke(Theme::accent, 2);
            g.strokeCircle(30 + j * 46, y, 4);
        }
        if (played.get()) {
            const double x = 30.0 + 46.0 * pos;
            g.setStroke(Theme::accent2, 1);
            g.strokeLine(x, 110, x, 110.0 - 66.0 * mark);
            g.fillStyle(Theme::accent2);
            g.fillCircle(x, 110.0 - 66.0 * mark, 3);
        }
    }

    void pointer(const Pointer& p) {
        const double x = clamp((p.x() - 30.0) / 46.0, 0.0, 6.0);
        const int j = roundToInt(x);
        const double y = clamp((110.0 - p.y()) / 66.0, -1.0, 1.0);
        if (p.action() == PointerAction::Press && p.over(8, 32, 320, 156)) {
            if (p.doubleClick()) {
                node(j).reset();
                held = -1;
            } else {
                held = j;
                lastX = x;
                lastHeight = p.shift() ? node(j).value() : y;
                if (!p.shift()) node(j).edit(y);
            }
        }
        if (p.action() == PointerAction::Drag && held >= 0) {
            if (p.shift()) {
                lastHeight = clamp(node(held).value() - p.dy() / 400.0, -1.0, 1.0);
                node(held).edit(lastHeight);
                lastX = held;
            } else {
                if (j == held) {
                    node(j).edit(y);
                } else {
                    for (int k = 0; k < 7; ++k) {
                        const double t = (k - lastX) / (x - lastX);
                        if (t > 0.0 && t <= 1.0)
                            node(k).edit(lerp(lastHeight, y, t));
                        else if (k == j)
                            node(k).edit(y);
                    }
                }
                lastHeight = y;
                lastX = x;
                held = j;
            }
        }
        if (p.action() == PointerAction::Release) held = -1;
    }
};
