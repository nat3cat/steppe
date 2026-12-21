// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Half-sum and half-difference leave a centered mono source at unit
// level. Independent return inputs allow a processor in either path.
struct Stereo : Module {
    static constexpr ModuleInfo info = {
        .name = "Mid & Side",
        .id = "com.suppleaudio.rack.stereo",
        .vendor = "Supple Audio",
        .description =
            "Split stereo into centre and sides, insert a processor on either and rebuild.",
        .tags = {"routing", "stereo", "width", "mixer"}};

    Param width =
        percent("Width", 100, -200, 200)
            .smoothed(8)
            .help("Side gain. Zero collapses to mono and minus 100 swaps left and right.");
    Param trim = decibels("Trim", -36, 12, 0)
                     .smoothed(8)
                     .help("Output gain after decoding. The send taps are unchanged.");
    Input inL = audioIn("L").help("Left signal into the encoder.");
    Input inR = audioIn("R").help("Right signal. Defaults to L for a centered mono input.");
    Input midIn =
        audioIn("Mid").help("Replace the mid signal before decoding. Defaults to the Mid tap.");
    Input sideIn =
        audioIn("Side").help("Replace the side signal before Width. Defaults to the Side tap.");
    Output left = audioOut("L").help("Decoded left, mid plus the scaled side.");
    Output right = audioOut("R").help("Decoded right, mid minus the scaled side.");
    Output mid = audioOut("Mid").help("Half the sum of the original pair.");
    Output side = audioOut("Side").help("Half the difference of the original pair.");

    void process(int frames) {
        for (int c = 0; c < channels(); ++c)
            for (int i = 0; i < frames; ++i) {
                const double l = inL[c][i];
                const double r = inR.connected() ? inR[c][i] : l;
                const double a = 0.5 * (l + r);
                const double b = 0.5 * (l - r);
                const double m = midIn.connected() ? midIn[c][i] : a;
                const double s = width.at(i, c) * (sideIn.connected() ? sideIn[c][i] : b);
                const double gain = dbToGain(trim.at(i, c));
                mid[c][i] = a;
                side[c][i] = b;
                left[c][i] = (m + s) * gain;
                right[c][i] = (m - s) * gain;
            }
    }
    void factoryPatches(Patches& p) {
        p.add("Mono check").set(width, 0);
        p.add("Swap sides").set(width, -100);
        p.add("Wide").set(width, 150).set(trim, -3);
    }
};
