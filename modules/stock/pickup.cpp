// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Thevenin source through the pickup's resistance and inductance into
// the parallel load of the cable and the volume pot. Model the pot as
// two resistors with the wiper driving the input impedance of the amp.
// Normalize current by sqrt(L/C) to avoid very small state variables.
struct Pickup : Module {
    static constexpr ModuleInfo info = {
        .name = "Pickup",
        .id = "com.suppleaudio.rack.pickup",
        .vendor = "Supple Audio",
        .description =
            "Load a guitar pickup with a cable and a volume pot before the first amp stage.",
        .tags = {"circuit", "filter", "guitar", "coil"}};

    Param coil =
        continuous("Coil H", 0.25, 12, 2.4)
            .curved(Curve::Log)
            .smoothed(12)
            .in("Coil")
            .help("Inductance in henries. A hotter wound pickup usually has a lower resonance.");
    Param copper = continuous("Wire k", 1, 30, 7.5)
                       .curved(Curve::Log)
                       .smoothed(12)
                       .in("Coil")
                       .help("Series winding resistance in kilohms.");
    Param cable =
        continuous("Cord pF", 50, 3000, 470)
            .curved(Curve::Log)
            .smoothed(12)
            .in("Coil")
            .help("Total shunt capacitance in picofarads, including the pickup winding and cable.");
    Param pot = continuous("Pot k", 50, 1000, 250)
                    .curved(Curve::Log)
                    .smoothed(12)
                    .in("Output")
                    .help("Total volume pot resistance in kilohms.");
    Param volume = percent("Volume", 85)
                       .smoothed(8)
                       .in("Output")
                       .help("Position of the volume wiper, from grounded to full signal.");
    Param inputZ = continuous("Amp k", 5, 2000, 470)
                       .curved(Curve::Log)
                       .smoothed(12)
                       .in("Output")
                       .help(
                           "Input impedance of the following stage in kilohms. Lower it to tame "
                           "the resonant peak.");

    Input in = audioIn("In").help(
        "Open-circuit pickup voltage. Try a vibrating string, a saw or a short impulse.");
    Output out = audioOut("Wiper").help("Voltage at the loaded volume wiper.");
    Output coilOut = audioOut("Coil").help("Voltage at the top of the pot, before attenuation.");

    struct State {
        double v = 0.0, j = 0.0;
    };
    Array<State, 16> voices;

    void process(int frames) {
        for (int c = 0; c < channels(); ++c) {
            auto& s = voices[c];
            for (int i = 0; i < frames; ++i) {
                const double l = coil.at(i, c);
                const double cap = cable.at(i, c) * 1.0e-12;
                const double z = sqrt(l / cap) * 0.001;
                const double g = 0.5 / (sampleRate() * sqrt(l * cap));
                const double tap = volume.at(i, c);
                const double total = pot.at(i, c);
                const double lower = total * tap;
                const double amp = inputZ.at(i, c);
                const double parallel = lower * amp / (lower + amp);
                const double load = total * (1.0 - tap) + parallel;
                const double a = 1.0 + g * copper.at(i, c) / z;
                const double b = 1.0 + g * z / load;
                const double v = (s.v * a + g * (s.j + g * in[c][i])) / (a * b + g * g);
                const double j = (s.j + g * (in[c][i] - v)) / a;
                s.v = 2.0 * v - s.v;
                s.j = 2.0 * j - s.j;
                out[c][i] = v * parallel / load;
                coilOut[c][i] = v;
            }
        }
    }
    void factoryPatches(Patches& p) {
        p.add("Double coil").set(coil, 5.8).set(copper, 13).set(pot, 500).set(volume, 72);
        p.add("Long cable").set(cable, 1200).set(inputZ, 180).set(volume, 63);
        p.add("Low impedance pedal").set(inputZ, 18).set(volume, 100);
    }
};
