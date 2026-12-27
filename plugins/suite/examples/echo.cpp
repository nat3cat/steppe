// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// A feedback delay: what comes back is fed in again, quieter each time.
struct Echo : Effect {
    static constexpr Info info = {.name = "Echo", .id = "com.example.echo", .vendor = "Example"};

    Param time = milliseconds("Time", 1, 2000, 350).help("Time between repeats.");
    Param feedback = percent("Feedback", 40, 0, 95).help("How much of each repeat returns.");
    Param mix = percent("Mix", 30).help("Dry to wet.");

    void factoryPatches(Patches& p) {
        p.add("Dry").set(mix, 0);
        p.add("Slap").set(time, 80).set(feedback, 10).set(mix, 15);
        p.add("Spacious").set(time, 500).set(feedback, 45).set(mix, 25);
    }

    Array<DelayLine, 2> lines;

    void prepare() {
        // Two seconds at any sample rate, allocated here, never in process().
        for (auto& line : lines) line.prepare(toInt(sampleRate() * 2.0) + 4);
    }

    void update() {
        // It sounds until a repeat is 120 dB down. A steady tone's repeats add
        // up while it lasts, to 1 / (1 - feedback). The lines still hold the
        // two seconds before that, which a longer Time would bring back.
        const double held = gainToDb(1.0 - feedback);
        const double repeats = 1.0 + ceil((held - 120.0) / gainToDb(feedback));
        setTail(roundToInt(repeats * time * 0.001 * sampleRate()) + 4);
        setSettling(toInt((repeats * time * 0.001 + 2.0) * sampleRate()) + 4);
    }

    void process(Block& io) {
        const double delay = time * 0.001 * sampleRate();
        for (int c = 0; c < io.channels && c < 2; ++c) {
            DelayLine& line = lines[c];
            for (int i = 0; i < io.frames; ++i) {
                const double dry = io[c][i];
                const double wet = line.read(delay);
                line.push(dry + wet * feedback);
                io[c][i] = lerp(dry, wet, mix);
            }
        }
    }
};
