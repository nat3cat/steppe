// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Map one interval to another. Reversed intervals invert polarity.
// At equal source limits the mapping becomes a comparator.
struct Bounds : Module {
    static constexpr ModuleInfo info = {
        .name = "Range Map",
        .id = "com.suppleaudio.rack.bounds",
        .vendor = "Supple Audio",
        .description = "Remap a voltage, then clip, wrap or reflect at the ends of the range.",
        .tags = {"utility", "math", "shaper", "cv"}};

    Param from = continuous("From", -8, 8, -1)
                     .smoothed(5)
                     .help("Input value that maps to Low. Can be above To for a descending map.");
    Param to =
        continuous("To", -8, 8, 1)
            .smoothed(5)
            .help("Input value that maps to High. When equal to From, compare at that value.");
    Param low = continuous("Low", -8, 8, 0).smoothed(5).help("Start of the new interval.");
    Param high = continuous("High", -8, 8, 1).smoothed(5).help("End of the new interval.");
    Input in = cvIn("In").help("Audio, pitch, CV or phase to fit into a new range.");
    Output out =
        cvOut("Clip").help("Mapped value held at the endpoints for inputs beyond the range.");
    Output cycle = cvOut("Wrap").help("Repeat the range. Arriving at High starts again at Low.");
    Output bounce = cvOut("Fold").help("Alternate forward and backward travel to avoid a jump.");
    Output inside =
        gateOut("Inside").help("High inside the source interval, including both endpoints.");

    void process(int frames) {
        for (int c = 0; c < channels(); ++c)
            for (int i = 0; i < frames; ++i) {
                const double a = from.at(i, c), b = to.at(i, c);
                const double x = in[c][i];
                const double u = low.at(i, c), v = high.at(i, c);
                const bool point = abs(b - a) < 1e-12;
                const double t = point ? (x < a ? 0.0 : 1.0) : (x - a) / (b - a);
                const double saw = t - floor(t);
                const double tri = 1.0 - abs(t - 2.0 * floor(t * 0.5) - 1.0);
                out[c][i] = lerp(u, v, clamp(t, 0.0, 1.0));
                cycle[c][i] = lerp(u, v, point ? t : saw);
                bounce[c][i] = lerp(u, v, point ? t : tri);
                inside[c][i] = x >= min(a, b) && x <= max(a, b) ? 1.0 : 0.0;
            }
    }
    void factoryPatches(Patches& p) {
        p.add("Unipolar to bipolar").set(from, 0).set(low, -1);
        p.add("Reflect into one octave").set(from, 0).set(low, -1).set(high, 0);
        p.add("Invert an envelope").set(from, 0).set(low, 1).set(high, 0);
    }
};
