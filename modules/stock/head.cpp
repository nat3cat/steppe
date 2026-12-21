// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Head : Module {
    static constexpr ModuleInfo info = {
        .name = "Fine Delay",
        .id = "com.suppleaudio.rack.head",
        .vendor = "Supple Audio",
        .description = "Delay audio by fractional samples or tune a feedback loop to a note.",
        .tags = {"delay", "fractional", "feedback", "pitch"}};

    Param samples = continuous("Samples", 0, 4096, 96, Unit::Samples)
                        .help("Base delay in samples, replaced by a period when Pitch is patched.");
    Param trim = continuous("Trim", -8, 8, 0, Unit::Samples)
                     .help("Add or subtract up to eight samples, including fractional values.");
    Param time =
        milliseconds("Extra", 0, 10, 0).help("Extra time in ms, added after tuning and trim.");
    Input in = audioIn("In").help("Audio or control signal, one delay line per channel.");
    Input pitch =
        pitchIn("Pitch").help("One period at this pitch, 0 for C4, capped at 4096 samples.");
    Output out = audioOut("Out").help("Full delay, with no hidden latency. Zero passes through.");
    Output loop = audioOut("Loop").help(
        "One sample earlier for a loop with one feedback cable, down to zero.");

    Array<DelayLine, 16> lines;

    void prepare() {
        for (auto& line : lines) line.prepare(4104 + ceilToInt(0.01 * sampleRate()));
    }

    // Cubic interpolation needs one newer neighbour. Inside the first sample
    // use the two available points so even a sub-sample ramp stays exact.
    double tap(int c, double d) {
        if (d >= 1.0) return lines[c].read(d);
        return lerp(lines[c].read(0), lines[c].read(1), max(0.0, d));
    }

    void process(int frames) {
        double sr = sampleRate();
        for (int c = 0; c < channels(); ++c) {
            for (int i = 0; i < frames; ++i) {
                double d = samples.at(i, c);
                if (pitch.connected()) {
                    double note = clamp(pitch[c][i], -12.0, 12.0);
                    d = min(4096.0, sr / (261.6255653005986 * exp2(note)));
                }
                d += trim.at(i, c) + time.at(i, c) * 0.001 * sr;
                lines[c].push(in[c][i]);
                out[c][i] = tap(c, d);
                loop[c][i] = tap(c, d - 1.0);
            }
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Half a sample").set(samples, 0.5);
        p.add("Grid block").set(samples, 32);
        p.add("Five milliseconds").set(samples, 0).set(time, 5);
    }
};
