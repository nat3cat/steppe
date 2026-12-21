// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Multiplying the absolute beat position by each fraction keeps very long
// cycles anchored through seeks. With a phase cable, count complete turns
// as well as the visible fraction so a denominator can span many ramps.
struct Ratios : Module {
    static constexpr ModuleInfo info = {
        .name = "Ratios",
        .id = "com.suppleaudio.rack.ratios",
        .vendor = "Supple Audio",
        .description =
            "Run two polyrhythms over different beat spans and catch their phase crossings.",
        .tags = {"clock", "polyrhythm", "phase", "polymeter"}};

    Param countA = integer("Count A", 1, 32, 3).in("A").help("Cycles of A in its beat span.");
    Param beatsA = integer("Beats A", 1, 32, 2).in("A").help("Beats to fit Count A into.");
    Param countB = integer("Count B", 1, 32, 5).in("B").help("Cycles of B in its beat span.");
    Param beatsB = integer("Beats B", 1, 32, 4).in("B").help("Beats to fit Count B into.");

    Input phase =
        phaseIn("Phase").help("One rising ramp per beat. Without a cable, follow the song.");
    Input run = gateIn("Run").normal(1.0).help(
        "Low mutes the lanes. High by default. Patch Run alongside Phase from Pulse Bank.");
    Input reset = gateIn("Reset").help("A rise makes this instant the start of both cycles.");

    Output rampA = phaseOut("Ramp A").help("Phase from 0 to 1 over one cycle of A.");
    Output rampB = phaseOut("Ramp B").help("Phase from 0 to 1 over one cycle of B.");
    Output tickA = gateOut("Tick A").help("A 1 ms pulse at each cycle of A.");
    Output tickB = gateOut("Tick B").help("A 1 ms pulse at each cycle of B.");
    Output spread = unipolarOut("Spread").help("0 when the ramps meet, 1 half a cycle apart.");
    Output meet =
        gateOut("Meet").help("A 1 ms pulse when one ramp laps the other. At unison, each tick.");

    struct Cycle {
        Pulse mark;
        double last = 0.0;
        double rate = 0.0;
        double read(double beats, double speed, bool start, double beatStep) {
            const double raw = beats * speed;
            // An exact boundary may be a few last bits either side of an integer.
            const double pos = abs(raw - round(raw)) < 1e-10 ? round(raw) : raw;
            const double whole = floor(pos);
            if (start || rate != speed) {
                // On a song locate the first frame may be the first
                // representable sample just beyond the boundary.
                const double since = speed > 0.0 ? pos - whole : ceil(pos) - pos;
                if (speed != 0.0 &&
                    (since == 0.0 || (start && since + 1e-10 < abs(speed) * beatStep)))
                    mark.fire();
            } else if (speed > 0.0 ? whole != floor(last) : ceil(pos) != ceil(last)) {
                mark.fire();
            }
            last = pos;
            rate = speed;
            return pos - whole;
        }
    };
    struct Voice {
        Trigger restart;
        Trigger enabled;
        Cycle left;
        Cycle right;
        Cycle difference;
        bool active = false;
        bool patched = false;
        double previous = 0.0;
        double turns = 0.0;
        double origin = 0.0;
    };
    Array<Voice, 16> voices;

    void process(int frames) {
        const Transport t = gridTransport();
        const bool cable = phase.connected();
        const double beatStep = cable ? 0.0 : t.tempo / 60.0 / sampleRate();
        for (int c = 0; c < channels(); ++c) {
            Voice& v = voices[c];
            for (int i = 0; i < frames; ++i) {
                const bool restart = v.restart.rose(reset[c][i]);
                v.enabled.rose(run[c][i]);
                const bool running = v.enabled.high() && (cable || t.playing);
                const bool start = !v.active || v.patched != cable || restart;
                if (start || !running) {
                    v.turns = 0.0;
                    v.origin = 0.0;
                    v.left.mark.clear();
                    v.right.mark.clear();
                    v.difference.mark.clear();
                }
                v.active = running;
                v.patched = cable;
                if (!running) continue;
                double pos = t.beats + (t.offset + i) * t.tempo / 60.0 / sampleRate();
                if (cable) {
                    const double x = clamp(phase[c][i], 0.0, 1.0);
                    if (!start && x < v.previous - 0.5) v.turns += 1.0;
                    v.previous = x;
                    pos = v.turns + x;
                }
                if (restart) v.origin = pos;
                const double elapsed = pos - v.origin;
                const double a = round(countA.at(i, c)) / round(beatsA.at(i, c));
                const double b = round(countB.at(i, c)) / round(beatsB.at(i, c));
                rampA[c][i] = v.left.read(elapsed, a, start, beatStep);
                rampB[c][i] = v.right.read(elapsed, b, start, beatStep);
                const double d = v.difference.read(elapsed, a - b, start, beatStep);
                spread[c][i] = 2.0 * min(d, 1.0 - d);
                const double tick = v.left.mark.next();
                tickA[c][i] = tick;
                tickB[c][i] = v.right.mark.next();
                const double crossing = v.difference.mark.next();
                meet[c][i] = a == b ? tick : crossing;
            }
        }
    }
    void factoryPatches(Patches& p) {
        p.add("Seven against five").set(countA, 7).set(beatsA, 1).set(countB, 5).set(beatsB, 1);
        p.add("Five over two bars").set(countA, 5).set(beatsA, 8).set(countB, 3).set(beatsB, 4);
        p.add("Slow overtake").set(countA, 16).set(beatsA, 8).set(countB, 15).set(beatsB, 8);
    }
};
