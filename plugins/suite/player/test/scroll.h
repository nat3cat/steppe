// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// A script whose display scrolls on over a restart, and whose sound starts
// again: each block's first sample goes into the next place of `trail`.
#include <supple/script.h>

struct Scroll : Effect {
    static constexpr Info info = {.name = "Scroll", .id = "com.example.scroll"};
    Param ahead = choice("Lookahead", {"Off", "On"}, 0).restarts();
    Param carry = toggle("Carry", true).restarts();
    Param level = decibels("Level", -90, 0, -60).meter();
    SharedArray<float, 4> trail;
    Shared<int> head;
    int at = 0, blocks = 0;
    double sum = 0.0;

    void prepare() {
        setLatency(ahead.index() * 8);
        trail.fill(-1.0f);
        if (carry.on()) restoreShared();
        at = head.get();
    }
    void process(Block& io) {
        trail[at] = static_cast<float>(io[0][0]);
        at = at == 3 ? 0 : at + 1;
        head.set(at);
        ++blocks;
        if (blocks == 3) level.set(-12.0);
        for (int i = 0; i < io.frames; ++i) {
            sum += io[0][i];
            io[0][i] = sum;
            if (io.channels > 1) io[1][i] = blocks;
        }
    }
};
