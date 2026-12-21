// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Eight tones climb or descend a ladder of intervals. Each can return to
// the other end without a jump because its weight and slope vanish there.
double place(double travel, int j) {
    const double x = travel + j;
    return x - 8.0 * floor(x / 8.0) - 4.0;
}

double taper(double x, double focus) {
    const double a = 1.0 - x * x / 16.0;
    const double b = a * a;
    const double d = b * b;
    return lerp(b, d * d, focus);
}

struct Ladder {
    Trigger edge;
    double travel = 0.0, carrier = 0.0;
    Array<double, 8> phase;
    Array<double, 8> offset;
};

struct Prism : Module {
    static constexpr ModuleInfo info = {
        .name = "Pitch Prism",
        .id = "com.suppleaudio.rack.prism",
        .vendor = "Supple Audio",
        .description =
            "Move eight tones past a steady pitch, from beating unison to endless octave glides.",
        .tags = {"oscillator", "shepard", "unison", "stereo"}};

    Param step = semitones("Step", 0, 19, 12)
                     .smoothed(8)
                     .in("Tones")
                     .help("Interval between neighbors. Twelve gives octaves, zero gives unison.");
    Param rate = continuous("Rate", -3, 3, 0.24)
                     .smoothed(8)
                     .in("Tones")
                     .help("Intervals per second. Negative falls, zero holds the current spacing.");
    Param spread = cents("Scatter", 0, 80, 4)
                       .smoothed(8)
                       .in("Tones")
                       .help("Maximum random detuning in cents, fixed for each tone.");
    Param focus = percent("Focus", 65)
                      .smoothed(8)
                      .in("Balance")
                      .help("Narrow the band of tones that sound around the root.");
    Param width = percent("Stereo", 73)
                      .smoothed(8)
                      .in("Balance")
                      .help("Pan neighboring tones across the two outputs. Zero is mono.");
    Param anchor = percent("Anchor", 28)
                       .smoothed(8)
                       .in("Balance")
                       .help("Blend a steady sine into both sides to keep the note in tune.");

    Input pitch = pitchIn("Pitch").help("Root in octaves from C4.");
    Input sweep =
        phaseIn("Sweep").help("Replace Rate. A 0 to 1 ramp moves through all eight intervals.");
    Input reset =
        gateIn("Reset").help("Restart all sines and the internal glide at a rising edge.");
    Output left = audioOut("Left").help("Left side including Root.");
    Output right = audioOut("Right").help("Right side including Root.");
    Output root = audioOut("Root").help("The steady sine on its own, before the blend.");
    Output orbit = phaseOut("Orbit").help("One ramp per eight intervals, or the Sweep input.");

    Array<Ladder, 16> banks;
    Shared<double> position;

    void prepare() {
        Random rng;
        rng.seed(seed());
        for (int c = 0; c < 16; ++c)
            for (int j = 0; j < 8; ++j) banks[c].offset[j] = rng.bipolar();
    }

    void process(int frames) {
        const double sr = sampleRate();
        const double concert = 261.6255653005986 / sr;
        const bool driven = sweep.connected();
        for (int c = 0; c < channels(); ++c) {
            auto& v = banks[c];
            for (int i = 0; i < frames; ++i) {
                const bool restart = v.edge.rose(reset[c][i]);
                if (restart) {
                    v.travel = 0.0;
                    v.phase.fill(0.0);
                    v.carrier = 0.0;
                }
                if (driven)
                    v.travel = 8.0 * (sweep[c][i] - floor(sweep[c][i]));
                else if (!restart) {
                    v.travel += rate.at(i, c) / sr;
                    v.travel -= 8.0 * floor(v.travel / 8.0);
                }
                const double base = concert * exp2(clamp(pitch[c][i], -24.0, 16.0));
                const double stride = step.at(i, c) / 12.0;
                const double drift = spread.at(i, c) / 1200.0;
                const double pan = width.at(i, c);
                const double center = focus.at(i, c);
                const double amount = anchor.at(i, c);
                double sumL = 0.0, sumR = 0.0, weightL = 0.0, weightR = 0.0;
                for (int j = 0; j < 8; ++j) {
                    const double x = place(v.travel, j);
                    const double f = base * exp2(x * stride + drift * v.offset[j]);
                    v.phase[j] += min(0.49, f);
                    v.phase[j] -= floor(v.phase[j]);
                    const double limit = clamp((0.49 - f) / 0.08, 0.0, 1.0);
                    const double y = sin(twoPi * v.phase[j]) * limit * limit * (3.0 - 2.0 * limit);
                    const double g = taper(x, center);
                    const double side = pan * sin(0.5 * pi * x);
                    const double gl = g * (1.0 - side), gr = g * (1.0 + side);
                    sumL += gl * y;
                    sumR += gr * y;
                    weightL += gl;
                    weightR += gr;
                }
                v.carrier += min(0.48, base);
                v.carrier -= floor(v.carrier);
                const double steady = sin(twoPi * v.carrier);
                left[c][i] = lerp(sumL / max(1.0, weightL), steady, amount);
                right[c][i] = lerp(sumR / max(1.0, weightR), steady, amount);
                root[c][i] = steady;
                orbit[c][i] = v.travel / 8.0;
            }
        }
        position.set(banks[0].travel);
    }

    void panel(Panel& p) {
        p.size(232, 336);
        p.display(8, 32, 216, 72);
        p.knob(step, 44, 132);
        p.knob(rate, 116, 132);
        p.knob(spread, 188, 132);
        p.knob(focus, 44, 196);
        p.knob(width, 116, 196);
        p.knob(anchor, 188, 196);
        p.input(pitch, 44, 254);
        p.input(sweep, 116, 254);
        p.input(reset, 188, 254);
        p.output(left, 35, 299);
        p.output(right, 89, 299);
        p.output(root, 143, 299);
        p.output(orbit, 197, 299);
    }

    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(8, 32, 216, 72, 6);
        g.setStroke(Theme::line, 1);
        g.beginPath();
        for (int k = 0; k <= 80; ++k) {
            const double t = 0.1 * k - 4.0;
            const double py = 92.0 - 48.0 * taper(t, focus.value());
            if (k == 0)
                g.moveTo(16, py);
            else
                g.lineTo(116 + 25 * t, py);
        }
        g.stroke();
        for (int j = 0; j < 8; ++j) {
            const double t = place(position.get(), j);
            const double x = 116 + 25 * t;
            const double height = 48.0 * taper(t, focus.value()) * (1.0 - anchor.value());
            const double side = width.value() * sin(0.5 * pi * t);
            g.fillStyle(Theme::accent);
            g.fillRoundRect(x - 5, 92 - height, 4, height, 1.5);
            g.fillStyle(Theme::accent2);
            g.fillRoundRect(x + 1, 92 - height, 4, height, 1.5);
            g.fillStyle(Theme::text);
            g.fillCircle(x + 3 * side, 92 - height, 1.7);
        }
        g.setStroke(Theme::modulation, 2);
        g.strokeLine(116, 96, 116, 96 - 54 * anchor.value());
    }

    void factoryPatches(Patches& p) {
        p.add("Falling octaves").set(spread, 0).set(rate, -0.55).set(focus, 15).set(anchor, 0);
        p.add("Close choir")
            .set(step, 0)
            .set(spread, 17)
            .set(rate, 0.48)
            .set(focus, 10)
            .set(anchor, 18);
        p.add("Still fifths").set(step, 7).set(spread, 0).set(rate, 0).set(width, 96);
    }
};
