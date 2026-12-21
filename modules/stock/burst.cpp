// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// A roll occupies [0, span). Schedule each boundary from its absolute
// fraction of the span. Rounding individual intervals instead would make
// a sequence of rolls drift. The end pulse can hand off to another roll.
struct Burst : Module {
    static constexpr ModuleInfo info = {
        .name = "Ratchet Roll",
        .id = "com.suppleaudio.rack.burst",
        .vendor = "Supple Audio",
        .description = "Fit a swelling or accelerating roll into a fixed time or a measured beat.",
        .tags = {"rhythm", "ratchet", "burst", "roll"}};

    Param count =
        integer("Count", 1, 32, 4)
            .in("Timing")
            .help(
                "Hits in a roll. Very short rolls fit as many separate 1 ms triggers as possible.");
    Param time = milliseconds("Time", 2, 4000, 180)
                     .in("Timing")
                     .help("Whole roll in milliseconds, used until two Clock rises give a period.");
    Param span = percent("Span", 100, 5, 400)
                     .in("Timing")
                     .help("Roll length as a share of the measured Clock period.");
    Param bend = percent("Bend", 0, -95, 95)
                     .in("Gesture")
                     .help("Positive speeds up towards the end. Negative opens the gaps.");
    Param width = percent("Width", 45, 1, 95)
                      .in("Gesture")
                      .help("Gate length as a share of the interval after each hit.");
    Param swell = percent("Swell", -50, -100, 100)
                      .in("Gesture")
                      .help("Positive makes a crescendo. Negative softens the last hits.");

    Input gate = gateIn("Gate").help(
        "A rise starts a roll and replaces an unfinished one. Knobs are sampled here.");
    Input clock = gateIn("Clock").help(
        "Optional pulse train to measure the roll span. Gate still starts the roll.");
    Input touch =
        unipolarIn("Touch").normal(1.0).help("Peak velocity sampled at the start. Defaults to 1.");
    Input reset = gateIn("Reset").help(
        "Cancel the roll and forget the measured clock before reading new attacks.");

    Output out =
        gateOut("Out").help("One variable-length gate per hit, with a gap before the next.");
    Output hit = gateOut("Hit").help("One 1 ms pulse per hit.");
    Output velocity = unipolarOut("Level").help("Velocity of the last hit, held between hits.");
    Output phase = phaseOut("Phase").help("A straight ramp from 0 to 1 over the entire roll.");
    Output end = gateOut("End").help(
        "A 1 ms pulse exactly after the final interval. Interrupted rolls have no End.");

    struct Voice {
        Trigger start;
        Trigger reference;
        Trigger restart;
        Pulse note;
        Pulse strike;
        Pulse done;
        int elapsed = -1;
        int period = 0;
        int position = 0;
        int total = 0;
        int parts = 1;
        int index = 0;
        int next = 0;
        double curve = 0.0;
        double duty = 0.0;
        double accent = 0.0;
        double peak = 0.0;
        double level = 0.0;
        void clear() {
            note.clear();
            strike.clear();
            done.clear();
            elapsed = -1;
            period = 0;
            total = 0;
            level = 0.0;
        }
        void play(int gap) {
            const double progress = parts > 1 ? index * 1.0 / (parts - 1) : 0.0;
            const double quiet = accent > 0.0 ? 1.0 - progress : progress;
            level = parts == 1 ? peak : peak * (1.0 - quiet * abs(accent) * 0.95);
            ++index;
            const double x = index * 1.0 / parts;
            const int target = roundToInt(total * (x + curve * x * (1.0 - x)));
            // Reserve a full trigger and one low frame for every remaining hit.
            next = clamp(target, position + gap, total - (parts - index) * gap);
            const int space = next - position;
            note.fire(clamp(roundToInt(duty * space), 1, space - 1));
            strike.fire();
        }
    };
    Array<Voice, 16> voices;

    void process(int frames) {
        const int gap = ceilToInt(sampleRate() * 0.001) + 1;
        const int limit = roundToInt(sampleRate() * 60.0);
        for (int c = 0; c < channels(); ++c) {
            Voice& v = voices[c];
            for (int i = 0; i < frames; ++i) {
                if (v.restart.rose(reset[c][i])) v.clear();
                if (v.reference.rose(clock[c][i])) {
                    if (v.elapsed > 0) v.period = v.elapsed;
                    v.elapsed = 0;
                }
                if (v.elapsed >= 0) v.elapsed = min(limit, v.elapsed + 1);
                if (v.total > 0 && v.position == v.total) {
                    v.done.fire();
                    v.total = 0;
                }
                if (v.start.rose(gate[c][i])) {
                    const double duration = clock.connected() && v.period > 0
                                                ? span.at(i, c) * v.period
                                                : time.at(i, c) * sampleRate() / 1000.0;
                    v.total = max(gap, roundToInt(duration));
                    v.parts = min(roundToInt(count.at(i, c)), idiv(v.total, gap));
                    v.curve = bend.at(i, c);
                    v.duty = width.at(i, c);
                    v.accent = swell.at(i, c);
                    v.peak = clamp(touch[c][i], 0.0, 1.0);
                    v.position = 0;
                    v.index = 0;
                    v.next = 0;
                }
                if (v.total > 0) {
                    if (v.position == v.next) v.play(gap);
                    phase[c][i] = v.position * 1.0 / v.total;
                    ++v.position;
                }
                out[c][i] = v.note.next();
                hit[c][i] = v.strike.next();
                velocity[c][i] = v.level;
                end[c][i] = v.done.next();
            }
        }
    }
    void factoryPatches(Patches& p) {
        p.add("Brush pickup").set(count, 5).set(time, 126).set(bend, 64).set(swell, 90);
        p.add("Loose rebound")
            .set(count, 8)
            .set(time, 520)
            .set(bend, -72)
            .set(swell, -85)
            .set(width, 15);
        p.add("Triplet relay").set(count, 3).set(span, 50).set(swell, 0).set(width, 68);
    }
};
