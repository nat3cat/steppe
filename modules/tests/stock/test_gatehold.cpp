// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Gate Delay rounds once at the attack and keeps all boundaries sample accurate") {
    for (double rate : {8000.0, 44100.0, 48000.0, 384000.0}) {
        ModuleHarness h(stock("gatehold"), rate);
        h.set("delay", 1.25);
        h.set("duration", 2.375);
        h.input("gate", 1, pulseAt(13));
        const std::int64_t start = 13 + std::llround(rate * 0.00125);
        const std::int64_t end = start + std::llround(rate * 0.002375);
        h.runSplit(end + 400, {1, 12, 63, 128, 5});
        CHECK(rises(h.output("out")) == std::vector<std::int64_t>{start});
        CHECK(rises(h.output("rise")) == std::vector<std::int64_t>{start});
        CHECK(rises(h.output("fall")) == std::vector<std::int64_t>{end});
        CHECK(h.output("out")[end - 1] == 1.0);
        CHECK(h.output("out")[end] == 0.0);
        CHECK(h.output("rise")[start + std::int64_t(std::ceil(rate / 1000.0)) - 1] == 1.0);
        CHECK(h.output("rise")[start + std::int64_t(std::ceil(rate / 1000.0))] == 0.0);
    }
}

TEST_CASE("Gate Delay keeps a note together when later gates overtake it") {
    ModuleHarness h(stock("gatehold"), 8000);
    h.set("mode", 1);
    h.input("gate", 1,
            [](int, std::int64_t j) { return j < 15 || (j >= 50 && j < 120) ? 1.0 : 0.0; });
    h.input("touch", 1, [](int, std::int64_t j) { return j == 0 ? 0.25 : 0.75; });
    h.modulate("delay", 1, [](int, std::int64_t j) { return j == 0 ? 1.0 : 0.0; }, 20);
    h.run(240);
    CHECK(rises(h.output("out")) == std::vector<std::int64_t>{50, 160});
    CHECK(rises(h.output("fall")) == std::vector<std::int64_t>{120, 175});
    CHECK(h.output("velocity")[50] == 0.75);
    CHECK(h.output("velocity")[160] == 0.25);
}

TEST_CASE("Gate Delay ties overlaps but exposes attacks and honours minimum lengths") {
    ModuleHarness h(stock("gatehold"), 8000);
    h.set("mode", 2);
    h.set("duration", 10);
    h.input("gate", 1, [](int, std::int64_t j) {
        return j == 0 || (j >= 50 && j < 170) || j == 200 ? 1.0 : 0.0;
    });
    h.run(350);
    CHECK(rises(h.output("out")) == std::vector<std::int64_t>{0, 200});
    CHECK(rises(h.output("rise")) == std::vector<std::int64_t>{0, 50, 200});
    CHECK(rises(h.output("fall")) == std::vector<std::int64_t>{170, 280});
}

TEST_CASE("Gate Delay clears ringing and queued notes before a simultaneous reset and attack") {
    ModuleHarness h(stock("gatehold"), 8000);
    h.set("delay", 15);
    h.set("duration", 30);
    h.input("gate", 1,
            [](int, std::int64_t j) { return j == 0 || j == 100 || j == 180 ? 1.0 : 0.0; });
    h.input("reset", 1, pulseAt(180));
    h.run(640);
    CHECK(rises(h.output("out")) == std::vector<std::int64_t>{120, 300});
    CHECK(h.output("out")[180] == 0.0);
    CHECK(rises(h.output("fall")) == std::vector<std::int64_t>{540});
}

TEST_CASE(
    "Gate Delay refuses the sixty-fifth pending note and reclaims a slot on its exact release") {
    ModuleHarness h(stock("gatehold"), 8000);
    h.set("duration", 20);
    h.input("gate", 2, [](int c, std::int64_t j) {
        return c == 0 && ((j <= 128 && j % 2 == 0) || j == 160) ? 1.0 : 0.0;
    });
    h.input("touch", 1, [](int, std::int64_t j) { return double(j) / 200.0; });
    h.run(350);
    CHECK(h.output("full")[125] == 0.0);
    CHECK(h.output("full")[126] == 1.0);
    CHECK(h.output("full")[160] == 1.0);
    CHECK(h.output("full")[162] == 0.0);
    CHECK(h.output("velocity")[128] == doctest::Approx(0.63));
    CHECK(h.output("velocity")[160] == doctest::Approx(0.8));
    CHECK(rises(h.output("out", 1)).empty());
    CHECK(rises(h.output("fall")) == std::vector<std::int64_t>{320});
}
