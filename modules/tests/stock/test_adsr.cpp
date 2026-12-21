// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <vector>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

namespace {
void shortNote(ModuleHarness& h) {
    h.set("attack", 10);
    h.set("decay", 20);
    h.set("sustain", 25);
    h.set("release", 5);
    h.set("attack_curve", 0);
    h.set("decay_curve", 0);
    h.set("release_curve", 0);
}
}  // namespace

TEST_CASE("adsr: a held note captures velocity and releases from whichever stage is playing") {
    ModuleHarness h(stock("adsr"));
    shortNote(h);
    h.input("gate", 2, [](int c, std::int64_t n) { return n < (c == 0 ? 2000 : 240) ? 1.0 : 0.0; });
    h.input("velocity", 1, [](int, std::int64_t n) { return n == 0 ? 0.8 : 0.1; });
    h.run(2400);
    const auto& v = h.output("envelope");
    CHECK(v[239] == doctest::Approx(0.4));
    CHECK(v[479] == doctest::Approx(0.8));
    CHECK(v[959] == doctest::Approx(0.5));
    CHECK(v[1439] == doctest::Approx(0.2));
    CHECK(v[1999] == doctest::Approx(0.2));
    CHECK(h.output("inverted")[1999] == doctest::Approx(0.8));
    CHECK(v[2119] == doctest::Approx(0.1));
    CHECK(v[2239] == 0);
    CHECK(h.output("envelope", 1)[359] == doctest::Approx(0.2));
    CHECK(h.output("envelope", 1)[479] == 0);
    CHECK(rises(h.output("end_of_cycle", 1)) == std::vector<std::int64_t>{479});
    const auto& end = h.output("end_of_cycle");
    CHECK(rises(end) == std::vector<std::int64_t>{2239});
    CHECK(std::count(end.begin(), end.end(), 1.0) == 48);
}

TEST_CASE("adsr: a one-frame trigger and an open loop play the same first contour") {
    ModuleHarness hit(stock("adsr")), loop(stock("adsr"));
    shortNote(hit);
    shortNote(loop);
    hit.set("mode", 1);
    loop.set("mode", 2);
    hit.input("gate", 1, [](int, std::int64_t n) { return n == 0 ? 1.0 : 0.0; });
    hit.run(5100);
    loop.run(5100);
    CHECK(slice(hit.output("envelope"), 0, 1680) == slice(loop.output("envelope"), 0, 1680));
    CHECK(rises(hit.output("end_of_cycle")).size() == 1);
    const std::vector<std::int64_t> ends = {1679, 3359, 5039};
    CHECK(rises(loop.output("end_of_cycle")) == ends);
    CHECK(peak(slice(hit.output("envelope"), 1680)) == 0);
}

TEST_CASE("adsr: the attack rejoins its curve and a quieter retrigger never steps down") {
    ModuleHarness h(stock("adsr"));
    shortNote(h);
    h.input("gate", 1, constant(1));
    h.input("retrigger", 1, [](int, std::int64_t n) { return n == 1600 || n == 1960 ? 1.0 : 0.0; });
    h.input("velocity", 1, [](int, std::int64_t n) { return n < 1960 ? 1.0 : 0.3; });
    h.run(2500);
    const auto& v = h.output("envelope");
    CHECK(v[1599] == 0.25);
    CHECK(v[1600] - v[1599] == doctest::Approx(1.0 / 480));
    CHECK(v[1959] == 1);
    CHECK(v[1960] > 0.99);
    CHECK(v[2439] == doctest::Approx(0.3));
}

TEST_CASE("adsr: opposite cable bends reach the same peak on the same frame") {
    ModuleHarness h(stock("adsr"));
    shortNote(h);
    h.input("gate", 1, constant(1));
    h.modulate("attack_curve", 2, [](int c, std::int64_t) { return c == 0 ? -1 : 1; }, 80);
    h.run(480);
    CHECK(h.output("envelope")[239] < 0.2);
    CHECK(h.output("envelope", 1)[239] > 0.8);
    CHECK(h.output("envelope")[479] == 1);
    CHECK(h.output("envelope", 1)[479] == 1);
}
