// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// A series RLC in normalized energy coordinates. The states are voltage
// on C and current times sqrt(L/C). Solve the two trapezoidal integrators
// together, so tuning an underdamped circuit never needs a delay in its loop.
struct Inductor : Module {
    static constexpr ModuleInfo info = {
        .name = "Inductor",
        .id = "com.suppleaudio.rack.inductor",
        .vendor = "Supple Audio",
        .description = "Ring a series RLC network and listen across any of its three parts.",
        .tags = {"circuit", "filter", "resonator", "rlc"}};

    Param coil =
        continuous("L mH", 0.2, 5000, 10)
            .curved(Curve::Log)
            .smoothed(8)
            .help("Coil inductance in millihenries. Larger coils tune down and ring longer.");
    Param cap =
        continuous("C uF", 0.001, 100, 1)
            .curved(Curve::Log)
            .smoothed(8)
            .help("Capacitance in microfarads. Increasing it lowers the resonance and its Q.");
    Param loss = continuous("R ohm", 1, 5000, 150)
                     .curved(Curve::Log)
                     .smoothed(8)
                     .help("Series resistance in ohms. Decrease to ring, with Q limited to 12.");
    Input in = audioIn("In").help("Source voltage. A short pulse rings the network.");
    Output low = audioOut("Cap").help("Voltage across the capacitor, a resonant low pass.");
    Output band =
        audioOut("Loss").help("Voltage across the resistance, a band pass with unity peak.");
    Output high = audioOut("Coil").help(
        "Voltage across the coil, a resonant high pass. All three taps sum to In.");
    Output notch = audioOut("Notch").help("Cap and Coil together cancel at resonance.");

    struct Circuit {
        double voltage = 0.0, current = 0.0;
    };
    Array<Circuit, 16> state;
    void process(int frames) {
        for (int c = 0; c < channels(); ++c) {
            auto& s = state[c];
            for (int i = 0; i < frames; ++i) {
                const double l = 0.001 * coil.at(i, c);
                const double f = 0.000001 * cap.at(i, c);
                const double damping = clamp(loss.at(i, c) * sqrt(f / l), 1.0 / 12.0, 1000.0);
                const double g = 0.5 / (sampleRate() * sqrt(l * f));
                const double x = in[c][i];
                const double j = (s.current + g * (x - s.voltage)) / (1.0 + g * (g + damping));
                const double v = s.voltage + g * j;
                s.voltage = 2.0 * v - s.voltage;
                s.current = 2.0 * j - s.current;
                low[c][i] = v;
                band[c][i] = j * damping;
                high[c][i] = x - v - j * damping;
                notch[c][i] = x - j * damping;
            }
        }
    }
    void factoryPatches(Patches& p) {
        p.add("Muted coil").set(coil, 100).set(cap, 2.2).set(loss, 340);
        p.add("High chime").set(coil, 10).set(cap, 0.1).set(loss, 130);
    }
};
