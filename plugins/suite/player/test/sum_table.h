// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// A script that adds up its table and takes it to be zero before: a second
// prepare() that found the last one's sums would be louder each time.
#include <supple/script.h>

struct SumTable : Effect {
    static constexpr Info info = {.name = "Sum", .id = "com.example.sum-table"};
    Buffer<double> table;
    Array<double, 512> fixed;
    bool built = false;

    void prepare() {
        if (built) return;
        table.resize(512);
        for (int h = 1; h <= 4; ++h)
            for (int i = 0; i < 512; ++i) {
                table[i] += 1.0 / h;
                fixed[i] += sampleRate() / 48000.0;
            }
        built = true;
    }
    void process(Block& io) {
        for (int c = 0; c < io.channels; ++c)
            for (int i = 0; i < io.frames; ++i) io[c][i] *= table[i] + fixed[i];
    }
};
