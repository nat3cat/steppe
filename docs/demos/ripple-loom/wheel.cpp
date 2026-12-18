// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

struct Shuttles : Module {
    static constexpr ModuleInfo info = {
        .name = "Shuttles",
        .id = "local.ripple.shuttles",
        .vendor = "Ripple Loom",
        .description = "Turn a six-note figure over a four-beat pulse.",
        .tags = {"sequencer"}};

    Output pitch = pitchOut("Pitch");
    Output gate = gateOut("Gate");
    Output touch = unipolarOut("Touch");
    Output light = cvOut("Light");

    void process(int frames) {
        const Transport clock = gridTransport();
        for (int i = 0; i < frames; ++i) {
            double beat = clock.beats + (clock.offset + i) * clock.tempo / (60 * sampleRate());
            double step = beat * 3;
            int n = floorToInt(step);
            int k = (n + n / 12) % 6;
            int key = k == 0 ? 50 : k == 1 ? 57 : k == 2 ? 64 : k == 3 ? 65 : k == 4 ? 72 : 69;
            if (n >= 24 && n < 36) key -= 5;
            if (n >= 36) key = n == 36 ? 50 : 62;
            pitch[0][i] = (key - 60) / 12.0;
            gate[0][i] = clock.playing && n >= 0 && n < 40 && k != 1 && step - n < .72 ? 1 : 0;
            touch[0][i] = n % 4 == 0 ? .94 : .58;
            light[0][i] = .78 * sin(2 * pi * beat / 5);
        }
    }
};
