// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Flam Window distinguishes which player led and holds a normalized proximity") {
    ModuleHarness h(stock("coincidence"), 8000);
    h.set("window", 10);
    h.input("a", 1, [](int, std::int64_t n) { return n == 0 || n == 220 || n == 400 ? 1.0 : 0.0; });
    h.input("b", 1,
            [](int, std::int64_t n) { return n == 40 || n == 200 || n == 400 ? 1.0 : 0.0; });
    h.run(500);
    CHECK(rises(h.output("pair")) == std::vector<std::int64_t>{40, 220, 400});
    CHECK(rises(h.output("waiting")) == std::vector<std::int64_t>{0, 200});
    CHECK(h.output("lag")[40] == doctest::Approx(0.5));
    CHECK(h.output("closeness")[219] == doctest::Approx(0.5));
    CHECK(h.output("lag")[220] == doctest::Approx(-0.25));
    CHECK(h.output("closeness")[220] == doctest::Approx(0.75));
    CHECK(h.output("lag")[400] == 0.0);
    CHECK(h.output("closeness")[400] == 1.0);
}

TEST_CASE(
    "Flam Window includes its last frame and latches the window when the first strike arrives") {
    ModuleHarness h(stock("coincidence"), 8000);
    h.input("a", 1, pulseAt(10));
    h.input("b", 2, [](int c, std::int64_t n) { return n == 90 + c ? 1.0 : 0.0; });
    h.set("window", 10);
    h.modulate("window", 1, [](int, std::int64_t n) { return n > 10 ? 1.0 : 0.0; }, -5);
    h.run(200);
    CHECK(rises(h.output("pair")) == std::vector<std::int64_t>{90});
    CHECK(h.output("lag")[90] == 1.0);
    CHECK(h.output("closeness")[90] == 0.0);
    CHECK(rises(h.output("pair", 1)).empty());
    CHECK(rises(h.output("solo_a", 1)) == std::vector<std::int64_t>{90});
    CHECK(rises(h.output("solo_b", 1)) == std::vector<std::int64_t>{131});
}

TEST_CASE("Flam Window uses the most recent strike once and gives an exact unison priority") {
    ModuleHarness h(stock("coincidence"), 8000);
    h.set("window", 10);
    h.input("a", 1, [](int, std::int64_t n) { return n == 0 || n == 20 || n == 230 ? 1.0 : 0.0; });
    h.input("b", 1, [](int, std::int64_t n) {
        return n == 40 || n == 60 || n == 200 || n == 230 ? 1.0 : 0.0;
    });
    h.run(400);
    CHECK(rises(h.output("solo_a")) == std::vector<std::int64_t>{20});
    CHECK(rises(h.output("solo_b")) == std::vector<std::int64_t>{140, 230});
    CHECK(rises(h.output("pair")) == std::vector<std::int64_t>{40, 230});
    CHECK(h.output("lag")[40] == doctest::Approx(0.25));
}

TEST_CASE("Flam Window handles instant decisions and reset before a fresh pair") {
    ModuleHarness h(stock("coincidence"));
    h.set("window", 0);
    h.input("a", 1, [](int, std::int64_t n) { return n == 0 || n == 100 || n == 200 ? 1.0 : 0.0; });
    h.input("b", 1, [](int, std::int64_t n) { return n == 1 || n == 200 ? 1.0 : 0.0; });
    h.input("reset", 1, pulseAt(200));
    h.run(80);
    h.set("window", 50);
    h.run(300);
    CHECK(rises(h.output("solo_a")) == std::vector<std::int64_t>{0});
    CHECK(rises(h.output("solo_b")) == std::vector<std::int64_t>{1});
    CHECK(rises(h.output("pair")) == std::vector<std::int64_t>{200});
    CHECK(h.output("lag")[200] == 0.0);
}
