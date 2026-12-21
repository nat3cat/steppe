// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Match attacks rather than gate levels. One strike opens a window. An
// opposite strike closes it, a newer strike on the same side supersedes
// it, and two exact unisons take priority over any pending match.
struct Coincidence : Module {
    static constexpr ModuleInfo info = {
        .name = "Flam Window",
        .id = "com.suppleaudio.rack.coincidence",
        .vendor = "Supple Audio",
        .description = "Pair nearby strikes, catch the misses and measure who played ahead.",
        .tags = {"rhythm", "timing", "flam", "coincidence"}};

    Param window = milliseconds("Window", 0, 500, 32)
                       .help(
                           "Maximum gap in milliseconds, sampled at the first strike. Zero pairs "
                           "exact unisons only.");
    Input a = gateIn("A").help("The first player's attacks. Each rising edge can pair only once.");
    Input b = gateIn("B").help("The second player's attacks, before or after A.");
    Input reset =
        gateIn("Reset").help("A rise clears the pending strike, pulses and measurements.");

    Output pair = gateOut("Pair").help("A 1 ms pulse on the later of two matched strikes.");
    Output soloA =
        gateOut("Solo A").help("A alone when the window closes, or a new A replaces it.");
    Output soloB =
        gateOut("Solo B").help("B alone when the window closes, or a new B replaces it.");
    Output waiting = gateOut("Wait").help("High from the first strike until a match or timeout.");
    Output lag =
        cvOut("Lag").help("Held delay of B relative to A in window lengths. Negative means B led.");
    Output closeness = unipolarOut("Close").help(
        "Held proximity from 1 on an exact unison to 0 at the window edge.");

    struct Voice {
        Trigger left;
        Trigger right;
        Trigger restart;
        Pulse both;
        Pulse aloneA;
        Pulse aloneB;
        int side = 0;
        int age = 0;
        int limit = 0;
        double delta = 0.0;
        double weight = 0.0;
        void clear() {
            both.clear();
            aloneA.clear();
            aloneB.clear();
            side = 0;
            delta = 0.0;
            weight = 0.0;
        }
        void miss() {
            if (side == 1) aloneA.fire();
            if (side == -1) aloneB.fire();
            side = 0;
        }
        void match(double offset) {
            both.fire();
            delta = offset;
            weight = 1.0 - abs(offset);
            side = 0;
        }
    };
    Array<Voice, 16> voices;

    void process(int frames) {
        const double scale = sampleRate() / 1000.0;
        for (int c = 0; c < channels(); ++c) {
            Voice& v = voices[c];
            for (int i = 0; i < frames; ++i) {
                if (v.restart.rose(reset[c][i])) v.clear();
                const bool left = v.left.rose(a[c][i]);
                const bool right = v.right.rose(b[c][i]);
                if (left && right) {
                    v.miss();
                    v.match(0.0);
                } else if (left || right) {
                    const int side = left ? 1 : -1;
                    if (v.side == -side) {
                        v.match(1.0 * v.side * v.age / v.limit);
                    } else {
                        v.miss();
                        v.side = side;
                        v.age = 0;
                        v.limit = roundToInt(window.at(i, c) * scale);
                    }
                }
                // Give a strike on the final frame the chance to pair.
                // A zero window resolves on the frame that opened it.
                if (v.side != 0 && v.age >= v.limit) v.miss();
                if (v.side != 0) ++v.age;
                pair[c][i] = v.both.next();
                soloA[c][i] = v.aloneA.next();
                soloB[c][i] = v.aloneB.next();
                waiting[c][i] = v.side == 0 ? 0.0 : 1.0;
                lag[c][i] = v.delta;
                closeness[c][i] = v.weight;
            }
        }
    }
};
