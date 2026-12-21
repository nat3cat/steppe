// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Strum snapshots pitches, sorts the stroke and preserves the cables on the way back") {
    ModuleHarness h(stock("strum"), 8000);
    h.set("sweep", 50);
    h.set("length", 10);
    h.set("brush", 50);
    h.input("chord", 3, [](int c, std::int64_t n) {
        return (c == 0 ? 7.0 : c == 1 ? 0.0 : 4.0) / 12.0 + (n >= 50 ? 1.0 : 0.0);
    });
    h.input("clock", 1, clockOf(800));
    h.run(1400);
    CHECK(rises(h.output("gate", 1)) == std::vector<std::int64_t>{0, 1200});
    CHECK(rises(h.output("gate", 2)) == std::vector<std::int64_t>{200, 1000});
    CHECK(rises(h.output("gate", 0)) == std::vector<std::int64_t>{400, 800});
    CHECK(rises(h.output("done")) == std::vector<std::int64_t>{400, 1200});
    CHECK(h.output("pitch", 0)[400] == doctest::Approx(7.0 / 12.0));
    CHECK(h.output("pitch", 0)[800] == doctest::Approx(19.0 / 12.0));
    CHECK(h.output("velocity", 0)[400] == doctest::Approx(0.4));
    CHECK(h.output("velocity", 0)[800] == doctest::Approx(0.8));
}

TEST_CASE("Strum plucks across a manual sweep once each way despite jitter near the middle") {
    ModuleHarness h(stock("strum"), 8000);
    h.set("length", 5);
    h.input("chord", 3, [](int c, std::int64_t) { return c * 0.25; });
    h.input("pick", 1, [](int, std::int64_t n) {
        if (n < 100) return 0.0;
        if (n < 180) return 0.55;
        if (n < 250) return 0.5 + (n % 2 ? 0.001 : -0.001);
        return n < 350 ? 1.0 : 0.0;
    });
    h.run(500);
    CHECK(rises(h.output("gate", 0)) == std::vector<std::int64_t>{100, 350});
    CHECK(rises(h.output("gate", 1)) == std::vector<std::int64_t>{100, 350});
    CHECK(rises(h.output("gate", 2)) == std::vector<std::int64_t>{250, 350});
    CHECK(rises(h.output("done")) == std::vector<std::int64_t>{250, 350});
}

TEST_CASE("Strum reset cancels pending strings and starts again on a simultaneous clock") {
    ModuleHarness h(stock("strum"), 8000);
    h.set("sweep", 100);
    h.input("clock", 1, clockOf(1200));
    h.input("reset", 1, [](int, std::int64_t n) { return n == 110 || n == 1200 ? 1.0 : 0.0; });
    h.run(2100);
    CHECK(rises(h.output("gate", 0)) == std::vector<std::int64_t>{0, 1200});
    CHECK(rises(h.output("gate", 5)) == std::vector<std::int64_t>{2000});
    const int guitar[] = {-20, -15, -10, -5, -1, 4};
    for (int c = 0; c < 6; ++c)
        CHECK(h.output("pitch", c).back() * 12.0 == doctest::Approx(guitar[c]));
}

TEST_CASE("Strum tracks a continuous manual crossing while the strings bend") {
    ModuleHarness h(stock("strum"));
    h.input("chord", 2, [](int c, std::int64_t n) { return c * 0.5 + sine(n, 6.0, 0.01); });
    h.input("pick", 1, [](int, std::int64_t n) { return static_cast<double>(n) / 1000.0; });
    h.run(1000);
    CHECK(rises(h.output("gate", 0)) == std::vector<std::int64_t>{263});
    CHECK(rises(h.output("gate", 1)) == std::vector<std::int64_t>{763});
}
