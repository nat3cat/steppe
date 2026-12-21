// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Flux is the leaky integral of primary voltage. Take a divided
// difference of the bounded flux curve to find the induced voltage,
// retaining some magnetic history with a backlash (play) operator.
struct Transformer : Module {
    static constexpr ModuleInfo info = {
        .name = "Transformer",
        .id = "com.suppleaudio.rack.transformer",
        .vendor = "Supple Audio",
        .description =
            "Saturate low notes in a magnetic core and take opposite secondary windings.",
        .tags = {"circuit", "magnetic", "saturation"}};

    Param drive = decibels("Drive", -18, 36, 9)
                      .smoothed(8)
                      .help("Drive into the core with reciprocal compensation at the secondary.");
    Param corner = frequency("Low", 5, 500, 48)
                       .smoothed(12)
                       .help("Magnetizing corner. Raising it puts more signal into the flux path.");
    Param memory =
        percent("Memory", 28)
            .smoothed(8)
            .help("How far past flux shifts the core's saturation knee after a reversal.");
    Param winding = frequency("High", 400, 40000, 14500)
                        .smoothed(12)
                        .help("Upper bandwidth of the secondary winding.");
    Param turns =
        continuous("Turns", 0.125, 4, 1)
            .curved(Curve::Log)
            .smoothed(8)
            .help("Secondary turns divided by primary turns. Multiplies the output voltage.");

    Input in = audioIn("In").help(
        "Primary voltage. A DC input leaves a magnetic field but no sustained output.");
    Output out = audioOut("Hot").help("Induced voltage at the secondary.");
    Output cold = audioOut("Cold").help("Secondary winding with the polarity reversed.");
    Output flux = cvOut("Flux").help(
        "Magnetic field after saturation. Try using its absolute value to control another stage.");

    struct Core {
        double field = 0.0;
        double pinned = 0.0;
        double secondary = 0.0;
    };
    Array<Core, 16> cores;

    void process(int frames) {
        for (int c = 0; c < channels(); ++c) {
            auto& s = cores[c];
            for (int i = 0; i < frames; ++i) {
                const double a = 1.0 - exp(-twoPi * corner.at(i, c) / sampleRate());
                const double b = 1.0 - exp(-twoPi * winding.at(i, c) / sampleRate());
                const double gain = dbToGain(drive.at(i, c));
                const double start = s.field;
                s.field += a * (clamp(in[c][i], -16.0, 16.0) * gain - s.field);
                s.pinned = clamp(s.pinned, s.field - 0.35, s.field + 0.35);
                // Hold the offset constant during differentiation, so changing
                // Memory without an input cannot induce a voltage.
                const double shift = memory.at(i, c) * (s.pinned - s.field);
                const double field = tanh(s.field + shift);
                const double emf = (field - tanh(start + shift)) / (a * gain);
                s.secondary += b * (emf - s.secondary);
                const double volts = turns.at(i, c) * s.secondary;
                out[c][i] = volts;
                cold[c][i] = -volts;
                flux[c][i] = field;
            }
        }
    }
    void factoryPatches(Patches& p) {
        p.add("Wide iron").set(corner, 14).set(winding, 27000).set(memory, 8).set(drive, 3);
        p.add("Pocket radio").set(corner, 270).set(winding, 4200).set(memory, 64).set(drive, 17);
        p.add("Bass fold").set(corner, 88).set(drive, 24).set(memory, 70);
    }
};
