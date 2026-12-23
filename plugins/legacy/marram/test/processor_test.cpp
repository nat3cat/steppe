// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <algorithm>
#include <array>

#include "../../../common/tests/stock_engine.h"

using namespace supple;

TEST(a_synced_oscillator_runs_free_once_oscillator_1_is_off) {
    test::StockEngine engine;
    engine.set("Osc 2 Type", 1);  // Analog
    engine.set("Osc 2 Sync", 1);
    engine.set("Osc 2 Coarse", 7);
    engine.set("Filter 1 Type", 0);
    constexpr int block = 256;
    engine.activate(48000.0, block, 2, 2);
    std::array<double, block> left{}, right{};
    double* audio[] = {left.data(), right.data()};
    test::OneEvent note;
    note.event.type = EngineEvent::Type::Note;
    note.event.note.key = 108;
    note.event.note.velocity = 1.0;
    engine.process(audio, audio, block, note);
    // Osc 1 wraps every 11 samples, so in some rounds it stops on a wrap.
    for (int round = 0; round < 60; ++round) {
        engine.set("Osc 1 Type", 0);
        engine.process(audio, audio, block);
        engine.process(audio, audio, block);
        const auto [low, high] = std::minmax_element(left.begin(), left.end());
        CHECK_MSG(*high - *low > 0.01, "round %d: the oscillator swings %g", round, *high - *low);
        engine.set("Osc 1 Type", 1);
        engine.process(audio, audio, block);
    }
}

SUPPLE_TEST_MAIN
