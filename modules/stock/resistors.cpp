// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Conductances add at a passive summing node. The spare tap gives the
// voltage across the first resistor, useful as a null or feedback signal.
struct Resistors : Module {
    static constexpr ModuleInfo info = {
        .name = "Resistor Pair",
        .id = "com.suppleaudio.rack.resistors",
        .vendor = "Supple Audio",
        .description =
            "Mix two voltages through resistors, or leave B unpatched for a voltage divider.",
        .tags = {"circuit", "mixer", "utility"}};

    Param ra =
        continuous("A kOhm", 0.1, 1000, 10)
            .curved(Curve::Log)
            .smoothed(5)
            .help("Resistance from A to the junction in kilohms. Smaller gives A more weight.");
    Param rb = continuous("B kOhm", 0.1, 1000, 10)
                   .curved(Curve::Log)
                   .smoothed(5)
                   .help("Resistance from the junction to B or ground, in kilohms.");
    Param load = continuous("Load k", 0.1, 10000, 100)
                     .curved(Curve::Log)
                     .smoothed(5)
                     .help("Extra load to ground in kilohms when Loaded is on.");
    Param loaded = toggle("Load", false).help("Connect the load resistor to ground.");
    Input a = audioIn("A").help("First source, audio or CV.");
    Input b = audioIn("B").help("Second source, normally ground.");
    Output node = audioOut("Node").help("Junction voltage. Patch to the next stage.");
    Output drop = audioOut("Drop").help("A minus Node, the drop across the first resistor.");
    Output share = unipolarOut("A wt").help("A's fraction at the junction, even with no signal.");

    void process(int frames) {
        for (int c = 0; c < channels(); ++c)
            for (int i = 0; i < frames; ++i) {
                const double ga = 1.0 / ra.at(i, c);
                const double gb = 1.0 / rb.at(i, c);
                const double g = ga + gb + (loaded.on() ? 1.0 / load.at(i, c) : 0.0);
                const double v = (ga * a[c][i] + gb * b[c][i]) / g;
                node[c][i] = v;
                drop[c][i] = a[c][i] - v;
                share[c][i] = ga / g;
            }
    }
    void factoryPatches(Patches& p) {
        p.add("Ten to one pad").set(ra, 90);
        p.add("Low impedance load").set(load, 4.7).set(loaded, true);
    }
};
