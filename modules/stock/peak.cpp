// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

double finiteSample(double x) { return isFinite(x) ? x : 0.0; }

struct Band {
    double priorLoss = 0.0;
    double a = 0.0, b = 0.0;

    double isolate(double x, double g, double loss) {
        // Widening the band increases its output multiplier. Rescale
        // the ringing state about the DC equilibrium (0, x) so a sudden
        // Q drop cannot turn stored resonance into a much louder pulse.
        if (priorLoss > 0.0 && loss > priorLoss) {
            const double scale = priorLoss / loss;
            a *= scale;
            b = x + (b - x) * scale;
        }
        priorLoss = loss;
        const double y = (a + g * (x - b)) / (1.0 + g * (g + loss));
        a = 2.0 * y - a;
        b += 2.0 * g * y;
        return loss * y;
    }
};

struct Peak : Module {
    static constexpr ModuleInfo info = {
        .name = "Peak EQ",
        .id = "com.suppleaudio.rack.peak",
        .vendor = "Supple Audio",
        .description = "Boost or cut a moving band and split it out for separate processing.",
        .tags = {"filter", "eq", "bell", "equalizer"}};

    Param center = frequency("Center", 20, 20000, 1200)
                       .smoothed(5)
                       .help("Peak frequency in Hz before Pitch tracking.");
    Param q = continuous("Q", 0.2, 32, 1.4)
                  .curved(Curve::Log)
                  .smoothed(5)
                  .help("Higher values narrow the band. Try 8 or more for a whistle.");
    Param gain = decibels("Gain", -24, 24, 0)
                     .smoothed(5)
                     .help("Boost or cut in dB at Center when Depth is 1.");
    Param trim = decibels("Trim", -24, 12, 0)
                     .smoothed(8)
                     .help("Output level in dB. Leaves Band and Rest untouched.");

    Input in = audioIn("In").help("Signal for EQ and the band split.");
    Input pitch = pitchIn("Pitch").help("Move Center by one octave per unit.");
    Input depth = cvIn("Depth").normal(1.0).help(
        "Scales Gain from -1 to 1. Defaults to 1. Patch a follower here for dynamic EQ.");
    Output out = audioOut("Out").help("Bell EQ with Trim applied.");
    Output band = audioOut("Band").help("The isolated band at unity peak gain, before EQ.");
    Output rest = audioOut("Rest").help("Everything outside Band. Add the two to recover In.");

    Array<Band, 16> bands;

    void process(int frames) {
        const double sr = sampleRate();
        for (int c = 0; c < channels(); ++c)
            for (int i = 0; i < frames; ++i) {
                const double hz =
                    center.at(i, c) * exp2(clamp(finiteSample(pitch[c][i]), -16.0, 16.0));
                const double g = tan(pi * clamp(hz / sr, 8.0 / sr, 0.45));
                const double db = gain.at(i, c) * clamp(finiteSample(depth[c][i]), -1.0, 1.0);
                // Symmetric in dB. Reversing Gain exchanges the numerator
                // and denominator of the bell at every frequency.
                const double a = dbToGain(0.5 * db);
                const double x = finiteSample(in[c][i]);
                const double y = bands[c].isolate(x, g, 1.0 / (a * q.at(i, c)));
                band[c][i] = y;
                rest[c][i] = x - y;
                out[c][i] = (x + (a * a - 1.0) * y) * dbToGain(trim.at(i, c));
            }
    }

    void factoryPatches(Patches& p) {
        p.add("Tame boxiness").set(center, 360).set(q, 1.2).set(gain, -5);
        p.add("Pick detail").set(center, 3100).set(q, 1.5).set(gain, 5).set(trim, -2);
        p.add("De-ess with Depth").set(center, 6850).set(q, 2.1).set(gain, -12);
    }
};
