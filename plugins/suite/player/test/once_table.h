// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// A script that makes its table once, whatever the rate: a second prepare()
// that found the table without `norm` would be silent.
#include <supple/script.h>

struct OnceTable : Effect {
    static constexpr Info info = {
        .name = "Once", .id = "com.example.once-table", .retiredKeys = {"table_size", "normalize"}};
    Buffer<double> table;
    double norm = 0.0;

    void prepare() {
        if (table.size() == 512) return;
        table.resize(512);
        double sum = 0.0;
        for (int i = 0; i < 512; ++i) {
            table[i] = 1.0 + i;
            sum += table[i];
        }
        norm = 512.0 / sum;
    }
    void process(Block& io) {
        for (int c = 0; c < io.channels; ++c)
            for (int i = 0; i < io.frames; ++i) io[c][i] *= table[i] * norm;
    }
};
