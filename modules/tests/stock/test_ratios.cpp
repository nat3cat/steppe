// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Ratios plays seven against five and meets twice a beat, including a moving crossing") {
    ModuleHarness h(stock("ratios"));
    h.set("count_a", 7);
    h.set("beats_a", 1);
    h.set("count_b", 5);
    h.set("beats_b", 1);
    song(h, 120);
    h.run(24000);
    CHECK(rises(h.output("tick_a")) ==
          std::vector<std::int64_t>{0, 3429, 6858, 10286, 13715, 17143, 20572});
    CHECK(rises(h.output("tick_b")) == std::vector<std::int64_t>{0, 4800, 9600, 14400, 19200});
    CHECK(rises(h.output("meet")) == std::vector<std::int64_t>{0, 12000});
    CHECK(h.output("ramp_a")[12000] == doctest::Approx(0.5));
    CHECK(h.output("ramp_b")[12000] == doctest::Approx(0.5));
    CHECK(h.output("spread")[6000] == doctest::Approx(1.0));
    CHECK(h.output("spread")[12000] == 0.0);
}

TEST_CASE("Ratios locates both phase ramps directly on the song across off-grid host calls") {
    for (const auto start : {3217, -47}) {
        ModuleHarness a(stock("ratios")), b(stock("ratios"));
        for (auto* h : {&a, &b}) {
            h->startAt(start);
            song(*h, 137.25, 148.025);
            h->set("count_a", 7);
            h->set("beats_a", 1);
            h->set("count_b", 5);
            h->set("beats_b", 1);
        }
        a.run(20000);
        b.runSplit(20000, {21, 16, 1, 91, 127});
        for (const auto* key : {"ramp_a", "ramp_b", "spread", "meet", "tick_a", "tick_b"})
            CHECK(a.output(key) == b.output(key));
        for (int n : {0, 1, 222, 12567, 19999}) {
            const double beat = 148.025 + n * 137.25 / 60.0 / 48000.0;
            CHECK(a.output("ramp_a")[n] == doctest::Approx(std::fmod(beat * 7.0, 1.0)));
            CHECK(a.output("ramp_b")[n] == doctest::Approx(std::fmod(beat * 5.0, 1.0)));
        }
        CHECK(a.output("tick_a").front() == 0.0);
        CHECK(a.output("tick_b").front() == 0.0);
    }
}

TEST_CASE("Ratios counts whole input ramps and can rebase a fraction of the way through one") {
    ModuleHarness h(stock("ratios"));
    h.input("phase", 2, [](int c, std::int64_t n) {
        return double(n % (1200 + 600 * c)) / (1200.0 + 600 * c);
    });
    h.set("count_a", 1);
    h.set("beats_a", 2);
    h.set("count_b", 3);
    h.set("beats_b", 2);
    h.input("reset", 1, pulseAt(3900));
    h.run(8800);
    CHECK(rises(h.output("tick_a")) == std::vector<std::int64_t>{0, 2400, 3900, 6300, 8700});
    CHECK(rises(h.output("tick_a", 1)) == std::vector<std::int64_t>{0, 3600, 3900, 7500});
    CHECK(rises(h.output("meet")) ==
          std::vector<std::int64_t>{0, 1200, 2400, 3600, 3900, 5100, 6300, 7500, 8700});
    CHECK(h.output("ramp_b")[3900] == 0.0);
}

TEST_CASE("Ratios silences a stopped timeline and clocks unison on both ramps") {
    ModuleHarness h(stock("ratios"), 8000);
    h.set("count_a", 3);
    h.set("beats_a", 2);
    h.set("count_b", 6);
    h.set("beats_b", 4);
    h.run(130);
    song(h, 100);
    h.run(3201);
    h.transport({});
    h.run(30);
    CHECK(rises(h.output("tick_a")) == std::vector<std::int64_t>{130, 3330});
    CHECK(h.output("tick_a") == h.output("tick_b"));
    CHECK(h.output("meet") == h.output("tick_a"));
    CHECK(h.output("tick_a")[3331] == 0.0);
    CHECK(h.output("ramp_b").back() == 0.0);
}

TEST_CASE("Ratios Run prevents a stopped phase source from inventing a downbeat") {
    ModuleHarness h(stock("ratios"));
    h.input("phase", 1, constant(0.0));
    h.input("run", 1, [](int, std::int64_t n) { return n >= 150 && n < 160 ? 1.0 : 0.0; });
    h.run(300);
    CHECK(rises(h.output("tick_a")) == std::vector<std::int64_t>{150});
    CHECK(h.output("tick_b")[160] == 0.0);
}

TEST_CASE(
    "Ratios preserves the first representable tick on a locate and does not repeat it one frame "
    "later") {
    for (const int at : {924, 925}) {
        ModuleHarness h(stock("ratios"), 8000);
        h.set("count_a", 4);
        h.set("beats_a", 1);
        h.set("count_b", 8);
        h.set("beats_b", 1);
        h.startAt(at);
        song(h, 130, at * 130.0 / 60.0 / 8000.0);
        h.run(25);
        const double expected = at == 924 ? 1.0 : 0.0;
        CHECK(h.output("tick_a").front() == expected);
        CHECK(h.output("tick_b").front() == expected);
        CHECK(h.output("meet").front() == expected);
        CHECK(h.output("ramp_a").front() > 0.0);
        CHECK(h.output("ramp_a").front() < 0.01);
    }
}
