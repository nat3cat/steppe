// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Finite closed-loop bandwidth and slew rate before a hard supply limit.
// The output can move by only the same number of volts per millisecond
// regardless of sample rate. The error tap refers back to the input.
struct OpAmp : Module {
    static constexpr ModuleInfo info = {
        .name = "Op Amp",
        .id = "com.suppleaudio.rack.opamp",
        .vendor = "Supple Audio",
        .description = "Amplify a difference with finite slew, bandwidth and supply rails.",
        .tags = {"circuit", "amplifier", "distortion"}};

    Param gain = decibels("Gain", 0, 60, 6)
                     .smoothed(5)
                     .help("Closed-loop voltage gain. Input error is measured at this gain.");
    Param bandwidth = frequency("Band", 20, 96000, 36000)
                          .smoothed(8)
                          .help("Closed-loop bandwidth before slew and clipping.");
    Param slew = continuous("V/ms", 0.01, 1000, 80)
                     .curved(Curve::Log)
                     .smoothed(8)
                     .help(
                         "Maximum output change in volts per millisecond. Lower it to turn edges "
                         "into ramps.");
    Param split = percent("Offset", 0, -90, 90)
                      .smoothed(8)
                      .help("Slide the supply window up or down to clip asymmetrically.");
    Input in = audioIn("Plus").help("Non-inverting input. One unit is one volt.");
    Input minus = audioIn("Minus").help("Inverting input. Leave Plus empty to reverse polarity.");
    Input rail = unipolarIn("Rail").normal(1.0).help(
        "Half the supply span, one volt by default. Try the Power Supply.");
    Output out = audioOut("Out").help("Amplified difference, limited to the available voltage.");
    Output error = audioOut("Error").help(
        "Difference minus Out divided by Gain. Isolates what the circuit could not follow.");
    Output clip = gateOut("Clip").help(
        "High while the amplifier hits a rail. Patch to an envelope or a gate counter.");

    Array<double, 16> voltage;
    void process(int frames) {
        for (int c = 0; c < channels(); ++c) {
            double v = voltage[c];
            for (int i = 0; i < frames; ++i) {
                const double x = in[c][i] - minus[c][i];
                const double amp = dbToGain(gain.at(i, c));
                const double dv = slew.at(i, c) * 1000.0 / sampleRate();
                const double a = 1.0 - exp(-twoPi * bandwidth.at(i, c) / sampleRate());
                const double target = v + clamp((amp * x - v) * a, -dv, dv);
                const double span = clamp(rail[c][i], 0.0, 1.0);
                const double center = span * split.at(i, c);
                v = clamp(target, center - span, center + span);
                out[c][i] = v;
                clip[c][i] = v == target ? 0.0 : 1.0;
                error[c][i] = x - v / amp;
            }
            voltage[c] = v;
        }
    }
    void factoryPatches(Patches& p) {
        p.add("Difference amp").set(gain, 0).set(slew, 500).set(bandwidth, 96000);
        p.add("Slow silicon").set(gain, 10).set(slew, 2.5).set(bandwidth, 5500);
        p.add("Square it").set(gain, 54).set(slew, 400);
    }
};
