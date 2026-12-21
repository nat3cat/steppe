// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Route Book remembers all sixteen turns and walks them back without new decisions") {
    ModuleHarness h(stock("routebook"));
    h.set("distance", 16);
    h.set("dwell", 1);
    h.input("clock", 1, clockOf(180));
    h.input("fork", 2, [](int c, std::int64_t n) { return ((n / 180 + c) % 3) == 0 ? 1.0 : 0.0; });
    h.run(17 * 180);
    h.set("main_a", 0);
    h.set("main_b", 0);
    h.set("main_c", 0);
    h.set("main_d", 0);
    h.set("distance", 1);
    h.run(16 * 180);
    CHECK(h.output("scene") != h.output("scene", 1));
    for (int c = 0; c < 2; ++c) {
        const auto& route = h.output("scene", c);
        for (std::size_t k = 0; k <= 16; ++k) {
            CHECK(route[180 * k] == route[180 * (32 - k)]);
            CHECK(h.output("depth", c)[k * 180] == k / 16.0);
        }
        for (std::size_t k = 0; k < 32; ++k)
            CHECK(h.output("next", c)[180 * k] == route[180 * (k + 1)]);
        CHECK(h.output("returning", c)[15 * 180] == 0);
        CHECK(h.output("returning", c)[16 * 180] == 1);
        CHECK(h.output("returning", c)[31 * 180] == 1);
        CHECK(h.output("returning", c)[32 * 180] == 0);
        CHECK(rises(h.output("home", c)) == std::vector<std::int64_t>{0, 5760});
    }
    CHECK(h.status().outOfRange.load() == 0);
}

TEST_CASE("Route Book takes the short way home on Back and waits for Hold before moving") {
    ModuleHarness h(stock("routebook"));
    h.set("dwell", 3);
    h.set("bias", -100);
    h.input("clock", 1, clockOf(200));
    h.input("back", 1, pulseAt(1300));
    h.input("hold", 1, pulseAt(1400));
    h.run(2400);
    CHECK(rises(h.output("change")) == std::vector<std::int64_t>{0, 600, 1200, 1600, 2200});
    CHECK(h.output("last")[400] == 1);
    CHECK(h.output("next")[1250] == 1);
    CHECK(h.output("next")[1350] == doctest::Approx(1.0 / 3));
    CHECK(h.output("scene")[1450] == doctest::Approx(2.0 / 3));
    CHECK(h.output("scene")[1650] == doctest::Approx(1.0 / 3));
    CHECK(h.output("home")[2200] == 1);
}

TEST_CASE("Route Book resets seeded scene and preview streams together") {
    ModuleHarness h(stock("routebook"));
    h.set("dwell", 1);
    h.input("clock", 2, clockOf(150));
    h.input("reset", 1, pulseAt(4200));
    h.runSplit(8400, {17, 1, 31});
    for (int c = 0; c < 2; ++c)
        for (auto key : {"scene", "next", "depth", "returning", "side"}) {
            const auto& values = h.output(key, c);
            CHECK(std::equal(values.begin(), values.begin() + 4200, values.begin() + 4200));
        }
}
