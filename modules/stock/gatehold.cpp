// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// A sparse list of notes rather than a moving delay tap. Capture the
// delay once, then send both edges through it. Only visit the list on
// a scheduled transition. Crossed notes stay paired and overlapping
// gates form a single held note with a separate stream of attacks.
struct GateHold : Module {
    static constexpr ModuleInfo info = {
        .name = "Gate Delay",
        .id = "com.suppleaudio.rack.gatehold",
        .vendor = "Supple Audio",
        .description =
            "Delay gates with their velocity and keep, replace or extend their duration.",
        .tags = {"rhythm", "gate", "delay", "duration"}};

    Param delay =
        milliseconds("Delay", 0, 2000, 0)
            .help("Milliseconds before each attack. Each note remembers its own setting.");
    Param mode =
        choice("Length", {"Fixed", "Follow", "Minimum"}, 0)
            .help("Set a duration, keep the incoming length or extend short gates up to Duration.");
    Param duration =
        milliseconds("Duration", 0, 4000, 90)
            .help("Milliseconds for Fixed and Minimum, rounded to at least one frame.");

    Input gate =
        gateIn("Gate").help("A rising edge queues a note. Up to 64 can wait or sound per channel.");
    Input touch = unipolarIn("Touch").normal(1.0).help(
        "Velocity captured with the input rise. Defaults to full strength.");
    Input reset = gateIn("Reset").help(
        "A rise clears ringing and waiting notes before accepting a new attack.");

    Output out = gateOut("Out").help("High while any delayed note sounds. Overlaps tie.");
    Output velocity =
        unipolarOut("Level").help("Velocity held from the most recent delayed attack.");
    Output rise = gateOut("Rise").help("A 1 ms pulse on every delayed attack, even under a tie.");
    Output fall = gateOut("Fall").help("A 1 ms pulse when the last overlapping note ends.");
    Output full = gateOut("Full").help(
        "High when all 64 places are busy. Further attacks are ignored until one is free.");

    struct Note {
        double start = 0.0;
        double finish = 0.0;
        double minimum = 0.0;
        int wait = 0;
        double force = 0.0;
    };
    struct Voice {
        Trigger edge;
        Trigger restart;
        Pulse attack;
        Pulse release;
        Array<Note, 64> notes;
        int used = 0;
        int sounding = 0;
        bool follow = false;
        double now = 0.0;
        double next = 1e18;
        double held = 0.0;

        void clear() {
            attack.clear();
            release.clear();
            used = 0;
            sounding = 0;
            follow = false;
            now = 0.0;
            next = 1e18;
            held = 0.0;
        }
        void open(double value) {
            ++sounding;
            held = value;
            attack.fire();
        }
        void advance() {
            int keep = 0;
            next = 1e18;
            for (int j = 0; j < used; ++j) {
                Note& note = notes[j];
                if (note.finish <= now) {
                    --sounding;
                    continue;
                }
                if (note.start == now) open(note.force);
                next = min(next, note.start > now ? note.start : note.finish);
                if (keep != j) notes[keep] = note;
                ++keep;
            }
            used = keep;
        }
        void close() {
            // Only the most recent still-open input can be waiting
            // for its falling edge. It cannot expire before that edge.
            Note& note = notes[used - 1];
            note.finish = max(note.minimum, now + note.wait);
            next = min(next, note.finish);
            follow = false;
        }
        void queue(int wait, int width, int kind, double value) {
            Note& note = notes[used];
            ++used;
            note.start = now + wait;
            note.wait = wait;
            note.force = value;
            note.minimum = note.start + (kind == 1 ? 1 : width);
            follow = kind != 0;
            note.finish = follow ? 1e18 : note.minimum;
            if (wait == 0) open(value);
            next = min(next, wait == 0 ? note.finish : note.start);
        }
    };
    Array<Voice, 16> voices;

    void process(int frames) {
        const double samples = sampleRate() / 1000.0;
        for (int c = 0; c < channels(); ++c) {
            Voice& v = voices[c];
            for (int i = 0; i < frames; ++i) {
                if (v.restart.rose(reset[c][i])) v.clear();
                const bool begin = v.edge.rose(gate[c][i]);
                const bool wasHigh = v.sounding > 0;
                if (v.follow && !v.edge.high()) v.close();
                if (v.now >= v.next) v.advance();
                if (begin && v.used < 64)
                    v.queue(roundToInt(delay.at(i, c) * samples),
                            max(1, roundToInt(duration.at(i, c) * samples)),
                            roundToInt(mode.at(i, c)), clamp(touch[c][i], 0.0, 1.0));
                if (wasHigh && v.sounding == 0) v.release.fire();
                out[c][i] = v.sounding > 0 ? 1.0 : 0.0;
                velocity[c][i] = v.held;
                rise[c][i] = v.attack.next();
                fall[c][i] = v.release.next();
                full[c][i] = v.used == 64 ? 1.0 : 0.0;
                v.now += 1.0;
            }
        }
    }
    void factoryPatches(Patches& p) {
        p.add("Behind the beat").set(mode, "follow").set(delay, 17);
        p.add("Legato floor").set(mode, "minimum").set(duration, 176);
        p.add("Woodblock").set(mode, "fixed").set(duration, 12);
    }
};
