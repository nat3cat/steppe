// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <algorithm>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Necklace articulates a three in eight rhythm by the gap before each bead") {
    ModuleHarness h(stock("necklace"));
    h.input("clock", 1, clockOf(200));
    h.set("steps", 8);
    h.set("hits", 3);
    h.run(1600);
    CHECK(rises(h.output("gate")) == std::vector<std::int64_t>{0, 600, 1200});
    CHECK(rises(h.output("rest")) == std::vector<std::int64_t>{200, 400, 800, 1000, 1400});
    CHECK(rises(h.output("accent")) == std::vector<std::int64_t>{600, 1200});
    CHECK(h.output("velocity")[0] < h.output("velocity")[600]);
    CHECK(h.output("velocity")[0] == h.output("velocity")[599]);
}

TEST_CASE("Necklace clustering preserves hit count, order and the complementary rest voice") {
    for (int n : {1, 7, 13, 16, 23, 32}) {
        CAPTURE(n);
        ModuleHarness h(stock("necklace"), 8000);
        h.input("clock", 1, [](int, std::int64_t j) { return j % 16 == 0 ? 1.0 : 0.0; });
        h.input("reset", 1, [n](int, std::int64_t j) { return j % (16 * n) == 0 ? 1.0 : 0.0; });
        h.set("steps", n);
        h.set("turn", -5);
        for (int k : {0, 1, 2, 5, 11, 17, 31, 32}) {
            h.set("hits", k);
            for (int amount : {-100, -75, -50, -15, 0, 15, 50, 75, 100}) {
                CAPTURE(k);
                CAPTURE(amount);
                const auto at = h.frames();
                h.set("gather", amount);
                h.run(n * 16);
                CHECK(int(rises(h.output("gate"), at).size()) == std::min(k, n));
                CHECK(int(rises(h.output("rest"), at).size()) == n - std::min(k, n));
                CHECK(int(rises(h.output("lap"), at).size()) == 1);
            }
        }
    }
}

TEST_CASE("Necklace turns each lap until reset, polyphonic clusters pull in opposite directions") {
    ModuleHarness h(stock("necklace"));
    h.input("clock", 1, clockOf(200));
    h.input("reset", 1, pulseAt(3200));
    h.set("steps", 8);
    h.set("hits", 3);
    h.set("drift", 2);
    h.modulate("gather", 2, [](int c, std::int64_t) { return c == 0 ? 1.0 : -1.0; }, 100);
    h.run(4800);
    CHECK(rises(h.output("gate")) ==
          std::vector<std::int64_t>{0, 200, 400, 2000, 2200, 2400, 3200, 3400, 3600});
    CHECK(rises(h.output("gate", 1)) ==
          std::vector<std::int64_t>{1000, 1200, 1400, 1600, 1800, 3000, 4200, 4400, 4600});
    CHECK(rises(h.output("lap")) == std::vector<std::int64_t>{0, 1600, 3200});
}

TEST_CASE("Necklace song locate knows which rotating lap it is on") {
    ModuleHarness h(stock("necklace"), 8000);
    h.set("steps", 8);
    h.set("hits", 1);
    h.set("drift", 1);
    h.startAt(17);
    song(h, 120, 10.125);
    h.run(8000);
    CHECK(rises(h.output("gate")) == std::vector<std::int64_t>{4500});
    CHECK(rises(h.output("lap")) == std::vector<std::int64_t>{7500});
}

TEST_CASE("Necklace honours reset on a song tick rounded up to the next audio frame") {
    ModuleHarness h(stock("necklace"), 8000);
    song(h, 130);
    // The second sixteenth starts at frame 923.0769. A reset on the first
    // frame of the new cell must include its clock edge.
    h.input("reset", 1, pulseAt(924));
    h.runSplit(2000, {7, 15, 12, 49});
    CHECK(rises(h.output("lap")) == std::vector<std::int64_t>{0, 924});
}
