// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Parameters in groups and rows, for test_groups.cpp: as C++ and both ways the
// compiler runs it.
constexpr int kBands = 3;

struct Band {
    Param on = toggle("On", true).defaults({1, 1, 0});
    Param shape = choice("Shape", {"Bell", "High Shelf"}, 0).activeWhen(on);
    Param freq = frequency("Frequency", 20, 20000, 1000).defaults({100, 1000, 8000}).activeWhen(on);
    Param gain = decibels("Gain", -24, 24, 0).withKey("level").smoothed(5).activeWhen(on);
    Param q = ratio("Q", 0.1, 10, 0.7)
                  .in("Fine")
                  .modulated()
                  .activeWhen(on)
                  .activeWhen(shape, {"Bell"})
                  .help("How narrow.");

    double amount() const { return gain * 0.5; }
};

struct Groups : Effect {
    static constexpr Info info = {.name = "Groups", .id = "com.example.groups"};
    Param trim = decibels("Trim", -12, 12, -1);
    Group<Band, kBands> bands = group("Band");
    Group<Band, kBands> fine = group("Fine Band", "fb");
    Params<4> steps = semitones("Step", -24, 24, 0).defaults({0, 3, 7, 12}).activeAbove(trim, -6);
    Array<double, kBands> sum;
    double seen = 0.0;

    const Param& level(int k) { return bands[k].gain; }

    void factoryPatches(Patches& p) {
        p.add("Loud").set(bands[1].gain, 6).set(bands[2].on, 1).set(fine[0].shape, "high_shelf");
    }

    double weigh(const Band& b) { return b.on ? b.freq * 0.001 + b.amount() : -b.q; }

    void update() {
        seen = steps[2] + 0.5 * steps[3] + steps[4];
        for (const Band& b : bands) seen += weigh(b);
        for (int k = 0; k < fine.size(); ++k)
            if (fine[k].freq.changed()) seen += 0.25 * fine[k].freq;
        // Outside the group: a spare that reads zero.
        seen += bands[9].freq + (bands[-1].on ? 100.0 : 0.5);
    }
    void process(Block& io) {
        const auto& middle = bands[1];
        for (int i = 0; i < io.frames; ++i)
            for (int c = 0; c < io.channels; ++c) {
                double x = io[c][i] * trim.value();
                for (int k = 0; k < kBands; ++k) x += bands[k].gain.at(i) * 1e-3 + level(k) * 1e-4;
                io[c][i] =
                    x + seen * 1e-3 + middle.q * 1e-2 + (middle.shape.index() == 1 ? 1.0 : 0.0);
            }
    }
};
