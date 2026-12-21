// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Mutation edits only the unprotected suffix and returns exactly on the reprise") {
    for (int method = 0; method < 4; ++method) {
        CAPTURE(method);
        ModuleHarness h(stock("mutation"));
        h.set("length", 7);
        h.set("protect", 2);
        h.set("chance", 100);
        h.set("reprise", 3);
        h.set("method", method);
        h.input("clock", 1, clockOf(150));
        h.run(150 * 28);
        CHECK(rises(h.output("home")) == std::vector<std::int64_t>{0, 3150});
        for (int pass = 0; pass < 4; ++pass) {
            std::array<bool, 7> seen{};
            int moved = 0;
            for (std::size_t j = 0; j < 7; ++j) {
                std::size_t n = (static_cast<std::size_t>(pass) * 7 + j) * 150;
                auto k = static_cast<std::size_t>(std::lround(h.output("source")[n] * 6));
                REQUIRE(k < 7);
                CHECK_FALSE(seen[k]);
                seen[k] = true;
                if (j < 2 || pass == 0 || pass == 3) CHECK(k == j);
                CHECK(h.output("pitch")[n] == h.output("theme")[150 * k]);
                CHECK(h.output("velocity")[n] == h.output("velocity")[150 * k]);
                CHECK(h.output("moved")[n] == (k == j ? 0.0 : 1.0));
                if (k != j) ++moved;
            }
            if (pass == 1) CHECK(moved >= 2);
        }
    }
}

TEST_CASE("Mutation can improvise on recorded events, freeze, then restore without losing a rest") {
    ModuleHarness h(stock("mutation"));
    h.set("length", 2);
    h.set("protect", 0);
    h.set("chance", 100);
    h.set("reprise", 0);
    h.input("write", 1, clockOf(200));
    h.input("in", 2, [](int c, std::int64_t n) { return c + (n == 0 ? -0.5 : 0.25); });
    h.input("touch", 1, [](int, std::int64_t n) { return n == 0 ? 0.6 : 0.0; });
    h.run(400);
    h.disconnect("write");
    h.input("clock", 1, clockOf(200));
    h.input("reset", 1, pulseAt(400));
    h.run(800);
    CHECK(h.output("pitch", 1)[400] == 0.5);
    CHECK(h.output("pitch", 1)[800] == 1.25);
    CHECK(h.output("pitch", 1)[1000] == 0.5);
    h.input("freeze", 1, constant(1));
    h.run(400);
    h.input("recall", 1, pulseAt(1600));
    h.run(400);
    CHECK(h.output("pitch", 1)[1200] == 1.25);
    CHECK(h.output("pitch", 1)[1600] == 0.5);
    CHECK(rises(h.output("gate", 1)) == std::vector<std::int64_t>{400, 1000, 1400, 1600});
    CHECK(h.output("velocity")[1600] == 0.6);
}

TEST_CASE("A simultaneous recall and reset in Mutation repeats the seeded cut sequence") {
    ModuleHarness h(stock("mutation"));
    h.set("chance", 100);
    h.set("length", 5);
    h.set("cuts", 3);
    h.input("clock", 1, clockOf(120));
    h.input("reset", 1, pulseAt(3000));
    h.input("recall", 1, pulseAt(3000));
    h.run(6000);
    const auto& source = h.output("source");
    CHECK(std::equal(source.begin(), source.begin() + 3000, source.begin() + 3000));
}
