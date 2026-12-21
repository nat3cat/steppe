// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("allocator: steal with a low sample and hold pitch independently on each voice") {
    ModuleHarness h(stock("allocator"));
    h.set("voices", 2);
    h.set("length", 20);
    h.input("clock", 1, clockOf(200));
    h.input("note", 1, [](int, std::int64_t n) { return n / 800.0; });
    h.input("level", 1, constant(0.72));
    h.run(500);
    CHECK(h.channels("gate") == 2);
    CHECK(rises(h.output("gate")) == std::vector<std::int64_t>{0, 401});
    CHECK(h.output("pitch", 1).back() == 0.25);
    CHECK(h.output("pitch", 0).back() == 0.5);
    CHECK(h.output("velocity", 1).back() == 0.72);
    CHECK(h.output("gate", 1)[400] == 1.0);
}
TEST_CASE("allocator: pedal releases expired notes together, even in gate-follow mode") {
    ModuleHarness h(stock("allocator"));
    h.set("length", 0);
    h.input("clock", 1, clockOf(200));
    h.input("pedal", 1, [](int, std::int64_t n) { return n < 330 ? 1.0 : 0.0; });
    h.input("reset", 1, pulseAt(400));
    h.run(512);
    CHECK(h.output("gate", 0)[329] == 1);
    CHECK(h.output("gate", 1)[329] == 1);
    CHECK(h.output("gate", 0)[330] == 0);
    CHECK(h.output("gate", 1)[330] == 0);
    CHECK(h.output("gate", 0)[400] == 1);
    CHECK(h.output("gate", 0)[500] == 0);
}
TEST_CASE("allocator: custom durations round to the nearest frame at 44.1 kHz") {
    ModuleHarness h(stock("allocator"), 44100);
    h.set("length", 1.02);
    h.input("clock", 1, pulseAt(0));
    h.run(100);
    CHECK(h.output("gate")[44] == 1);
    CHECK(h.output("gate")[45] == 0);
}

TEST_CASE("allocator: a back-to-back allocation always reaches a downstream edge detector") {
    ModuleHarness h(stock("allocator"));
    h.set("voices", 1);
    h.set("length", 5);
    h.input("clock", 1, clockOf(240));
    h.run(650);
    CHECK(rises(h.output("gate")) == std::vector<std::int64_t>{0, 241, 481});
}
