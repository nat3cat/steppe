// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Blend : Module {
    static constexpr ModuleInfo info = {
        .name = "Crossfade",
        .id = "com.suppleaudio.rack.blend",
        .vendor = "Supple Audio",
        .description = "Blend two stereo paths and use the same fade weights elsewhere.",
        .tags = {"routing", "stereo", "crossfade", "mixer"}};

    Param position = percent("Fade", 50)
                         .smoothed(8)
                         .help("From A to B. Modulate this knob or patch a position to CV.");
    Param power = percent("Power", 0)
                      .smoothed(8)
                      .help(
                          "Linear for related signals, 100 percent for equal power between "
                          "unrelated sounds.");
    Input a = audioIn("A L").help("First signal or left side of A.");
    Input rightA = audioIn("A R").help("Right side of A, defaults to A L.");
    Input b = audioIn("B L").help("Second signal or left side of B.");
    Input rightB = audioIn("B R").help("Right side of B, defaults to B L.");
    Input cv = unipolarIn("CV").help("Direct control from 0 at A to 1 at B. Replaces Fade.");
    Output left = audioOut("L").help("Blended signal or left mix.");
    Output right = audioOut("R").help("Blended right side.");
    Output first = unipolarOut("A wt").help("Gain of A, after the fade law.");
    Output second = unipolarOut("B wt").help("Gain of B, after the fade law.");

    void process(int frames) {
        for (int c = 0; c < channels(); ++c)
            for (int i = 0; i < frames; ++i) {
                const double t = cv.connected() ? clamp(cv[c][i], 0.0, 1.0) : position.at(i, c);
                const double law = power.at(i, c);
                const double x = lerp(1.0 - t, sin(0.5 * pi * (1.0 - t)), law);
                const double y = lerp(t, sin(0.5 * pi * t), law);
                const double l = a[c][i], r = b[c][i];
                first[c][i] = x;
                second[c][i] = y;
                left[c][i] = l * x + r * y;
                right[c][i] = (rightA.connected() ? rightA[c][i] : l) * x +
                              (rightB.connected() ? rightB[c][i] : r) * y;
            }
    }
};
