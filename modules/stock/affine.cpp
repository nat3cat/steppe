// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Affine : Module {
    static constexpr ModuleInfo info = {
        .name = "Scale & Offset",
        .id = "com.suppleaudio.rack.affine",
        .vendor = "Supple Audio",
        .description = "Attenuvert two signals, add constants and take their sum or difference.",
        .tags = {"utility", "math", "cv", "attenuverter"}};

    Param gainA =
        percent("Gain A", 100, -400, 400).smoothed(5).help("Scale A, or turn negative to invert.");
    Param biasA = continuous("Bias A", -5, 5, 0)
                      .smoothed(5)
                      .help("Voltage added after Gain A. A constant with no cable.");
    Param gainB = percent("Gain B", 100, -400, 400).smoothed(5).help("Scale B independently of A.");
    Param biasB =
        continuous("Bias B", -5, 5, 0)
            .smoothed(5)
            .help("Voltage added after Gain B. One unit transposes a pitch by an octave.");
    Input a = cvIn("A").help("First signal. With no cable, zero.");
    Input b = cvIn("B").help("Second signal. Leave empty to generate a constant.");
    Output outA = cvOut("A").help("A times Gain A, plus Bias A.");
    Output outB = cvOut("B").help("B times Gain B, plus Bias B.");
    Output sum = cvOut("Sum").help("Add the two adjusted values. No clipping at the rails.");
    Output difference = cvOut("Diff").help("Subtract adjusted B from adjusted A.");

    void process(int frames) {
        for (int c = 0; c < channels(); ++c)
            for (int i = 0; i < frames; ++i) {
                const double x = a[c][i] * gainA.at(i, c) + biasA.at(i, c);
                const double y = b[c][i] * gainB.at(i, c) + biasB.at(i, c);
                outA[c][i] = x;
                outB[c][i] = y;
                sum[c][i] = x + y;
                difference[c][i] = x - y;
            }
    }
    void factoryPatches(Patches& p) {
        p.add("Bipolar to unipolar").set(gainA, 50).set(biasA, 0.5).set(gainB, 50).set(biasB, 0.5);
        p.add("Unipolar to bipolar").set(gainA, 200).set(biasA, -1).set(gainB, 200).set(biasB, -1);
        p.add("One and minus one").set(biasA, 1).set(biasB, -1);
    }
};
