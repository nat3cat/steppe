// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Contrary reflects scale degrees and recognises crossings across a unison") {
    ModuleHarness h(stock("contrary"));
    h.input("in", 1, [](int, std::int64_t n) {
        const int lead[] = {0, 4, 0, -1, -5};
        return lead[n / 150] / 12.0;
    });
    h.input("strike", 1, clockOf(150));
    h.run(720);
    const int answer[] = {0, -3, 0, 2, 5};
    for (std::size_t j = 0; j < 5; ++j)
        CHECK(h.output("pitch")[j * 150] * 12.0 == doctest::Approx(answer[j]));
    CHECK(rises(h.output("cross")) == std::vector<std::int64_t>{450});
    CHECK(rises(h.output("gate")) == std::vector<std::int64_t>{0, 150, 300, 450, 600});
}

TEST_CASE("Contrary delays the melody but lets another clock decide when to answer") {
    ModuleHarness h(stock("contrary"));
    h.set("first_note", 1);
    h.set("lag", 1);
    h.input("in", 1, [](int, std::int64_t n) {
        const int lead[] = {2, 5, 7, 9};
        return lead[n / 200] / 12.0;
    });
    h.input("strike", 1, clockOf(200));
    h.input("clock", 1, [](int, std::int64_t n) { return n % 200 >= 130 ? 1.0 : 0.0; });
    h.input("touch", 1,
            [](int, std::int64_t n) { return 0.2 + 0.1 * static_cast<double>(n / 200); });
    h.input("reset", 1, pulseAt(600));
    h.run(800);
    CHECK(rises(h.output("gate")) == std::vector<std::int64_t>{330, 530});
    CHECK(h.output("pitch")[330] * 12.0 == doctest::Approx(2.0));
    CHECK(h.output("pitch")[530] * 12.0 == doctest::Approx(-1.0));
    CHECK(h.output("direct")[530] * 12.0 == doctest::Approx(5.0));
    CHECK(h.output("velocity")[530] == doctest::Approx(0.3));
}

TEST_CASE("Contrary shares a microtonal scale without multiplying the number of melodies") {
    ModuleHarness h(stock("contrary"));
    h.input("scale", 4, [](int c, std::int64_t) {
        const double set[] = {0.6, 1.0, 0.0, 0.3};
        return set[c];
    });
    h.input("in", 2, [](int c, std::int64_t) { return c == 0 ? 0.3 : -0.4; });
    h.modulate("side", 2, [](int c, std::int64_t) { return c; }, 1.0);
    h.run(4);
    CHECK(h.channels("pitch") == 2);
    CHECK(h.output("pitch")[0] == doctest::Approx(-0.4));
    CHECK(h.output("pitch", 1)[0] == doctest::Approx(-0.7));
}

TEST_CASE("Contrary starts an independent first-note axis when a voice returns") {
    ModuleHarness h(stock("contrary"));
    h.set("first_note", 1);
    h.input("in", 2, constant(0.0));
    h.input("strike", 2, constant(1.0));
    h.run(32);
    h.input("in", 1, constant(0.0));
    h.input("strike", 1, constant(0.0));
    h.run(32);
    h.input("in", 2, constant(7.0 / 12.0));
    h.input("strike", 2, constant(1.0));
    h.run(32);
    CHECK(h.output("pitch", 0)[64] * 12.0 == doctest::Approx(-7.0));
    CHECK(h.output("pitch", 1)[64] * 12.0 == doctest::Approx(7.0));
}
