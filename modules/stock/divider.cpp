// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Each stage describes a residue class. Composing those classes gives a
// closed form for the slowest cycle, including its pickup, at any song beat.
struct Divider : Module {
    static constexpr ModuleInfo info = {
        .name = "Clock Tree",
        .id = "com.suppleaudio.rack.divider",
        .vendor = "Supple Audio",
        .description =
            "Divide a clock in parallel or in stages, with a pickup before the slow pulse.",
        .tags = {"clock", "divider", "counter"}};

    Param route = choice("Route", {"Parallel", "Branch", "Chain"}, 0)
                      .in("Routing")
                      .help(
                          "Parallel feeds all from Clock. Branch feeds B and C from A. Chain feeds "
                          "C from B too.");
    Param divA =
        integer("A", 1, 32, 2).in("Divisors").help("Pass one input tick in this many to A.");
    Param divB =
        integer("B", 1, 32, 3).in("Divisors").help("Pass one tick of B's source in this many.");
    Param divC =
        integer("C", 1, 32, 4).in("Divisors").help("Pass one tick of C's source in this many.");
    Param delayA = integer("Shift A", 0, 31, 0)
                       .in("Offsets")
                       .help("Delay A by input ticks, wrapping at its divisor.");
    Param delayB = integer("Shift B", 0, 31, 0)
                       .in("Offsets")
                       .help("Delay B by ticks of its own source, wrapping at B.");
    Param delayC = integer("Shift C", 0, 31, 0)
                       .in("Offsets")
                       .help("Delay C by ticks of its own source, wrapping at C.");
    Input clock = gateIn("Clock").help("One step per rise. Without a cable, use song sixteenths.");
    Input reset = gateIn("Reset").help(
        "Count the next rising tick as the first, including one arriving now.");

    Output a = gateOut("A").help("A 1 ms pulse from the first divider.");
    Output b = gateOut("B").help("A 1 ms pulse from the second divider.");
    Output cOut = gateOut("C").withKey("c").help("A 1 ms pulse from the third divider.");
    Output cue = gateOut("Cue").help("One input tick before C at the current settings.");
    Output progress = unipolarOut("To C").help(
        "Staircase from 0 at C to 1 at its pickup. Always 0 when C fires every step.");

    struct Voice {
        Trigger edge;
        Trigger restart;
        Pulse pa;
        Pulse pb;
        Pulse pc;
        Pulse pickup;
        double count = -1.0;
        double origin = 0.0;
        double last = 0.0;
        double progress = 0.0;
        bool playing = false;
        bool armed = false;
        void clear() {
            pa.clear();
            pb.clear();
            pc.clear();
            pickup.clear();
            progress = 0.0;
        }
        int place(double n, int period, int start) const {
            return wrap(toInt(fmod(n, period)) - start, period);
        }
    };
    Array<Voice, 16> voices;

    void process(int frames) {
        const Transport t = gridTransport();
        const double stepPerFrame = 4.0 * t.tempo / 60.0 / sampleRate();
        const bool cable = clock.connected();
        for (int c = 0; c < channels(); ++c) {
            Voice& v = voices[c];
            for (int i = 0; i < frames; ++i) {
                bool step = v.edge.rose(clock[c][i]);
                const bool restart = v.restart.rose(reset[c][i]);
                if (restart) v.armed = true;
                if (restart) {
                    v.count = -1.0;
                    v.clear();
                }
                double n = 0.0;
                if (cable) {
                    v.armed = false;
                    v.playing = false;
                    if (step) v.count += 1.0;
                    n = v.count;
                } else {
                    if (!t.playing) {
                        if (v.playing) v.clear();
                        v.playing = false;
                        v.origin = 0.0;
                        continue;
                    }
                    const double pos =
                        4.0 * (t.beats + (t.offset + i) * t.tempo / 60.0 / sampleRate());
                    const double cell = floor(pos + 1e-10);
                    step = v.playing ? cell != v.last : floor(pos - stepPerFrame + 1e-10) != cell;
                    // Anchor on the actual edge, even if it falls a fraction
                    // of a frame after the mathematical step boundary.
                    if (step && v.armed) {
                        v.origin = cell;
                        v.armed = false;
                    }
                    v.playing = true;
                    v.last = cell;
                    n = cell - v.origin;
                }
                if (step) {
                    const int mode = roundToInt(route.at(i, c));
                    const int da = roundToInt(divA.at(i, c));
                    const int db = roundToInt(divB.at(i, c));
                    const int dc = roundToInt(divC.at(i, c));
                    const int sa = imod(roundToInt(delayA.at(i, c)), da);
                    const int sb = imod(roundToInt(delayB.at(i, c)), db);
                    const int sc = imod(roundToInt(delayC.at(i, c)), dc);
                    const int periodB = mode == 0 ? db : da * db;
                    const int startB = mode == 0 ? sb : sa + da * sb;
                    const int stride = mode == 0 ? 1 : (mode == 1 ? da : periodB);
                    const int startC = (mode == 0 ? 0 : (mode == 1 ? sa : startB)) + stride * sc;
                    const int periodC = stride * dc;
                    const int inC = v.place(n, periodC, startC);
                    if (v.place(n, da, sa) == 0) v.pa.fire();
                    if (v.place(n, periodB, startB) == 0) v.pb.fire();
                    if (inC == 0) v.pc.fire();
                    if (inC == periodC - 1) v.pickup.fire();
                    v.progress = inC * 1.0 / max(1, periodC - 1);
                }
                a[c][i] = v.pa.next();
                b[c][i] = v.pb.next();
                cOut[c][i] = v.pc.next();
                cue[c][i] = v.pickup.next();
                progress[c][i] = v.progress;
            }
        }
    }
    void factoryPatches(Patches& p) {
        p.add("Three two bars").set(route, "chain").set(divC, 2);
        p.add("Offbeat branches").set(route, "branch").set(delayA, 1).set(delayC, 2);
        p.add("Three long walks")
            .set(divA, 5)
            .set(divB, 7)
            .set(divC, 11)
            .set(delayB, 2)
            .set(delayC, 3);
    }
};
