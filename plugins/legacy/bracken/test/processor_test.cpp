// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <algorithm>
#include <cmath>
#include <vector>

#include "../../../common/tests/stock_engine.h"

using namespace supple;

namespace {

// The echoes alone of a mono tone, 5 ms apart, through this routing.
std::vector<double> monoEchoes(int routing) {
    constexpr double rate = 48000.0;
    constexpr int block = 64;
    test::StockEngine engine;
    engine.set("Sync", 0);
    engine.set("Time", 5.0);
    engine.set("Feedback", 0.0);
    engine.set("Mix", 100.0);
    engine.set("Routing", routing);
    engine.activate(rate, block, 1, 1);
    std::vector<double> sound(4800);
    for (size_t i = 0; i < sound.size(); ++i)
        sound[i] = 0.3 * std::sin(2.0 * dsp::kPi * 500.0 * static_cast<double>(i) / rate);
    for (size_t frame = 0; frame < sound.size(); frame += block) {
        double* audio = sound.data() + frame;
        engine.process(&audio, &audio, block);
    }
    engine.deactivate();
    return sound;
}

}  // namespace

TEST(a_mono_instance_starts_on_the_mono_route_whatever_the_routing) {
    const auto mono = monoEchoes(2);
    CHECK(*std::max_element(mono.begin() + 480, mono.begin() + 720) > 0.25);
    CHECK(monoEchoes(0) == mono);
    CHECK(monoEchoes(1) == mono);
}

SUPPLE_TEST_MAIN
