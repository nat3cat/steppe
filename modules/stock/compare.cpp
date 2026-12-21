// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Compare : Module {
    static constexpr ModuleInfo info = {
        .name = "Window",
        .id = "com.suppleaudio.rack.compare",
        .vendor = "Supple Audio",
        .description = "Compare two moving voltages and catch entry into a narrow band.",
        .tags = {"logic", "gate", "comparator", "utility"}};

    Param center = continuous("Center", -8, 8, 0)
                       .help("Threshold added to B. With B empty, compare A to this value.");
    Param width = continuous("Width", 0, 4, 0.2)
                      .curved(Curve::Pow, 2)
                      .help("Full width of the Inside window, centered on B plus Center.");
    Param dead = continuous("Hyst", 0, 1, 0.01)
                     .curved(Curve::Pow, 2)
                     .help(
                         "Distance a signal must travel back before a gate releases. Use zero for "
                         "exact comparisons.");
    Input a = cvIn("A").help("Signal to watch, audio or CV.");
    Input b = cvIn("B").help("Moving reference, normally zero.");
    Output above = gateOut("Above").help(
        "High when A reaches or passes the threshold. Releases below it by Hyst.");
    Output below = gateOut("Below").help("The inverse of Above.");
    Output inside =
        gateOut("Inside").help("High in the window. Release is extended by Hyst at both ends.");
    Output enter = gateOut("Enter").help("A 1 ms trigger upon entering the window.");
    Output rise = gateOut("Rise").help("A 1 ms trigger when Above opens.");
    Output fall = gateOut("Fall").help("A 1 ms trigger when Above closes.");

    struct State {
        bool greater = false;
        bool within = false;
        Pulse up, down, entry;
    };
    Array<State, 16> state;
    void process(int frames) {
        for (int c = 0; c < channels(); ++c) {
            auto& s = state[c];
            for (int i = 0; i < frames; ++i) {
                const double d = a[c][i] - b[c][i] - center.at(i, c);
                const double h = dead.at(i, c);
                const bool high = d >= (s.greater ? -h : 0.0);
                const bool inBand = abs(d) <= 0.5 * width.at(i, c) + (s.within ? h : 0.0);
                if (high && !s.greater) s.up.fire();
                if (!high && s.greater) s.down.fire();
                if (inBand && !s.within) s.entry.fire();
                s.greater = high;
                s.within = inBand;
                above[c][i] = high ? 1.0 : 0.0;
                below[c][i] = high ? 0.0 : 1.0;
                inside[c][i] = inBand ? 1.0 : 0.0;
                rise[c][i] = s.up.next();
                fall[c][i] = s.down.next();
                enter[c][i] = s.entry.next();
            }
        }
    }
};
