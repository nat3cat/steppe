// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Rectifier : Module {
    static constexpr ModuleInfo info = {
        .name = "Rectifier",
        .id = "com.suppleaudio.rack.rectifier",
        .vendor = "Supple Audio",
        .description =
            "Separate the two halves of a wave for octave fuzz or independent processing.",
        .tags = {"circuit", "shaper", "rectifier"}};

    Param drop =
        continuous("Drop V", 0, 1, 0)
            .smoothed(5)
            .help("Voltage lost on each side of zero. Leave at zero for an ideal rectifier.");
    Param bend =
        percent("Round", 0).smoothed(5).help("Soften the corner over as much as half a volt.");
    Input in = audioIn("In").help(
        "Audio or CV. At zero Drop and Round, subtract the negative half from the positive to "
        "recover In.");
    Output full = audioOut("Full").help(
        "Both half waves pointing up. A sine sounds an octave higher with a DC offset.");
    Output positive =
        audioOut("Pos").help("Only the positive half, with the forward drop removed.");
    Output negative = audioOut("Neg").help("Only the negative half, turned positive.");
    Output notch = audioOut("Gap").help(
        "The signed wave after the central dead zone, for crossover distortion.");

    void process(int frames) {
        for (int c = 0; c < channels(); ++c)
            for (int i = 0; i < frames; ++i) {
                const double x = in[c][i];
                const double a = max(0.0, abs(x) - drop.at(i, c));
                const double w = 0.5 * bend.at(i, c);
                const double v = a < w ? 0.5 * a * a / w : a - 0.5 * w;
                full[c][i] = v;
                positive[c][i] = x > 0.0 ? v : 0.0;
                negative[c][i] = x < 0.0 ? v : 0.0;
                notch[c][i] = x > 0.0 ? v : -v;
            }
    }
};
