// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Two matched BJTs share a tail current. At 26 mV thermal voltage
// q = (Ia-Ib)/Itail = tanh(u), where u is the differential Vbe in
// units of 52 mV. Emitter degeneration drops Re * Itail * q. Newton
// on u + r*tanh(u) = v avoids calculating either exponential current.
double balanceAt(double volts, double r) {
    const double v = abs(volts) / 0.052;
    double u = max(v - r, v / (1.0 + r));
    for (int k = 0; k < 6; ++k) {
        const double q = tanh(u);
        const double step = (u + r * q - v) / (1.0 + r * (1.0 - q * q));
        u -= step;
        if (abs(step) < 1.0e-8) break;
    }
    return volts < 0.0 ? -tanh(u) : tanh(u);
}

struct Transistor : Module {
    static constexpr ModuleInfo info = {
        .name = "Transistor Pair",
        .id = "com.suppleaudio.rack.transistor",
        .vendor = "Supple Audio",
        .description =
            "Steer current between two BJTs for fuzz, phase splitting or a multiplying VCA.",
        .tags = {"circuit", "transistor", "distortion", "bjt"}};

    Param drive = decibels("Drive", -48, 18, -16)
                      .smoothed(6)
                      .help("Gain before both transistor bases. One input unit is one volt.");
    Param bias =
        continuous("Bias mV", -200, 200, 0)
            .smoothed(8)
            .help("Offset between the bases in millivolts. Move off center for even harmonics.");
    Param emitter = continuous("Re ohm", 0, 500, 47)
                        .smoothed(8)
                        .help(
                            "Emitter resistance in ohms per side. Degeneration trades gain for a "
                            "wider linear range.");
    Param current = continuous("Tail mA", 0.1, 4, 1.4)
                        .smoothed(8)
                        .help("Tail current in milliamps. Each collector has a 1 kilohm load.");

    Input in =
        audioIn("In").help("First base. With Ref empty, the first collector inverts this signal.");
    Input reference = audioIn("Ref").help("Second base. A signal common to both bases cancels.");
    Input tail = unipolarIn("Tail").normal(1.0).help(
        "Scale the current from zero to full. Use an envelope or the supply rail.");
    Output out =
        audioOut("Inv").help("First collector voltage relative to idle, with inverted polarity.");
    Output other = audioOut("Pos").help(
        "Second collector voltage relative to idle. Feed the other half of a push-pull pair.");
    Output steer = unipolarOut("Steer").help(
        "Fraction of current in the first transistor including its idle bias, from 0 to 1.");

    void process(int frames) {
        for (int c = 0; c < channels(); ++c)
            for (int i = 0; i < frames; ++i) {
                const double ma = current.at(i, c) * clamp(tail[c][i], 0.0, 1.0);
                const double r = emitter.at(i, c) * ma / 52.0;
                const double idle = bias.at(i, c) * 0.001;
                const double v =
                    clamp(in[c][i] - reference[c][i], -12.0, 12.0) * dbToGain(drive.at(i, c));
                const double q = balanceAt(v + idle, r);
                const double zero = idle == 0.0 ? 0.0 : balanceAt(idle, r);
                const double swing = 0.5 * ma * (q - zero);
                out[c][i] = -swing;
                other[c][i] = swing;
                steer[c][i] = 0.5 * (1.0 + q);
            }
    }
    void factoryPatches(Patches& p) {
        p.add("Clean splitter").set(drive, -18).set(emitter, 180).set(current, 2);
        p.add("Gated fuzz").set(drive, 0).set(emitter, 0).set(bias, -95).set(current, 0.85);
        p.add("Soft switch").set(drive, 6).set(emitter, 0).set(current, 1);
    }
};
