// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Assign each voice a point on a line and a point on a circle. The
// first is good for detuning or panning, the second for phasing loops.
struct Fan : Module {
    static constexpr ModuleInfo info = {
        .name = "Voice Fan",
        .id = "com.suppleaudio.rack.fan",
        .vendor = "Supple Audio",
        .description =
            "Make a unison stack or give each voice a different place in a modulation cycle.",
        .tags = {"poly", "pitch", "unison", "modulation"}};

    Param voices = integer("Voices", 1, 16, 4)
                       .help("Minimum width, set by the knob. Wider inputs keep all their voices.");
    Param drift = cents("Spread", 0, 100, 8)
                      .smoothed(8)
                      .help("Pitch offset of each outside voice. The whole stack stays centered.");
    Param offset =
        degrees("Rotate", -360, 360, 0).smoothed(8).help("Turn the phase positions together.");
    Input pitch = pitchIn("Pitch").help("Pitch to spread in cents. Mono fills the stack.");
    Input in = cvIn("In").help(
        "Any signal to duplicate across the stack. A narrower poly cable leaves silent voices at "
        "the end.");
    Input phase =
        phaseIn("Phase").help("One turn, normally zero. Feed a ramp to turn all positions.");
    Output notes = pitchOut("Pitch").help("Pitch with the detuning spread applied.");
    Output out = cvOut("Copy").help("Original signal distributed across the poly cable.");
    Output line = cvOut("Line").help("Even spacing from -1 to 1. One voice sits at zero.");
    Output turn = phaseOut("Phase").help(
        "One turn split into equal steps, including the step back to the beginning.");

    void process(int frames) {
        const int n = max(channels(), voices.index());
        notes.setChannels(n);
        out.setChannels(n);
        line.setChannels(n);
        turn.setChannels(n);
        for (int c = 0; c < n; ++c) {
            const double t = n == 1 ? 0.0 : 2.0 * c / (n - 1) - 1.0;
            for (int i = 0; i < frames; ++i) {
                const double a = phase[c][i] + offset.at(i, c) / 360.0 + 1.0 * c / n;
                notes[c][i] = pitch[c][i] + t * drift.at(i, c) / 1200.0;
                out[c][i] = in[c][i];
                line[c][i] = t;
                turn[c][i] = a - floor(a);
            }
        }
    }
    void factoryPatches(Patches& p) {
        p.add("Fifteen reeds").set(voices, 15).set(drift, 28);
        p.add("Stereo pair").set(voices, 2).set(drift, 0);
        p.add("Clock face").set(voices, 12).set(drift, 0);
    }
};
