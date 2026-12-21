// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Normalize the unloaded plate voltage to 1. A rounded positive part
// models the cutoff knee. Conduction follows a three-halves law and falls
// with the plate voltage. Solve the load line on [0, rail] by Newton from
// the upper end. The residual is increasing and convex on this interval.
double plateAt(double grid, double rail, double load) {
    double p = rail;
    for (int k = 0; k < 7; ++k) {
        const double field = grid + p;
        const double radius = sqrt(field * field + 0.0064);
        const double u = 0.5 * (field + radius);
        const double slope = load * u * sqrt(u);
        const double error = p * (1.0 + slope) - rail;
        const double delta = error / (1.0 + slope * (1.0 + 1.5 * p / radius));
        p -= delta;
        if (abs(delta) < 1.0e-8) break;
    }
    return clamp(p, 0.0, rail);
}

struct Tube : Module {
    static constexpr ModuleInfo info = {
        .name = "Triode",
        .id = "com.suppleaudio.rack.tube",
        .vendor = "Supple Audio",
        .description =
            "Drive a tube into cutoff, starve the plate or let a loud hit shift the grid bias.",
        .tags = {"circuit", "tube", "overdrive", "valve"}};

    Param drive = decibels("Drive", -24, 36, 6)
                      .smoothed(8)
                      .in("Grid")
                      .help("Gain at the grid before bias and blocking.");
    Param bias =
        percent("Bias", -8, -100, 75)
            .smoothed(10)
            .in("Grid")
            .help(
                "Grid offset as a fraction of the full plate swing. Negative moves toward cutoff.");
    Param blocking = percent("Block", 18)
                         .smoothed(10)
                         .in("Grid")
                         .help(
                             "Positive peaks charge the grid capacitor and briefly push the "
                             "operating point toward cutoff.");
    Param recovery =
        milliseconds("Recover", 1, 2000, 65)
            .in("Grid")
            .help("Grid leak time constant. Lengthen it to hear the note sag after a hard attack.");
    Param load = continuous("Load", 0.1, 12, 2.5)
                     .curved(Curve::Log)
                     .smoothed(10)
                     .in("Plate")
                     .help("Relative plate resistance. Larger loads pull the idle voltage down.");
    Param trim = decibels("Trim", -36, 12, 1)
                     .smoothed(8)
                     .in("Plate")
                     .help("Gain on the inverted plate signal. Does not affect the current tap.");
    Param oversample = toggle("4x", false)
                           .in("Plate")
                           .help("Run the tube and charge model at four times the project rate.");

    Input in = audioIn("In").help(
        "Signal presented to the grid. Use a Capacitor between stages to remove DC.");
    Input rail = unipolarIn("Rail").normal(1.0).help(
        "Available supply voltage, from zero to one. Patch Rail from Power Supply here.");
    Output out = audioOut("Plate").help(
        "Inverting output relative to the idle plate voltage. Hard playing can leave a DC offset.");
    Output current = unipolarOut("Draw").help(
        "Normalized voltage lost across the load, including idle draw. Patch to Load on Power "
        "Supply.");
    Output charge =
        unipolarOut("Charge").help("Grid charge that is pushing this voice toward cutoff.");

    struct Valve {
        double memory = 0.0;
        Oversampler rate;
        double tick(double x, double offset, double release, double attack, double amount,
                    double supply, double resistance) {
            // Measure grid current above its quiescent value. A high static
            // bias alone must never charge the AC coupling path.
            const double target = amount * clamp(x + min(0.0, offset - 0.35), 0.0, 1.0);
            memory += (target - memory) * (target > memory ? attack : release);
            return plateAt(x + offset - memory, supply, resistance);
        }
    };
    Array<Valve, 16> valves;
    bool high = false;
    void prepare() {
        for (auto& v : valves) v.rate.prepare(4);
    }
    void process(int frames) {
        if (high && !oversample.on())
            for (auto& v : valves) v.rate.clear();
        high = oversample.on();
        const double ms = 1000.0 / (sampleRate() * (high ? 4.0 : 1.0));
        const double attack = 1.0 - exp(-ms / 0.4);
        for (int c = 0; c < channels(); ++c) {
            auto& v = valves[c];
            for (int i = 0; i < frames; ++i) {
                const double x = clamp(in[c][i], -8.0, 8.0) * dbToGain(drive.at(i, c));
                const double b = bias.at(i, c);
                const double r = load.at(i, c);
                const double supply = clamp(rail[c][i], 0.0, 1.0);
                const double leak = 1.0 - exp(-ms / recovery.at(i, c));
                const double amount = blocking.at(i, c);
                const double idle = plateAt(b, supply, r);
                double draw = 0.0;
                double y = 0.0;
                if (high) {
                    v.rate.up(x);
                    for (int k = 0; k < 4; ++k) {
                        const double p =
                            v.tick(v.rate.sample(k), b, leak, attack, amount, supply, r);
                        draw += 0.25 * (supply - p);
                        v.rate.set(k, p - idle);
                    }
                    y = v.rate.down();
                } else {
                    const double p = v.tick(x, b, leak, attack, amount, supply, r);
                    draw = supply - p;
                    y = p - idle;
                }
                out[c][i] = y * dbToGain(trim.at(i, c));
                current[c][i] = draw;
                charge[c][i] = v.memory;
            }
        }
    }
    void factoryPatches(Patches& p) {
        p.add("First gain stage").set(drive, -6).set(bias, -15).set(trim, 4).set(blocking, 0);
        p.add("Starved plate").set(drive, 16).set(bias, -65).set(load, 7).set(trim, -2);
        p.add("Slow recovery").set(drive, 12).set(blocking, 85).set(recovery, 280);
    }
};
