// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// A polynomial in unit delays, with every stored sample accessible.
// Taps feed their own cables, so the output can be cascaded into longer
// convolutions or brought back around a one-sample rack feedback edge.
struct Fir : Module {
    static constexpr ModuleInfo info = {
        .name = "FIR Taps",
        .id = "com.suppleaudio.rack.fir",
        .vendor = "Supple Audio",
        .description =
            "Build a five-tap filter, delay by a sample or isolate the change since a tap.",
        .tags = {"filter", "delay", "math", "fir"}};

    Param direct = percent("Now", 100, -200, 200).smoothed(4).help("Weight of the current sample.");
    Params<4> weight =
        percent("Tap", 0, -200, 200).smoothed(4).help("Signed coefficient of this past sample.");
    Param spacing =
        integer("Space", 1, 64, 1)
            .help("Number of samples between taps. One puts the previous sample on Tap 1.");
    Input in = audioIn("In").help("A signal to remember, including control or pitch signals.");
    Output out = audioOut("Sum").help("Weighted sum of the current sample and four taps.");
    Outputs<4> tap = audioOut("Tap").help("An unscaled copy of the delayed signal.");
    Output delta = audioOut("Delta").help(
        "Half the difference between In and Tap 1. Double for a first difference.");

    struct History {
        Array<double, 257> line;
        int cursor = 0;
    };
    Array<History, 16> history;
    void process(int frames) {
        for (int c = 0; c < channels(); ++c) {
            auto& s = history[c];
            for (int i = 0; i < frames; ++i) {
                const int d = roundToInt(spacing.at(i, c));
                const double x = in[c][i];
                double y = x * direct.at(i, c);
                for (int k = 0; k < 4; ++k) {
                    const double past = s.line[wrap(s.cursor - d * (k + 1), 257)];
                    tap[k][c][i] = past;
                    if (k == 0) delta[c][i] = 0.5 * (x - past);
                    y += weight[k].at(i, c) * past;
                }
                s.line[s.cursor] = x;
                s.cursor = imod(s.cursor + 1, 257);
                out[c][i] = y;
            }
        }
    }
    void factoryPatches(Patches& p) {
        p.add("Binomial blur")
            .set(direct, 6.25)
            .set(weight[0], 25)
            .set(weight[1], 37.5)
            .set(weight[2], 25)
            .set(weight[3], 6.25);
        p.add("Second difference").set(direct, 25).set(weight[0], -50).set(weight[1], 25);
        p.add("Hollow comb").set(direct, 50).set(weight[0], 50).set(spacing, 37);
    }
};
