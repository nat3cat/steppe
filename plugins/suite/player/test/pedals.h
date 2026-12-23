// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// An instrument that reports its real key and damper positions as audio.
#include <supple/script.h>

struct Pedals : Instrument {
    static constexpr Info info = {.name = "Pedals", .id = "com.example.pedals", .voices = 2};
    int damper = 0, soft = 0;
    Array<bool, 2> down;
    Array<bool, 2> caught;
    bool latch = false;
    void startVoice(int v) {
        down[v] = true;
        caught[v] = false;
    }
    void releaseVoice(int v) { down[v] = false; }
    void pedalChange(int number, int value) {
        if (number == 64) damper = value;
        if (number == 67) soft = value;
        if (number == 66 && latch != (value >= 64)) {
            latch = value >= 64;
            for (int v = 0; v < 2; ++v) caught[v] = latch && down[v];
        }
    }
    void process(Block& io) {
        for (int i = 0; i < io.frames; ++i) {
            io[0][i] = damper / 256.0 + (down[0] ? 0.5 : 0.0);
            io[1][i] = soft / 512.0 + (caught[0] ? 0.25 : 0.0) + (caught[1] ? 0.5 : 0.0);
        }
    }
};
