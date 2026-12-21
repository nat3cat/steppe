// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// An integrating pulse divider. A group borrows its hits up front.
// Subsequent clock edges pay them back in fractional hits, so bunching
// the pulses never changes the long-term density. No coin tosses.
struct Density : Module {
    static constexpr ModuleInfo info = {
        .name = "Pulse Density",
        .id = "com.suppleaudio.rack.density",
        .vendor = "Supple Audio",
        .description = "Turn a changing level into a measured share of ticks, singly or in groups.",
        .tags = {"rhythm", "density", "divider", "song"}};

    Param density =
        percent("Density", 37.5)
            .help("Average share of ticks played, scaled by Level. Half plays one in two.");
    Param group = integer("Group", 1, 16, 1)
                      .help(
                          "Consecutive hits per group. An opened group plays to the end, even if "
                          "Density falls.");
    Param offset = percent("Wait", 0).help(
        "After reset, collect this fraction of a group before starting. Zero starts on the first "
        "positive tick.");
    Param source = choice("Source", {"Song", "Free"}, 0)
                       .help("Use song sixteenths or a free grid in Hz. A Clock cable takes over.");
    Param rate = frequency("Rate", 0.1, 250, 12)
                     .activeWhen(source, {"Free"})
                     .help("Free grid ticks per second.");

    Input clock =
        gateIn("Clock").help("Optional external tick. Density is read at each rising edge.");
    Input level = unipolarIn("Level").normal(1.0).help(
        "Multiply Density by this level, from 0 to 1. Defaults to 1.");
    Input reset = gateIn("Reset").help(
        "Clear the accumulated level and group. The next tick can arrive at once.");

    Output gate = gateOut("Gate").help("A 1 ms pulse on every chosen tick.");
    Output rest = gateOut("Rest").help("A 1 ms pulse on each skipped tick.");
    Output first = gateOut("First").help("Pulse only at the start of each group.");
    Output last = gateOut("Last").help("Pulse only at the end of each group.");
    Output charge = unipolarOut("Charge").help(
        "Rises to 1 as the next group is earned, then drops when it starts.");

    struct Voice {
        Trigger edge;
        Trigger restart;
        Pulse hit;
        Pulse space;
        Pulse head;
        Pulse tail;
        double bank = 0.0;
        double phase = 1.0;
        double cell = 0.0;
        int left = 0;
        int size = 1;
        int mode = -1;
        void clear(int groupSize, double wait) {
            hit.clear();
            space.clear();
            head.clear();
            tail.clear();
            phase = 1.0;
            left = 0;
            size = groupSize;
            bank = -wait * size;
        }
        void step(double amount, int cluster) {
            bank += amount;
            if (left == 0 && bank > 1e-10) {
                size = cluster;
                bank -= size;
                left = size;
                head.fire();
            }
            if (left > 0) {
                hit.fire();
                --left;
                if (left == 0) tail.fire();
            } else {
                space.fire();
            }
        }
    };
    Array<Voice, 16> voices;

    void process(int frames) {
        const Transport t = gridTransport();
        const double stepPerFrame = 4.0 * t.tempo / 60.0 / sampleRate();
        for (int c = 0; c < channels(); ++c) {
            Voice& v = voices[c];
            for (int i = 0; i < frames; ++i) {
                const int mode = clock.connected() ? 2 : roundToInt(source.at(i, c));
                const bool changed = v.mode != mode;
                const bool start = v.restart.rose(reset[c][i]) || changed;
                bool tick = v.edge.rose(clock[c][i]);
                if (mode == 0 && !t.playing) {
                    v.mode = -1;
                    continue;
                }
                if (start) v.clear(roundToInt(group.at(i, c)), offset.at(i, c));
                v.mode = mode;
                if (mode == 0) {
                    const double pos =
                        4.0 * (t.beats + (t.offset + i) * t.tempo / 60.0 / sampleRate());
                    const double cell = floor(pos + 1e-10);
                    tick = changed ? floor(pos - stepPerFrame + 1e-10) != cell : cell != v.cell;
                    v.cell = cell;
                } else if (mode == 1) {
                    tick = v.phase >= 1.0 - 1e-10;
                    if (tick) v.phase = max(0.0, v.phase - 1.0);
                    v.phase += rate.at(i, c) / sampleRate();
                }
                if (tick)
                    v.step(density.at(i, c) * clamp(level[c][i], 0.0, 1.0),
                           roundToInt(group.at(i, c)));
                gate[c][i] = v.hit.next();
                rest[c][i] = v.space.next();
                first[c][i] = v.head.next();
                last[c][i] = v.tail.next();
                charge[c][i] = clamp(1.0 + v.bank / v.size, 0.0, 1.0);
            }
        }
    }
    void factoryPatches(Patches& p) {
        p.add("Two and six").set(density, 25).set(group, 2);
        p.add("Answering triplets").set(density, 50).set(group, 3).set(offset, 50);
        p.add("Free clusters").set(source, "free").set(rate, 38).set(density, 28).set(group, 5);
    }
};
