// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

double rolloff(double normalizedHz) {
    const double r = clamp((0.49 - normalizedHz) / 0.09, 0.0, 1.0);
    return r * r * (3.0 - 2.0 * r);
}

struct Bank {
    Trigger edge;
    double phase = 0.0, rotation = 0.0;
    bool first = true;
    double lastTilt = 1000.0;
    Array<double, 16> gain;

    void color(double slope) {
        if (slope == lastTilt) return;
        lastTilt = slope;
        for (int j = 0; j < 16; ++j) gain[j] = dbToGain(slope * log2(j + 1.0));
    }
};

struct Partials : Module {
    static constexpr ModuleInfo info = {
        .name = "Partials",
        .id = "com.suppleaudio.rack.partials",
        .vendor = "Supple Audio",
        .description =
            "Mix sixteen harmonics, sweep a band through them and take odd or even tones apart.",
        .tags = {"oscillator", "additive", "harmonics"}};

    Params<16> bar = percent("H", 75, -100, 100)
                         .smoothed(5)
                         .in("Harmonics")
                         .help("Gain of this harmonic. Negative levels turn its wave upside down.");
    Param tilt = decibels("Tilt", -18, 6, -6)
                     .smoothed(5)
                     .in("Spectrum")
                     .help("Gain change per octave of harmonics. Zero gives equal weights.");
    Param center = continuous("Center", 1, 16, 1)
                       .smoothed(5)
                       .in("Spectrum")
                       .help("Center of the passband as a harmonic number. Try a slow sweep.");
    Param width = continuous("Width", 0.25, 64, 16)
                      .curved(Curve::Log)
                      .smoothed(5)
                      .in("Spectrum")
                      .help("Distance in harmonics from Center to half level.");
    Param turn = degrees("Turn", -180, 180, 0)
                     .smoothed(5)
                     .in("Spectrum")
                     .help("Rotate every partial equally. At 90 degrees all the crests line up.");

    Input pitch = pitchIn("Pitch").help("Fundamental in octaves from C4.");
    Input phase = phaseIn("Phase").help("External ramp from 0 to 1 replaces Pitch and Reset.");
    Input reset = gateIn("Reset").help("Restart the internal cycle on a rising edge.");
    Output out = audioOut("Out").help("Sum of Odd and Even. Weights share a unit peak budget.");
    Output odd = audioOut("Odd").help("The fundamental and every other harmonic above it.");
    Output even = audioOut("Even").help("The octave and its harmonics.");

    Array<Bank, 16> banks;
    Shared<double> speed;
    Shared<double> shiftRate;
    Shared<double> cursor;

    void process(int frames) {
        const double concert = 261.6255653005986 / sampleRate();
        const bool driven = phase.connected();
        for (int c = 0; c < channels(); ++c) {
            auto& v = banks[c];
            for (int i = 0; i < frames; ++i) {
                const bool restart = v.edge.rose(reset[c][i]);
                double step = 0.0;
                if (driven) {
                    const double x = phase[c][i] - v.phase;
                    step = x - round(x);
                } else {
                    step = min(0.49, concert * exp2(clamp(pitch[c][i], -24.0, 16.0)));
                }
                v.phase = !driven && restart ? 0.0 : v.phase + step;
                v.phase -= floor(v.phase);
                v.color(tilt.at(i, c));
                // Turn moves the whole bank by the same phase. Its
                // frequency shift adds once to every harmonic.
                const double rotation = turn.at(i, c) / 360.0;
                const double delta = v.first ? 0.0 : rotation - v.rotation;
                const double movement = delta - round(delta);
                v.first = false;
                v.rotation = rotation;
                const double shift = rotation * twoPi;
                const double angle = twoPi * v.phase;
                // The same second-order sine recurrence generates all
                // harmonics, with one common phase offset at its origin.
                const double twice = 2.0 * cos(angle);
                double last = sin(shift);
                double current = sin(angle + shift);
                const double peak = center.at(i, c);
                const double scale = 1.0 / width.at(i, c);
                double low = 0.0, high = 0.0, weight = 0.0;
                for (int j = 0; j < 16; ++j) {
                    const double distance = (j + 1 - peak) * scale;
                    const double amplitude =
                        bar[j].at(i, c) * v.gain[j] / (1.0 + distance * distance);
                    weight += abs(amplitude);
                    const double y = amplitude * current * rolloff(abs(step * (j + 1) + movement));
                    if (j % 2 == 0)
                        low += y;
                    else
                        high += y;
                    const double next = twice * current - last;
                    last = current;
                    current = next;
                }
                const double norm = 1.0 / max(1.0, weight);
                odd[c][i] = low * norm;
                even[c][i] = high * norm;
                out[c][i] = odd[c][i] + even[c][i];
                if (c == 0 && i + 1 == frames) {
                    cursor.set(v.phase);
                    speed.set(step);
                    shiftRate.set(movement);
                }
            }
        }
    }

    void panel(Panel& p) {
        p.size(368, 310);
        p.display(8, 32, 352, 86);
        for (int j = 0; j < 16; ++j) p.slider(bar[j], 10 + 22 * j, 124, 18, 50);
        p.knob(tilt, 52, 211);
        p.knob(center, 140, 211);
        p.knob(width, 228, 211);
        p.knob(turn, 316, 211);
        p.input(pitch, 34, 272);
        p.input(phase, 88, 272);
        p.input(reset, 142, 272);
        p.output(odd, 226, 272);
        p.output(even, 280, 272);
        p.output(out, 334, 272);
    }

    void draw(Canvas& g) {
        g.fillStyle(Theme::recess);
        g.fillRoundRect(8, 32, 352, 86, 6);
        g.setStroke(Theme::line, 1);
        g.strokeLine(12, 68, 356, 68);
        g.monoFont(9);
        g.align(TextAlign::Center, TextBaseline::Middle);
        Array<double, 16> weights;
        double total = 0.0;
        for (int j = 0; j < 16; ++j) {
            const double n = j + 1.0;
            const double x = 19 + j * 22;
            const double distance = (n - center.value()) / width.value();
            const double a =
                bar[j].value() * dbToGain(tilt.value() * log2(n)) / (1 + distance * distance);
            total += abs(a);
            weights[j] = a * rolloff(abs(n * speed.get() + shiftRate.get()));
            g.fillStyle(j % 2 == 0 ? Theme::accent : Theme::accent2);
            g.fillText(format("%.0f", n), x, 109);
            g.globalAlpha(0.28);
            const double h = 30.0 * sqrt(min(1.0, abs(weights[j])));
            g.fillRoundRect(x - 5, weights[j] >= 0.0 ? 68 - h : 68, 10, h, 1.5);
            g.globalAlpha(1.0);
        }
        g.setStroke(Theme::text, 1.6);
        g.beginPath();
        const double offset = turn.value() * pi / 180.0;
        const double origin = sin(offset);
        for (int k = 0; k <= 256; ++k) {
            const double t = k / 256.0;
            const double twice = 2.0 * cos(twoPi * t);
            double y = 0.0, last = origin, current = sin(twoPi * t + offset);
            for (int j = 0; j < 16; ++j) {
                y += weights[j] * current;
                const double next = twice * current - last;
                last = current;
                current = next;
            }
            const double py = 68.0 - 31.0 * y / max(1.0, total);
            if (k == 0)
                g.moveTo(12, py);
            else
                g.lineTo(12 + t * 344, py);
        }
        g.stroke();
        g.fillStyle(Theme::modulation);
        g.fillCircle(12 + cursor.get() * 344, 38, 2.5);
    }

    void factoryPatches(Patches& p) {
        p.add("Hollow pipe")
            .set(bar[1], 0)
            .set(bar[3], 0)
            .set(bar[5], 0)
            .set(bar[7], 0)
            .set(bar[9], 0)
            .set(bar[11], 0)
            .set(bar[13], 0)
            .set(bar[15], 0)
            .set(tilt, -5);
        p.add("Needle train").set(tilt, 0).set(width, 64).set(turn, 90);
        p.add("Narrow band").set(tilt, 0).set(center, 5.5).set(width, 0.9);
    }
};
