// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Shuffle moves three timing marks in their own halves and rejoins the downbeat") {
    ModuleHarness h(stock("shuffle"), 8000);
    song(h, 120);
    h.set("swing", 20);
    h.set("front", -25);
    h.set("back", 50);
    h.run(4001);
    CHECK(rises(h.output("tick")) == std::vector<std::int64_t>{0, 900, 2400, 3600, 4000});
    CHECK(rises(h.output("half")) == std::vector<std::int64_t>{0, 2400, 4000});
    CHECK(h.output("length")[1500] == doctest::Approx(0.375));
    CHECK(h.output("out")[900] == doctest::Approx(0.25));
    CHECK(h.output("out")[2400] == doctest::Approx(0.5));
    CHECK(h.output("out")[3600] == doctest::Approx(0.75));
    CHECK(h.output("out")[4000] == 0.0);
    CHECK(h.output("gate")[449] == 1.0);
    CHECK(h.output("gate")[450] == 0.0);
}

TEST_CASE("Shuffle latches modulation on the downbeat, even with extreme opposing gestures") {
    ModuleHarness h(stock("shuffle"));
    h.set("swing", 60);
    h.set("front", -65);
    h.set("back", 65);
    h.set("amount", 0);
    h.modulate("amount", 1, [](int, std::int64_t n) { return n > 300 ? 1.0 : 0.0; }, 100);
    h.input("phase", 1, [](int, std::int64_t n) { return double(n % 10000) / 10000.0; });
    h.run(20000);
    CHECK(rises(h.output("tick")) ==
          std::vector<std::int64_t>{0, 2500, 5000, 7500, 10000, 11400, 18000, 19650});
    const auto& y = h.output("out");
    for (std::size_t j = 1; j < y.size(); ++j) {
        if (j == 10000) continue;
        REQUIRE(y[j] > y[j - 1]);
    }
    CHECK(y.back() < 1.0);
}

TEST_CASE("Shuffle waits for play, resets its origin and voices retain separate timing") {
    ModuleHarness h(stock("shuffle"), 8000);
    h.run(100);
    song(h, 120, 2.125);
    h.set("swing", 0);
    h.modulate("swing", 2, [](int c, std::int64_t) { return c == 1 ? 1.0 : 0.0; }, -25);
    h.input("reset", 1, pulseAt(1500));
    h.run(5501);
    CHECK(rises(h.output("tick")) == std::vector<std::int64_t>{600, 1500, 2500, 3500, 4500, 5500});
    CHECK(rises(h.output("half", 1)) == std::vector<std::int64_t>{1100, 1500, 3000, 5500});
    CHECK(h.output("out")[1500] == 0.0);
}

TEST_CASE("Shuffle Run mutes a clock that stops on phase zero") {
    ModuleHarness h(stock("shuffle"));
    h.input("phase", 1, constant(0.0));
    h.input("run", 1, [](int, std::int64_t n) { return n >= 150 && n < 160 ? 1.0 : 0.0; });
    h.run(300);
    CHECK(rises(h.output("tick")) == std::vector<std::int64_t>{150});
    CHECK(rises(h.output("gate")) == std::vector<std::int64_t>{150});
    CHECK(h.output("gate")[160] == 0.0);
}

TEST_CASE("Shuffle finds the first post-boundary frame for an off-grid song start") {
    ModuleHarness h(stock("shuffle"), 8000);
    h.set("swing", 0);
    h.startAt(924);
    song(h, 130, 924.0 * 130.0 / 60.0 / 8000.0);
    h.run(1000);
    CHECK(rises(h.output("tick")) == std::vector<std::int64_t>{0, 923});
    CHECK(rises(h.output("half")) == std::vector<std::int64_t>{923});
}
