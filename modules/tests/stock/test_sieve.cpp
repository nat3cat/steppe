// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <array>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE(
    "Echo Sieve agrees with adding one-step echoes for every row, including births and losses") {
    ModuleHarness h(stock("sieve"), 8000);
    h.set("steps", 32);
    h.set("rounds", 0);
    h.set("cancel", 0);
    h.modulate("cancel", 4, [](int c, std::int64_t) { return double(c); }, 1.0);
    h.input("clock", 1, [](int, std::int64_t n) { return n % 16 == 0 ? 1.0 : 0.0; });
    h.runSplit(32 * 16 * 64, {5, 32, 3, 14, 53});
    const std::array<int, 4> primes = {2, 3, 5, 7};
    for (int c = 0; c < 4; ++c) {
        CAPTURE(c);
        const int p = primes[c];
        std::array<int, 32> prev{};
        for (int generation = 0; generation < 64; ++generation) {
            CAPTURE(generation);
            std::array<int, 32> next{};
            next[0] = 1;
            for (int j = 1; j < 32; ++j) next[j] = (prev[j] + prev[j - 1]) % p;
            for (int j = 0; j < 32; ++j) {
                const int frame = (generation * 32 + j) * 16;
                REQUIRE(h.output("gate", c)[frame] == (next[j] != 0 ? 1.0 : 0.0));
                REQUIRE(h.output("birth", c)[frame] == (next[j] && !prev[j] ? 1.0 : 0.0));
                REQUIRE(h.output("lost", c)[frame] == (!next[j] && prev[j] ? 1.0 : 0.0));
                if (next[j])
                    REQUIRE(h.output("velocity", c)[frame] ==
                            doctest::Approx(0.25 + 0.75 * next[j] / (p - 1)));
            }
            prev = next;
        }
        CHECK(rises(h.output("first", c)).size() == 64);
    }
}

TEST_CASE("Echo Sieve rolls rows backwards, rotates the phrase and starts over at reset") {
    ModuleHarness h(stock("sieve"));
    h.set("steps", 4);
    h.set("cancel", 0);
    h.set("rounds", 1);
    h.set("advance", -1);
    h.set("turn", 1);
    h.input("clock", 1, clockOf(200));
    h.input("reset", 1, pulseAt(2400));
    h.run(3200);
    CHECK(rises(h.output("gate")) ==
          std::vector<std::int64_t>{200, 400, 1000, 1600, 1800, 2000, 2200, 2600, 2800});
    CHECK(rises(h.output("first")) == std::vector<std::int64_t>{0, 800, 1600, 2400});
}

TEST_CASE("Echo Sieve jumps directly to a distant generation on song locate") {
    ModuleHarness h(stock("sieve"), 8000);
    h.set("steps", 8);
    h.set("cancel", 0);
    h.set("rounds", 0);
    h.set("advance", 1);
    song(h, 120, 138);
    h.run(8000);
    CHECK(rises(h.output("gate")) == std::vector<std::int64_t>{0, 1000, 4000, 5000});
    CHECK(rises(h.output("lost")) == std::vector<std::int64_t>{});
    CHECK(rises(h.output("birth")) == std::vector<std::int64_t>{1000, 5000});
}

TEST_CASE("Echo Sieve honours reset on a song tick rounded up to the next audio frame") {
    ModuleHarness h(stock("sieve"), 8000);
    song(h, 130);
    // The second sixteenth starts at frame 923.0769. A reset on the first
    // frame of the new cell must include its clock edge.
    h.input("reset", 1, pulseAt(924));
    h.runSplit(2000, {7, 15, 12, 49});
    CHECK(rises(h.output("first")) == std::vector<std::int64_t>{0, 924});
}
