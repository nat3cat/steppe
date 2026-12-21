// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

double finiteSample(double x) { return isFinite(x) ? x : 0.0; }

// Move a numerator's zeros independently of a resonant denominator.
// Reversing the middle term reflects the zeros across the unit circle,
// changing the phase while leaving the magnitude response intact.
struct Pair {
    double priorLoss = 0.0;
    double u = 0.0, v = 0.0;
    double notch = 0.0, center = 0.0;

    void tick(double x, double g, double z, double loss) {
        // Widening the band increases its output multiplier. Rescale
        // the ringing state about the DC equilibrium (0, x) so a sudden
        // Q drop cannot turn stored resonance into a much louder pulse.
        if (priorLoss > 0.0 && loss > priorLoss) {
            const double scale = priorLoss / loss;
            u *= scale;
            v = x + (v - x) * scale;
        }
        priorLoss = loss;
        const double band = (u + g * (x - v)) / (1.0 + g * (g + loss));
        const double low = v + g * band;
        const double high = x - low - loss * band;
        u = 2.0 * band - u;
        v += 2.0 * g * band;
        // Anchor the louder of DC and Nyquist at unity. Moving a zero
        // several octaves cannot raise an entire shelf by tens of dB.
        const double largest = max(g, z);
        const double a = g / largest, b = z / largest;
        notch = a * a * high + b * b * low;
        center = a * b * loss * band;
    }
};

struct Poles : Module {
    static constexpr ModuleInfo info = {
        .name = "Pole & Zero",
        .id = "com.suppleaudio.rack.poles",
        .vendor = "Supple Audio",
        .description = "Place a dip beside a resonance and take two versions with different phase.",
        .tags = {"filter", "eq", "notch", "allpass"}};

    Param pole = frequency("Pole", 16, 18000, 900)
                     .smoothed(6)
                     .help("Resonance in Hz. Drag across the top of the chart.");
    Param zero = frequency("Zero", 16, 18000, 1250)
                     .smoothed(6)
                     .help("Dip in Hz. Drag across the bottom of the chart.");
    Param q = continuous("Q", 0.25, 32, 1)
                  .curved(Curve::Log)
                  .smoothed(6)
                  .help("Higher Q gives a narrower resonance at Pole.");
    Param fill =
        percent("Fill", 40)
            .smoothed(6)
            .help("Zero keeps a deep null. At 100% with Pole and Zero equal, Out passes In.");
    Param trim = decibels("Trim", -30, 12, 0).smoothed(6).help("Level of all three outputs in dB.");

    Input in = audioIn("In").help("Signal to colour.");
    Input pitch = pitchIn("Pitch").help("Shift both frequencies by one octave per unit.");
    Output out = audioOut("Out").help("The response shown, with Fill applied.");
    Output reverse = audioOut("Reverse").help(
        "Same spectrum, different phase. All-pass with equal frequencies and full Fill.");
    Output null = audioOut("Null").help(
        "The deepest notch at Zero regardless of Fill. Half the sum of Out and Reverse.");

    Array<Pair, 16> pairs;
    Shared<double> rate;

    void process(int frames) {
        const double sr = sampleRate();
        rate.set(sr);
        for (int c = 0; c < channels(); ++c) {
            Pair& v = pairs[c];
            for (int i = 0; i < frames; ++i) {
                const double scale = exp2(clamp(finiteSample(pitch[c][i]), -16.0, 16.0)) / sr;
                const double g = tan(pi * clamp(pole.at(i, c) * scale, 8.0 / sr, 0.45));
                const double z = tan(pi * clamp(zero.at(i, c) * scale, 8.0 / sr, 0.45));
                v.tick(finiteSample(in[c][i]), g, z, 1.0 / q.at(i, c));
                const double volume = dbToGain(trim.at(i, c));
                const double a = volume * v.notch;
                const double b = volume * v.center * fill.at(i, c);
                out[c][i] = a + b;
                reverse[c][i] = a - b;
                null[c][i] = a;
            }
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Phase pair").set(pole, 700).set(zero, 700).set(fill, 100);
        p.add("Thin edge").set(pole, 3100).set(zero, 1300).set(q, 2.2).set(fill, 12).set(trim, -5);
        p.add("Soft hollow").set(pole, 420).set(zero, 920).set(q, 1.25).set(fill, 0).set(trim, -3);
    }

    void panel(Panel& p) {
        p.size(260, 282);
        p.display(8, 32, 244, 120);
        p.knob(pole, 30, 180);
        p.knob(zero, 80, 180);
        p.knob(q, 130, 180);
        p.knob(fill, 180, 180);
        p.knob(trim, 230, 180);
        p.input(in, 30, 246);
        p.input(pitch, 80, 246);
        p.output(out, 130, 246);
        p.output(reverse, 180, 246);
        p.output(null, 230, 246);
    }

    double plotRate() { return rate.get() > 0.0 ? rate.get() : 48000.0; }

    void draw(Canvas& g) {
        const double sr = plotRate();
        const double top = min(18000.0, 0.45 * sr);
        const double a = tan(pi * min(pole.value(), top) / sr);
        const double b = tan(pi * min(zero.value(), top) / sr);
        const double scale = a / max(a, b);
        const double loss = 1.0 / q.value();
        const double px = hzToX(min(pole.value(), top), 16, top, 20, 220);
        const double zx = hzToX(min(zero.value(), top), 16, top, 20, 220);
        g.shadedWell(8, 32, 244, 120, Theme::ground, Theme::recess);
        g.setStroke(Theme::line, 1);
        for (int d = -36; d <= 18; d += 9) {
            const double y = dbToY(d, -36, 18, 44, 82);
            g.strokeLine(20, y, 240, y);
        }
        g.monoFont(9);
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.fillStyle(Theme::textMuted);
        for (int f = 100; f <= 10000; f *= 10) {
            if (f > top) break;
            const double x = hzToX(f, 16, top, 20, 220);
            g.strokeLine(x, 44, x, 126);
            g.fillText(format("%d", f), x, 141);
        }
        g.setStroke(Theme::lineLit, 1);
        g.strokeLine(20, dbToY(0, -36, 18, 44, 82), 240, dbToY(0, -36, 18, 44, 82));
        g.beginPath();
        for (int j = 0; j <= 220; ++j) {
            const double hz = xToHz(20 + j, 16, top, 20, 220);
            const double w = tan(pi * hz / sr);
            const double num = hypot(b * b - w * w, w * b * loss * fill.value());
            const double den = hypot(a * a - w * w, w * a * loss);
            const double db = gainToDb(scale * scale * num / den) + trim.value();
            const double y = dbToY(clamp(db, -36.0, 18.0), -36, 18, 44, 82);
            if (j == 0)
                g.moveTo(20, y);
            else
                g.lineTo(20 + j, y);
        }
        g.setStroke(Theme::text, 1.8);
        g.stroke();
        g.setStroke(Theme::accent, 1);
        g.strokeLine(px, 44, px, 126);
        g.fillStyle(Theme::accent);
        g.fillCircle(px, 44, 4);
        g.setStroke(Theme::accent2, 1);
        g.strokeLine(zx, 44, zx, 126);
        g.strokeCircle(zx, 126, 4);
    }

    int selected = 0;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Release) selected = 0;
        if (p.action() == PointerAction::Press && p.over(8, 32, 244, 120)) {
            selected = p.y() < 85.0 ? 1 : 2;
            if (p.doubleClick()) {
                if (selected == 1)
                    pole.reset();
                else
                    zero.reset();
                selected = 0;
            }
        }
        if (selected != 0 &&
            (p.action() == PointerAction::Press || p.action() == PointerAction::Drag)) {
            const double top = min(18000.0, 0.45 * plotRate());
            const double hz = xToHz(clamp(p.x(), 20.0, 240.0), 16, top, 20, 220);
            if (selected == 1)
                pole.edit(hz);
            else
                zero.edit(hz);
        }
    }
};
