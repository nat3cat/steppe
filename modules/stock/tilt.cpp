// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Put the two bends symmetrically around the pivot in the warped
// frequency domain. Their gains cancel exactly there for any span.
struct Shelves {
    double bass = 0.0, treble = 0.0;
    double run(double x, double center, double span, double lift) {
        const double first = center * sqrt(lift) / span;
        const double second = first * span * span;
        const double lo = (bass + first * x) / (1.0 + first);
        bass = 2.0 * lo - bass;
        const double mid = x + (1.0 / lift - 1.0) * lo;
        const double body = (treble + second * mid) / (1.0 + second);
        treble = 2.0 * body - treble;
        return mid + (lift - 1.0) * (mid - body);
    }
};

struct Tilt : Module {
    static constexpr ModuleInfo info = {
        .name = "Tilt EQ",
        .id = "com.suppleaudio.rack.tilt",
        .vendor = "Supple Audio",
        .description = "Tip the bass and treble in opposite directions around a fixed pivot.",
        .tags = {"filter", "eq", "shelf", "equalizer"}};

    Param pivot = frequency("Pivot", 40, 16000, 800)
                      .smoothed(8)
                      .help("Frequency in Hz where both curves meet at the Trim level.");
    Param tilt = decibels("Tilt", -24, 24, 2)
                     .smoothed(8)
                     .help("Treble minus bass in dB. At +6, highs rise 3 dB and lows fall 3 dB.");
    Param span = octaves("Span", 0, 7, 1)
                     .smoothed(8)
                     .help("Spread the two shelves apart in octaves to leave more midrange alone.");
    Param trim =
        decibels("Trim", -18, 12, 0).smoothed(8).help("Adjust both outputs together in dB.");

    Input in = audioIn("In").help("Audio to balance.");
    Output out = audioOut("Out").help("The tilted spectrum, brighter with positive Tilt.");
    Output mirror = audioOut("Mirror").help("Opposite Tilt on the same input for a second colour.");

    Array<Shelves, 16> forward, reverse;

    void process(int frames) {
        const double sr = sampleRate();
        for (int c = 0; c < channels(); ++c)
            for (int i = 0; i < frames; ++i) {
                const double g = tan(pi * min(pivot.at(i, c) / sr, 0.45));
                const double width = exp2(0.5 * span.at(i, c));
                const double lift = dbToGain(0.5 * tilt.at(i, c));
                const double level = dbToGain(trim.at(i, c));
                const double sample = in[c][i];
                const double x = isFinite(sample) ? sample : 0.0;
                out[c][i] = level * forward[c].run(x, g, width, lift);
                mirror[c][i] = level * reverse[c].run(x, g, width, 1.0 / lift);
            }
    }

    void factoryPatches(Patches& p) {
        p.add("Dark ribbon").set(pivot, 1700).set(tilt, -8).set(span, 0).set(trim, -4);
        p.add("Open ends").set(pivot, 650).set(tilt, 10).set(span, 4).set(trim, -5);
    }
};
