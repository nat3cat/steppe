// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Pulse Density groups preserve the long-term share of ticks and expose both boundaries") {
    ModuleHarness h(stock("density"), 8000);
    h.set("density", 37.5);
    h.input("clock", 1, [](int, std::int64_t n) { return n % 16 == 0 ? 1.0 : 0.0; });
    h.modulate("group", 4, [](int c, std::int64_t) { return double(c); }, 1.0);
    h.run(320 * 16);
    for (int c = 0; c < 4; ++c) {
        CHECK(rises(h.output("gate", c)).size() == 120);
        CHECK(rises(h.output("rest", c)).size() == 200);
        CHECK(int(rises(h.output("first", c)).size()) == 120 / (c + 1));
        CHECK(int(rises(h.output("last", c)).size()) == 120 / (c + 1));
    }
    CHECK(rises(h.output("gate"), 0, 128) == std::vector<std::int64_t>{0, 32, 80});
    CHECK(rises(h.output("gate", 2), 0, 128) == std::vector<std::int64_t>{0, 16, 32});
    CHECK(h.output("charge", 2)[0] == doctest::Approx(0.125));
    CHECK(h.output("charge", 2)[112] == 1.0);
}

TEST_CASE("Pulse Density integrates levels, finishes committed groups and clears on reset") {
    ModuleHarness h(stock("density"));
    h.set("density", 100);
    h.set("group", 3);
    h.input("clock", 1, clockOf(200));
    h.input("reset", 1, pulseAt(2400));
    h.input("level", 1, [](int, std::int64_t n) {
        if (n < 400 || (n > 400 && n < 1000)) return 0.0;
        return 0.5;
    });
    h.run(3200);
    CHECK(rises(h.output("gate")) ==
          std::vector<std::int64_t>{400, 600, 800, 2000, 2200, 2400, 2600, 2800});
    CHECK(rises(h.output("first")) == std::vector<std::int64_t>{400, 2000, 2400});
    CHECK(rises(h.output("last")) == std::vector<std::int64_t>{800, 2800});
}

TEST_CASE("Pulse Density waits in song mode and drives fractional free rates without a cable") {
    ModuleHarness h(stock("density"), 8000);
    h.set("density", 50);
    h.set("offset", 100);
    h.run(5000);
    song(h, 120);
    h.run(4500);
    CHECK(rises(h.output("gate")) == std::vector<std::int64_t>{7000, 9000});
    h.transport({});
    h.set("source", 1);
    h.set("rate", 12.5);
    h.set("density", 100);
    h.set("offset", 0);
    h.run(2600);
    CHECK(rises(h.output("gate"), 9500) ==
          std::vector<std::int64_t>{9500, 10140, 10780, 11420, 12060});
}

TEST_CASE("Pulse Density honours reset on a song tick rounded up to the next audio frame") {
    ModuleHarness h(stock("density"), 8000);
    song(h, 130);
    // The second sixteenth starts at frame 923.0769. A reset on the first
    // frame of the new cell must include its clock edge.
    h.input("reset", 1, pulseAt(924));
    h.runSplit(2000, {7, 15, 12, 49});
    CHECK(rises(h.output("gate")) == std::vector<std::int64_t>{0, 924});
}
