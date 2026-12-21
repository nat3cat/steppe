// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Powers : Module {
    static constexpr ModuleInfo info = {
        .name = "Powers & Logs",
        .id = "com.suppleaudio.rack.powers",
        .vendor = "Supple Audio",
        .description =
            "Curve an envelope, turn pitch into a ratio or translate between gain and dB.",
        .tags = {"utility", "math", "cv", "exponential"}};

    Param exponent = continuous("Power", 0.05, 12, 2)
                         .curved(Curve::Log)
                         .smoothed(5)
                         .help("Exponent for Pow. Set to 0.5 for the square root of a level.");
    Input in =
        cvIn("In").help("A signed voltage, gain or pitch. For dB to gain, one unit means 20 dB.");
    Output power = cvOut("Pow").help(
        "Raise the absolute value to Power and restore the sign. Magnitude stops at 64.");
    Output exponential = cvOut("2^x").help(
        "One octave doubles the ratio. Input range is minus 20 to plus 12 octaves.");
    Output logarithm =
        cvOut("Log2").help("Octaves of the absolute value relative to one, floored at minus 20.");
    Output gain = cvOut("Gain").help(
        "Ten to the input power, converting 20 dB per unit to linear gain. Range is -120 to +60 "
        "dB.");
    Output level = cvOut("dB/20").help("Magnitude in decibels divided by 20, with silence at -6.");

    void process(int frames) {
        for (int c = 0; c < channels(); ++c)
            for (int i = 0; i < frames; ++i) {
                const double x = in[c][i];
                const double a = abs(x);
                power[c][i] = sign(x) * min(64.0, pow(min(4096.0, a), exponent.at(i, c)));
                exponential[c][i] = exp2(clamp(x, -20.0, 12.0));
                logarithm[c][i] = log2(max(0.00000095367431640625, a));
                gain[c][i] = dbToGain(20.0 * clamp(x, -6.0, 3.0));
                level[c][i] = gainToDb(a) / 20.0;
            }
    }
};
