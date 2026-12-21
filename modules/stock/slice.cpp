// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Slice : Module {
    static constexpr ModuleInfo info = {
        .name = "Slice",
        .id = "com.suppleaudio.rack.slice",
        .vendor = "Supple Audio",
        .description =
            "Slice a loop into beats, reverse or stutter the cuts and drive one or more Reels.",
        .tags = {"sampler", "glitch", "slicer", "rhythm"}};

    Param count = integer("Slices", 1, 32, 8)
                      .in("Cuts")
                      .help("Divide the take into this many whole-frame slices.");
    Param first = integer("First", 1, 32, 1)
                      .in("Cuts")
                      .help("Starting slice, wrapping to fit the number of cuts.");
    Param step = integer("Step", -16, 16, 1)
                     .in("Cuts")
                     .help("How far to jump each time. Zero stutters on one slice.");
    Param take = milliseconds("Take", 10, 4000, 1000)
                     .in("Head")
                     .help("Full recording length in ms when Span is empty.");
    Param tune = semitones("Tune", -24, 24, 0)
                     .in("Head")
                     .smoothed(8)
                     .help("Speed of the read head in semitones.");
    Param edge = milliseconds("Edge", 0, 20, 2)
                     .in("Head")
                     .smoothed(8)
                     .help("Fade at each cut in ms for the Level output.");

    Input span =
        unipolarIn("Span").help("Duration from Reel, 1 for four seconds. Zero waits for a take.");
    Input clock = gateIn("Clock").help(
        "Step on a rise and repeat until the next. Empty advances at each cut.");
    Input reset =
        gateIn("Reset").help("Return to First. A simultaneous clock plays it immediately.");
    Input pick = unipolarIn("Pick").help(
        "Choose the next slice directly, 0 first to 1 last, overriding Step.");
    Input reverse = gateIn("Back").help("Read backwards if high at the start of a slice.");
    Input pitch =
        pitchIn("Pitch").help("Speed in octaves, 0 for original speed. Total range -3 to +2.");
    Output address = phaseOut("Address").help(
        "Absolute position. Patch to Reel Address with its full range selected.");
    Output phase = phaseOut("Phase").help("Progress through each slice, always advancing.");
    Output level =
        unipolarOut("Level").help("Send to a VCA after Reel for soft edges between cuts.");
    Output hit = gateOut("Hit").help("1 ms trigger for every cut, including repeated slices.");

    struct Reader {
        Trigger tick;
        Trigger home;
        Trigger back;
        Pulse pulse;
        int relative = 0;
        int total = 0;
        int start = 0;
        int length = 1;
        double age = 0.0;
        bool backwards = false;
    };
    Array<Reader, 16> reader;

    void cut(Reader& r, int frames, int c, int i) {
        r.total = frames;
        int n = min(frames, roundToInt(count.at(i, c)));
        int index = wrap(roundToInt(first.at(i, c)) - 1 + r.relative, n);
        if (pick.connected()) index = floorToInt(clamp(pick[c][i], 0.0, 1.0) * n);
        index = min(n - 1, index);
        r.relative = wrap(r.relative + roundToInt(step.at(i, c)), n);
        // Adjacent slices share the same rounded boundary. Even with an odd
        // frame count a straight pass visits every frame exactly once.
        r.start = idiv(index * frames, n);
        r.length = idiv((index + 1) * frames, n) - r.start;
    }

    void process(int frames) {
        double sr = sampleRate();
        for (int c = 0; c < channels(); ++c) {
            auto& r = reader[c];
            for (int i = 0; i < frames; ++i) {
                bool advance = r.tick.rose(clock[c][i]);
                bool restart = r.home.rose(reset[c][i]);
                r.back.rose(reverse[c][i]);
                double seconds =
                    span.connected() ? 4.0 * clamp(span[c][i], 0.0, 1.0) : take.at(i, c) * 0.001;
                int total = roundToInt(seconds * sr);
                if (restart || total == 0) {
                    r.total = 0;
                    r.relative = 0;
                    r.pulse.clear();
                }
                if (total == 0) continue;
                if (advance || (r.total == 0 && !clock.connected())) {
                    cut(r, total, c, i);
                    r.age = 0.0;
                    r.backwards = r.back.high();
                    r.pulse.fire();
                }
                if (r.total == 0) continue;
                if (r.age >= r.length) {
                    // At the fastest rate a single step can cross up to
                    // four one-frame cuts. Visit each boundary in order.
                    while (r.age >= r.length) {
                        r.age -= r.length;
                        if (!clock.connected()) cut(r, total, c, i);
                    }
                    r.backwards = r.back.high();
                    r.pulse.fire();
                }
                double t = min(r.age, r.length - 1.0);
                double pos = r.backwards ? r.length - 1.0 - t : t;
                address[c][i] = (r.start + pos) / r.total;
                phase[c][i] = r.age / r.length;
                double fade = min(edge.at(i, c) * sr * 0.001, 0.25 * (r.length - 1));
                double distance = min(t, r.length - 1.0 - t);
                level[c][i] =
                    r.length > 2 && distance < fade ? 0.5 - 0.5 * cos(pi * distance / fade) : 1.0;
                hit[c][i] = r.pulse.next();
                r.age += exp2(clamp(tune.at(i, c) / 12.0 + pitch[c][i], -3.0, 2.0));
            }
        }
    }

    void factoryPatches(Patches& p) {
        p.add("Odd first").set(count, 7).set(step, 2).set(edge, 5);
        p.add("Jump back").set(count, 16).set(first, 16).set(step, -3);
        p.add("Slow triplet").set(count, 3).set(tune, -12).set(edge, 12);
    }
};
