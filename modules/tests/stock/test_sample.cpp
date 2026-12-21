// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <array>
#include <vector>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("sample: five simultaneous readings of the same window exclude the falling edge") {
    ModuleHarness h(stock("sample"));
    h.input("clock", 1, [](int, std::int64_t i) { return i < 2 ? 0.5 : i == 2 ? 0.3 : 0.0; });
    h.input("in", 1, [](int, std::int64_t i) {
        return i == 0 ? 0.5 : i == 1 ? -1.0 : i == 2 ? 0.75 : 1.0;
    });
    h.modulate("pick", 5, [](int c, std::int64_t) { return c; }, 1);
    h.run(54);
    const std::array<double, 5> held = {0.5, 0.75, 0.25 / 3.0, 0.75, -1.0};
    for (int c = 0; c < 5; ++c) {
        CHECK(h.output("out", c)[53] == doctest::Approx(held[c]));
        CHECK(h.output("span", c)[53] == 0.875);
        CHECK(h.output("first", c)[53] == 0.5);
        CHECK(rises(h.output("closed", c)) == std::vector<std::int64_t>{3});
    }
}

TEST_CASE("sample: memory applies once per opening and reset includes a simultaneous edge") {
    ModuleHarness h(stock("sample"));
    h.set("memory", 50);
    h.input("in", 1, constant(1));
    h.input("clock", 1, clockOf(200));
    h.input("reset", 1, pulseAt(400));
    h.run(600);
    CHECK(h.output("out")[99] == 0.5);
    CHECK(h.output("out")[299] == 0.75);
    CHECK(h.output("out")[499] == 0.5);
}

TEST_CASE("sample: normalled random steps repeat from reset and stay separate across voices") {
    ModuleHarness h(stock("sample"), 8000);
    h.set("rate", 10);
    h.input("reset", 2, pulseAt(1900));
    h.run(3000);
    CHECK(h.output("out")[0] != h.output("out", 1)[0]);
    CHECK(h.output("out")[0] == h.output("out")[799]);
    CHECK(h.output("out")[0] != h.output("out")[800]);
    CHECK(slice(h.output("out"), 0, 900) == slice(h.output("out"), 1900, 2800));
}
