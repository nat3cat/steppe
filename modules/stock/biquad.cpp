// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// A normalized two-stage lattice. Each stage is an orthogonal map, so
// stored energy plus the all-pass output equals old energy plus input
// energy even when the coefficients change every sample. For fixed
// coefficients the states p,q have transfer functions
//   g1*g2 * z^-1 / D,   g2 * (k1*z^-1 + z^-2) / D,
// D = 1 + k1*(1+k2)*z^-1 + k2*z^-2. Take a linear combination with x
// to recover the requested numerator without putting it in the loop.
struct Section {
    Trigger clear;
    double p = 0.0, q = 0.0;
    double k1 = 0.0, k2 = 0.0;
    bool limited = false;

    void denominator(double a1, double a2) {
        k2 = clamp(a2, -0.99999, 0.99999);
        const double k = a1 / (1.0 + k2);
        k1 = clamp(k, -0.99999999, 0.99999999);
        limited = k2 != a2 || k != k1;
    }
};

struct BiquadSection : Module {
    static constexpr ModuleInfo info = {.name = "Biquad",
                                        .id = "com.suppleaudio.rack.biquad",
                                        .vendor = "Supple Audio",
                                        .description =
                                            "Set five coefficients, move the feedback pair inside "
                                            "its triangle and tap an all-pass.",
                                        .tags = {"filter", "iir", "allpass", "math"}};

    Param b0 =
        continuous("b0", -4, 4, 0.0625)
            .smoothed(5)
            .in("Numerator")
            .help("Current input coefficient. Divide all coefficients by a0 before entering them.");
    Param b1 = continuous("b1", -4, 4, 0)
                   .smoothed(5)
                   .in("Numerator")
                   .help("First delayed input coefficient.");
    Param b2 = continuous("b2", -4, 4, 0)
                   .smoothed(5)
                   .in("Numerator")
                   .help("Second delayed input coefficient.");
    Param a1 =
        continuous("a1", -2, 2, -1.5)
            .smoothed(5)
            .in("Denominator")
            .help(
                "First denominator term, subtracted in the recursion. Drag the dot left or right.");
    Param a2 =
        continuous("a2", -1, 1, 0.5625)
            .smoothed(5)
            .in("Denominator")
            .help("Second denominator term, subtracted in the recursion. Drag the dot up or down.");
    Param trim = decibels("Trim", -60, 12, 0)
                     .smoothed(6)
                     .help(
                         "Out level in dB. Lower this before exploring high resonances near the "
                         "triangle edges.");
    Input in =
        audioIn("In").help("Audio or CV. Coefficients are relative to the project sample rate.");
    Input reset =
        gateIn("Clear").help("A rise clears delay memory before processing the new sample.");
    Output out = audioOut("Out").help(
        "Filtered signal after Trim. Guard limits the output to plus or minus eight.");
    Output phase = audioOut("Allpass").help(
        "Reversed denominator over itself. Fixed settings shift phase at unity magnitude.");
    Output guard = gateOut("Guard").help(
        "High when the denominator needs stabilizing or either output exceeds eight.");

    Array<Section, 16> sections;
    Shared<double> rate;
    void process(int frames) {
        rate.set(sampleRate());
        for (int c = 0; c < channels(); ++c) {
            auto& s = sections[c];
            for (int i = 0; i < frames; ++i) {
                if (s.clear.rose(reset[c][i])) {
                    s.p = 0.0;
                    s.q = 0.0;
                }
                s.denominator(a1.at(i, c), a2.at(i, c));
                const double g1 = sqrt(1.0 - s.k1 * s.k1);
                const double g2 = sqrt(1.0 - s.k2 * s.k2);
                const double v = in[c][i];
                const double x = isFinite(v) ? clamp(v, -64.0, 64.0) : 0.0;
                const double direct = b0.at(i, c);
                const double end = b2.at(i, c);
                const double left = (b1.at(i, c) - s.k1 * (direct + end)) / (g1 * g2);
                const double right = (end - direct * s.k2) / g2;
                const double y = (direct * x + left * s.p + right * s.q) * dbToGain(trim.at(i, c));
                const double ap = s.k2 * x + g2 * s.q;
                const double w = g2 * x - s.k2 * s.q;
                s.q = s.k1 * w + g1 * s.p;
                s.p = g1 * w - s.k1 * s.p;
                out[c][i] = clamp(y, -8.0, 8.0);
                phase[c][i] = clamp(ap, -8.0, 8.0);
                guard[c][i] = s.limited || v != x || abs(y) > 8.0 || abs(ap) > 8.0 ? 1.0 : 0.0;
            }
        }
    }
    void factoryPatches(Patches& p) {
        p.add("DC block").set(b0, 0.9975).set(b1, -0.9975).set(a1, -0.995).set(a2, 0);
        p.add("Quarter-rate notch").set(b0, 0.94).set(b2, 0.94).set(a1, 0).set(a2, 0.88);
        p.add("Two-sample difference").set(b0, 0.5).set(b2, -0.5).set(a1, 0).set(a2, 0);
        p.add("Phase turn").set(b0, 0.8).set(b1, -1.3).set(b2, 1).set(a1, -1.3).set(a2, 0.8);
    }
    void panel(Panel& p) {
        p.size(312, 262);
        p.display(8, 32, 296, 104);
        p.knob(a1, 28, 165);
        p.knob(a2, 78, 165);
        p.knob(b0, 134, 165);
        p.knob(b1, 184, 165);
        p.knob(b2, 234, 165);
        p.knob(trim, 284, 165);
        p.input(in, 28, 226);
        p.input(reset, 78, 226);
        p.output(out, 184, 226);
        p.output(phase, 234, 226);
        p.output(guard, 284, 226);
    }
    // Multiply the polynomial by e^jw before taking its magnitude.
    double magnitude(double u, double v, double w, double cw, double sw) {
        return hypot((u + w) * cw + v, (u - w) * sw);
    }
    void draw(Canvas& g) {
        Section s;
        s.denominator(a1.value(), a2.value());
        const double first = s.k1 * (1.0 + s.k2);
        const double second = s.k2;
        g.fillStyle(Theme::recess);
        g.fillRoundRect(8, 32, 296, 104, 4);
        g.fillStyle(Theme::raised);
        g.beginPath();
        g.moveTo(16, 42);
        g.lineTo(116, 42);
        g.lineTo(66, 110);
        g.closePath();
        g.fill();
        g.setStroke(Theme::textMuted, 1);
        g.strokeLine(16, 76, 116, 76);
        g.strokeLine(66, 42, 66, 110);
        g.fillStyle(s.limited ? Theme::modulation : Theme::accent);
        g.fillCircle(66 + 25 * first, 76 - 34 * second, 4);
        g.setStroke(Theme::lineLit, 1);
        for (int k = 0; k <= 4; ++k) {
            g.strokeLine(128, 42 + 17 * k, 296, 42 + 17 * k);
            g.strokeLine(128 + 42 * k, 42, 128 + 42 * k, 110);
        }
        g.setStroke(Theme::textMuted, 1);
        g.strokeLine(128, 59, 296, 59);
        const double sr = rate.get() > 0 ? rate.get() : 48000.0;
        g.setStroke(Theme::accent, 1.6);
        g.beginPath();
        for (int k = 0; k <= 168; ++k) {
            const double angle = twoPi * xToHz(k, 10, sr * 0.5, 0, 168) / sr;
            const double co = cos(angle), si = sin(angle);
            const double num = magnitude(b0.value(), b1.value(), b2.value(), co, si);
            const double den = magnitude(1.0, first, second, co, si);
            const double db = gainToDb(num / max(den, 1.0e-15)) + trim.value();
            const double y = dbToY(clamp(db, -54.0, 18.0), -54, 18, 42, 68);
            if (k == 0)
                g.moveTo(128, y);
            else
                g.lineTo(128 + k, y);
        }
        g.stroke();
        g.fillStyle(Theme::textMuted);
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.monoFont(10);
        if (s.limited)
            g.fillText("Guard", 66, 123);
        else
            g.fillText("a1 / a2", 66, 123);
        g.align(TextAlign::Left, TextBaseline::Middle);
        g.fillText("10 Hz", 128, 123);
        g.align(TextAlign::Right, TextBaseline::Middle);
        g.fillText(format("%.1f kHz", sr / 2000.0), 296, 123);
    }
    bool dragging = false;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Press) {
            dragging = p.over(8, 32, 114, 104);
            if (dragging && p.doubleClick()) {
                a1.reset();
                a2.reset();
                dragging = false;
            }
        }
        if (dragging && (p.action() == PointerAction::Press || p.action() == PointerAction::Drag)) {
            const double second = clamp((76.0 - p.y()) / 34.0, -0.98, 0.98);
            const double edge = 0.995 * (1.0 + second);
            a2.edit(second);
            a1.edit(clamp((p.x() - 66.0) / 25.0, -edge, edge));
        }
        if (p.action() == PointerAction::Release) dragging = false;
    }
};
