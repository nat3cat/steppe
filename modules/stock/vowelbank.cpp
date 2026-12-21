// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

double finiteSample(double x) { return isFinite(x) ? x : 0.0; }

struct Formant {
    double priorLoss = 0.0;
    double a = 0.0, b = 0.0;

    double run(double x, double ratio, double loss) {
        // Widening the band increases its output multiplier. Rescale
        // the ringing state about the DC equilibrium (0, x) so a sudden
        // Q drop cannot turn stored resonance into a much louder pulse.
        if (priorLoss > 0.0 && loss > priorLoss) {
            const double scale = priorLoss / loss;
            a *= scale;
            b = x + (b - x) * scale;
        }
        priorLoss = loss;
        const double g = tan(pi * min(ratio, 0.45));
        const double band = (a + g * (x - b)) / (1.0 + g * (g + loss));
        a = 2.0 * band - a;
        b += 2.0 * g * band;
        return band * loss;
    }
};

struct VowelBank : Module {
    static constexpr ModuleInfo info = {
        .name = "Vowel Plane",
        .id = "com.suppleaudio.rack.vowelbank",
        .vendor = "Supple Audio",
        .description = "Move through vowel sounds with two controls and three tunable formants.",
        .tags = {"filter", "vowel", "formant", "voice"}};

    Param front =
        percent("Front", 36)
            .smoothed(12)
            .help("Tongue position from back to front. Sweep from Oo to Ee with Open low.");
    Param open = percent("Open", 78)
                     .smoothed(12)
                     .help("Jaw opening. Drag down on the vowel chart to raise the first formant.");
    Param shift = semitones("Shift", -12, 12, 0)
                      .smoothed(10)
                      .help("Transpose the entire vocal shape in semitones.");
    Param focus = continuous("Focus", 1, 20, 5)
                      .curved(Curve::Log)
                      .smoothed(8)
                      .help("First formant Q. Raise it to narrow all three resonances.");

    Input in = audioIn("In").help("A bright oscillator, chord or noise to shape.");
    Input breath =
        audioIn("Breath").help("Optional separate source for the third formant. Follows In.");
    Input pitch = pitchIn("Pitch").help("Move the formants together, one octave per unit.");
    Output out = audioOut("Vowel").help("A blend of the three resonances.");
    Output first = audioOut("F1").help("Lowest peak, set mainly by Open.");
    Output second = audioOut("F2").help("Middle peak, set mainly by Front.");
    Output third = audioOut("F3").help("Upper resonance from Breath or In.");

    Array<Formant, 16> low, middle, high;
    Shared<double> moveX, moveY;

    void process(int frames) {
        const double sr = sampleRate();
        const bool air = breath.connected();
        for (int c = 0; c < channels(); ++c)
            for (int i = 0; i < frames; ++i) {
                const double u = front.at(i, c), v = open.at(i, c);
                // The first two peaks approach one another for open back
                // vowels. The third follows its own, shallower path.
                const double f1 = lerp(300.0 - 25.0 * u, 780.0 + 50.0 * u, v);
                const double f2 = lerp(820.0 + 320.0 * v, 2300.0 - 620.0 * v, u);
                const double f3 = lerp(2260.0 + 180.0 * v, 3080.0 - 140.0 * v, u);
                const double oct = finiteSample(pitch[c][i]) + shift.at(i, c) / 12.0;
                const double scale = exp2(clamp(oct, -5.0, 5.0)) / sr;
                const double loss = 1.0 / focus.at(i, c);
                const double x = finiteSample(in[c][i]);
                const double a = low[c].run(x, f1 * scale, loss);
                const double b = middle[c].run(x, f2 * scale, loss / 1.6);
                const double d =
                    high[c].run(air ? finiteSample(breath[c][i]) : x, f3 * scale, loss / 2.2);
                first[c][i] = a;
                second[c][i] = b;
                third[c][i] = d;
                out[c][i] = 0.72 * a + 0.62 * b + 0.4 * d;
            }
        moveX.set(front.at(frames - 1, 0) - front.value());
        moveY.set(open.at(frames - 1, 0) - open.value());
    }

    void factoryPatches(Patches& p) {
        p.add("Oo").set(front, 0).set(open, 0).set(focus, 4.2);
        p.add("Ee").set(front, 100).set(open, 0);
        p.add("Open Ah").set(front, 8).set(open, 100).set(focus, 3.5);
        p.add("Small choir").set(front, 82).set(open, 50).set(shift, 5).set(focus, 7.5);
    }

    void panel(Panel& p) {
        p.size(280, 286);
        p.display(8, 32, 264, 124);
        p.knob(front, 38, 184);
        p.knob(open, 106, 184);
        p.knob(shift, 174, 184);
        p.knob(focus, 242, 184);
        p.input(in, 22, 250);
        p.input(breath, 60, 250);
        p.input(pitch, 98, 250);
        p.output(out, 144, 250);
        p.output(first, 182, 250);
        p.output(second, 220, 250);
        p.output(third, 258, 250);
    }

    void draw(Canvas& g) {
        g.shadedWell(8, 32, 264, 124, Theme::ground, Theme::recess);
        g.setStroke(Theme::line, 1);
        for (int j = 0; j <= 4; ++j) {
            g.strokeLine(48 + 46 * j, 48, 48 + 46 * j, 140);
            g.strokeLine(48, 48 + 23 * j, 232, 48 + 23 * j);
        }
        g.align(TextAlign::Center, TextBaseline::Middle);
        g.boldFont(11);
        g.fillStyle(Theme::textMuted);
        g.fillText("Oo", 27, 48);
        g.fillText("Oh", 27, 94);
        g.fillText("Ah", 27, 140);
        g.fillText("Ee", 253, 48);
        g.fillText("Eh", 253, 94);
        g.fillText("Ae", 253, 140);
        const double x = 48.0 + 184.0 * front.value();
        const double y = 48.0 + 92.0 * open.value();
        const double liveX = 48.0 + 184.0 * clamp(front.value() + moveX.get(), 0.0, 1.0);
        const double liveY = 48.0 + 92.0 * clamp(open.value() + moveY.get(), 0.0, 1.0);
        g.setStroke(Theme::lineLit, 1);
        g.strokeLine(48, liveY, 232, liveY);
        g.strokeLine(liveX, 48, liveX, 140);
        g.setStroke(Theme::accent, 2);
        g.strokeCircle(x, y, 7);
        g.fillStyle(Theme::accent2);
        g.fillCircle(liveX, liveY, 4);
    }

    bool dragging = false;
    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Release) dragging = false;
        if (p.action() == PointerAction::Press && p.over(8, 32, 264, 124)) {
            dragging = !p.doubleClick();
            if (!dragging) {
                front.reset();
                open.reset();
            }
        }
        if (dragging && (p.action() == PointerAction::Press || p.action() == PointerAction::Drag)) {
            front.editNormalized(clamp((p.x() - 48.0) / 184.0, 0.0, 1.0));
            open.editNormalized(clamp((p.y() - 48.0) / 92.0, 0.0, 1.0));
        }
    }
};
