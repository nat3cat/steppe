// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// A serial line can leave overlapping notes behind. Pitches and velocities
// remain latched during release. Stealing an active voice inserts a single
// low frame so a downstream edge detector can hear the new attack.
struct Allocator : Module {
    static constexpr ModuleInfo info = {
        .name = "Voice Pool",
        .id = "com.suppleaudio.rack.allocator",
        .vendor = "Supple Audio",
        .description = "Turn one line into overlapping notes and give each decay its own voice.",
        .tags = {"poly", "notes", "routing", "allocator"}};

    Param voices =
        integer("Voices", 1, 16, 4)
            .help("Pool size set by the knob. Take the next free voice or steal in rotation.");
    Param length = milliseconds("Length", 0, 10000, 350)
                       .help("Gate time sampled on each hit. At zero, follow the input gate.");
    Input note = pitchIn("Note").help("Mono line. Each hit remembers the first channel's pitch.");
    Input clock =
        gateIn("Hit").help("Rising edges allocate voices. Use one stream of gates or triggers.");
    Input level =
        unipolarIn("Level").normal(0.8).help("Velocity to capture from channel one, normally 0.8.");
    Input pedal = gateIn("Pedal").help(
        "Hold gates that would have ended. Release them together on the falling edge.");
    Input reset = gateIn("Reset").help(
        "Release all notes and make voice one next. A simultaneous hit is played.");
    Output pitch = pitchOut("Pitch").help("Latched pitch per voice, held through each release.");
    Output gate = gateOut("Gate").help(
        "Overlapping note gates. Feed an envelope or capture this polyphonic line.");
    Output velocity = unipolarOut("Vel").help("Latched velocity per voice.");
    Output index = unipolarOut("Pick").help(
        "Most recently allocated voice as a position from 0 to 1, for Gather.");

    struct Voice {
        double note = 0.0;
        double level = 0.0;
        int remaining = 0;
        bool held = false;
        bool sounded = false;
    };
    Array<Voice, 16> pool;
    Trigger edge, sustain, clear;
    int next = 0, last = 0, width = 0;

    void process(int frames) {
        const int n = voices.index();
        pitch.setChannels(n);
        gate.setChannels(n);
        velocity.setChannels(n);
        index.setChannels(1);
        for (int i = 0; i < frames; ++i) {
            if (clear.rose(reset[0][i]) || width != n) {
                for (auto& v : pool) {
                    v.held = false;
                    v.remaining = 0;
                }
                width = n;
                next = 0;
                last = 0;
            }
            sustain.rose(pedal[0][i]);
            const bool hit = edge.rose(clock[0][i]);
            for (int c = 0; c < n; ++c) {
                auto& v = pool[c];
                if (v.remaining < 0 && (!edge.high() || hit)) v.remaining = 0;
                if (v.remaining == 0 && !sustain.high()) v.held = false;
            }
            int gap = -1;
            if (hit) {
                last = next;
                for (int k = 0; k < n; ++k) {
                    const int candidate = imod(next + k, n);
                    if (!pool[candidate].held) {
                        last = candidate;
                        break;
                    }
                }
                auto& v = pool[last];
                // A duration that expired on this very frame also needs
                // a low sample before it can carry another rising edge.
                if (v.sounded) gap = last;
                v.held = true;
                v.note = note[0][i];
                v.level = clamp(level[0][i], 0.0, 1.0);
                const double ms = length.at(i, 0);
                v.remaining = ms == 0.0 ? -1 : max(1, roundToInt(ms * 0.001 * sampleRate()));
                next = imod(last + 1, n);
            }
            index[0][i] = 1.0 * last / max(1, n - 1);
            for (int c = 0; c < n; ++c) {
                auto& v = pool[c];
                pitch[c][i] = v.note;
                velocity[c][i] = v.level;
                v.sounded = v.held && gap != c;
                gate[c][i] = v.sounded ? 1.0 : 0.0;
                if (v.remaining > 0 && gap != c) --v.remaining;
            }
        }
    }
    void factoryPatches(Patches& p) {
        p.add("Long bells").set(voices, 12).set(length, 80);
        p.add("Stack chords").set(voices, 6).set(length, 1600);
        p.add("Alternate hands").set(voices, 2).set(length, 0);
    }
};
