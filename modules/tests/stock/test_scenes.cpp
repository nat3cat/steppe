// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Scenes starts instantly and fades from the current value when interrupted") {
    ModuleHarness h(stock("scenes"), 8000);
    h.set("bank_a_1", -1);
    h.set("bank_b_1", 1);
    h.set("bank_c_1", 0.5);
    h.set("fade", 10);
    h.set("curve", 0);
    h.input("select", 1, [](int, std::int64_t n) {
        return n < 20 ? 0.0 : n < 60 ? 1.0 / 3 : 2.0 / 3;
    });
    h.run(200);
    CHECK(h.output("a")[0] == -1);
    CHECK(h.output("a")[20] == -1);
    CHECK(h.output("a")[40] == doctest::Approx(-0.5));
    CHECK(h.output("a")[59] == h.output("a")[60]);
    CHECK(h.output("a")[100] == doctest::Approx((h.output("a")[59] + 0.5) / 2));
    CHECK(h.output("a")[140] == 0.5);
    CHECK(h.output("busy")[139] == 1);
    CHECK(h.output("busy")[140] == 0);
    CHECK(rises(h.output("arrive")) == std::vector<std::int64_t>{140});
    CHECK(h.output("arrive")[147] == 1);
    CHECK(h.output("arrive")[148] == 0);
}

TEST_CASE("Scenes staggers four lanes in opposite directions and holds without losing time") {
    ModuleHarness h(stock("scenes"), 8000);
    for (int k = 1; k <= 4; ++k) {
        h.set("bank_a_" + std::to_string(k), 0);
        h.set("bank_b_" + std::to_string(k), 1);
    }
    h.set("fade", 10);
    h.set("curve", 0);
    h.set("stagger", 0);
    h.modulate("stagger", 2, [](int c, std::int64_t) { return c ? -1.0 : 1.0; }, 75);
    h.input("select", 1, [](int, std::int64_t n) { return n >= 20 ? 1.0 / 3.0 : 0.0; });
    h.input("hold", 1, [](int, std::int64_t n) { return n >= 41 && n < 61 ? 1.0 : 0.0; });
    h.run(160);
    CHECK(h.output("a")[30] == doctest::Approx(0.5));
    CHECK(h.output("d", 1)[30] == doctest::Approx(0.5));
    CHECK(h.output("a", 1)[30] == 0);
    CHECK(h.output("progress")[40] == h.output("progress")[60]);
    CHECK(h.output("b")[70] == doctest::Approx(0.5));
    CHECK(h.output("c", 1)[70] == doctest::Approx(0.5));
    CHECK(h.output("d")[100] == 0);
    CHECK(h.output("d")[120] == 1);
    CHECK(rises(h.output("arrive")) == std::vector<std::int64_t>{120});
}

TEST_CASE("Scenes quantizes recalls to Clock, keeps lanes live and can snap between clocks") {
    ModuleHarness h(stock("scenes"));
    h.input("clock", 1, clockOf(180));
    h.input("snap", 1, pulseAt(220));
    h.input("reset", 1, pulseAt(310));
    h.input("select", 1, [](int, std::int64_t n) {
        return n < 10 ? 0.0 : n < 300 ? 1.0 : 2.0 / 3;
    });
    h.modulate("bank_d_1", 1, [](int, std::int64_t n) { return n < 240 ? 0.0 : 1.0; }, 0.1);
    h.run(400);
    CHECK(h.output("busy")[179] == 0);
    CHECK(h.output("busy")[180] == 1);
    CHECK(h.output("a")[220] == -0.6);
    CHECK(h.output("a")[240] == doctest::Approx(-0.5));
    CHECK(h.output("a")[309] == doctest::Approx(-0.5));
    CHECK(h.output("a")[310] == 0.7);
    CHECK(rises(h.output("arrive")) == std::vector<std::int64_t>{220});
}
