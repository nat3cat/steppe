// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <supple/script.h>

// Follows the song's grid, in steps short enough for a test to pass many.
struct ModuleSong : Module {
    static constexpr ModuleInfo info = {.name = "Song", .id = "com.example.song"};
    Input in = audioIn("In").normal(0.25);
    Param length = percent("Length", 50);
    Output out = audioOut("Out");
    StepClock steps;

    void process(int frames) {
        const Transport song = gridTransport();
        for (int i = 0; i < frames; ++i) {
            out[0][i] = steps.starts(song, i, length * 0.002) ? 1 : 0;
            out[1][i] = steps.step();
            out[2][i] = steps.phase();
            out[3][i] = song.at(i) + in.mono(i);
        }
        if (!song.playing && song.beats < 0) steps.clear();
    }
    void panel(Panel& p) {
        p.size(120, 200);
        p.knob(length, 40, 40);
        p.input(in, 30, 180);
        p.output(out, 90, 180);
    }
};
