// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Latch : Module {
    static constexpr ModuleInfo info = {
        .name = "Flip Flop",
        .id = "com.suppleaudio.rack.latch",
        .vendor = "Supple Audio",
        .description = "Store a gate, alternate on every hit or hold a decision until reset.",
        .tags = {"logic", "gate", "memory", "divider"}};

    Input clock =
        gateIn("Clock").help("A rise stores Data. With Data unpatched it flips the stored bit.");
    Input data =
        gateIn("Data").help("Gate to sample at Clock. Invert this feedback to divide by two.");
    Input setHigh = gateIn("Set").help("Force high while held, overriding Clock.");
    Input reset = gateIn("Reset").help("Force low while held. Reset wins over Set and Clock.");
    Output q = gateOut("Q").help("Stored bit, initially low.");
    Output inverse = gateOut("Not Q").help("Inverse of the stored bit.");
    Output onEdge = gateOut("Up").help("A 1 ms pulse when Q changes to high.");
    Output offEdge = gateOut("Down").help("A 1 ms pulse when Q changes to low.");

    struct State {
        bool bitOn = false;
        Trigger tick, sample, force, clear;
        Pulse up, down;
    };
    Array<State, 16> states;
    void process(int frames) {
        for (int c = 0; c < channels(); ++c) {
            auto& s = states[c];
            for (int i = 0; i < frames; ++i) {
                const bool before = s.bitOn;
                const bool tick = s.tick.rose(clock[c][i]);
                s.sample.rose(data[c][i]);
                s.force.rose(setHigh[c][i]);
                s.clear.rose(reset[c][i]);
                if (s.clear.high())
                    s.bitOn = false;
                else if (s.force.high())
                    s.bitOn = true;
                else if (tick)
                    s.bitOn = data.connected() ? s.sample.high() : !s.bitOn;
                if (!before && s.bitOn) s.up.fire();
                if (before && !s.bitOn) s.down.fire();
                q[c][i] = s.bitOn ? 1.0 : 0.0;
                inverse[c][i] = s.bitOn ? 0.0 : 1.0;
                onEdge[c][i] = s.up.next();
                offEdge[c][i] = s.down.next();
            }
        }
    }
};
