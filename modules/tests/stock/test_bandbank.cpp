// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Band Scanner gives each of 16 bands a matching pitch and unity peak gain") {
    ModuleHarness h(stock("bandbank"));
    h.set("base", 200);
    h.set("step", 4);
    const auto hz = [](int c) { return 200.0 * std::exp2(c / 3.0); };
    h.input("in", 16, [&](int c, std::int64_t n) { return sine(n, hz(c), 0.2); });
    h.run(12288);
    CHECK(h.channels("bands") == 16);
    CHECK(h.channels("weight") == 16);
    CHECK(h.channels("tuned") == 16);
    CHECK(h.channels("mix") == 1);
    for (int c = 0; c < 16; ++c) {
        CHECK(h.output("tuned", c)[0] == doctest::Approx(octaveOf(hz(c))));
        CHECK(gainAt(h.output("bands", c), hz(c), 48000, 4096) ==
              doctest::Approx(0.2).epsilon(0.0001));
    }
}

TEST_CASE("Band Scanner crossfades a mono signal between bands without dropping other lanes") {
    ModuleHarness h(stock("bandbank"));
    h.set("base", 100);
    h.set("step", 5);
    h.set("width", 1);
    h.set("scan", 50);
    h.input("in", 1, [](int, std::int64_t n) { return sine(n, 800); });
    h.run(4096);
    REQUIRE(h.channels("bands") == 16);
    for (int c = 0; c < 16; ++c) {
        CHECK(h.output("weight", c)[0] == (c == 7 || c == 8 ? 0.5 : 0.0));
        CHECK(peak(h.output("bands", c)) > 0.001);
    }
    const auto& a = h.output("bands", 7);
    const auto& b = h.output("bands", 8);
    const auto& mix = h.output("mix");
    for (std::size_t n : {1, 29, 2048, 3999}) CHECK(mix[n] == 0.5 * (a[n] + b[n]));
}

TEST_CASE("Band Scanner respects pitch per band and fades out-of-range frequencies at 8 kHz") {
    ModuleHarness h(stock("bandbank"), 8000);
    h.set("base", 500);
    h.set("step", 0);
    h.input("pitch", 16, [](int c, std::int64_t) { return c - 8.0; });
    h.input("in", 1, constant(1.0));
    h.run(128);
    CHECK(peak(h.output("bands", 0)) == 0.0);
    CHECK(peak(h.output("bands", 8)) > 0.05);
    CHECK(peak(h.output("bands", 11)) == 0.0);
    CHECK(peak(h.output("bands", 15)) == 0.0);
}

TEST_CASE("Band Scanner widens stored resonances without multiplying their peaks") {
    ModuleHarness h(stock("bandbank"));
    h.set("base", 800);
    h.set("step", 0);
    h.set("q", 48);
    h.modulate("q", 1, [](int, std::int64_t n) { return n < 7200 ? 0.0 : -1.0; }, 48);
    h.input("in", 1, [](int, std::int64_t n) { return sine(n, 800, 0.25); });
    h.run(8000);
    CHECK(peak(slice(h.output("bands", 15), 7200)) < 0.27);
    CHECK(peak(slice(h.output("bands", 15), 7200)) > 0.24);
}
