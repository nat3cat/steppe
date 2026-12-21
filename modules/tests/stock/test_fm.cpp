// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("FM Operator tunes ratios and separates the envelope from a parallel tap") {
    ModuleHarness h(stock("fm"));
    h.set("times", 7);
    h.set("divide", 2);
    h.set("fine", 20);
    h.set("level", 60);
    h.input("pitch", 1, constant(octaveOf(220)));
    h.input("amp", 2, [](int c, std::int64_t) { return 0.5 * c; });
    h.run(12000);
    CHECK(frequency(h.output("tap"), 48000) ==
          doctest::Approx(770 * std::exp2(20.0 / 1200)).epsilon(0.00001));
    CHECK(h.output("tap", 1) == h.output("tap"));
    CHECK(peak(h.output("out")) == 0);
    CHECK(peak(h.output("out", 1)) == doctest::Approx(0.3 * peak(h.output("tap"))));
}

TEST_CASE("FM Operator gives the first two sideband pairs of a one-radian modulation") {
    ModuleHarness h(stock("fm"));
    h.input("pitch", 1, constant(octaveOf(500)));
    h.input("mod", 1, [](int, std::int64_t i) { return sine(i, 1700); });
    h.set("index", 1);
    h.run(12000);
    const auto& y = h.output("out");
    CHECK(amplitudeAt(y, 500, 48000) == doctest::Approx(0.7652).epsilon(0.01));
    for (const double hz : {1200, 2200})
        CHECK(amplitudeAt(y, hz, 48000) == doctest::Approx(0.4401).epsilon(0.02));
    for (const double hz : {2900, 3900})
        CHECK(amplitudeAt(y, hz, 48000) == doctest::Approx(0.1149).epsilon(0.04));
}

TEST_CASE("FM Operator controls aliasing at the native rate and offers optional 4x") {
    const auto& code = stock("fm");
    const auto& quality = code.params().back();
    REQUIRE(quality.key == "oversample");
    CHECK(quality.def == 0.0);
    for (const auto& patch : code.factoryPatches()) {
        for (const auto& [id, value] : patch.values)
            if (id == quality.id) CHECK(value == 0.0);
    }
    for (int high : {0, 1}) {
        CAPTURE(high);
        ModuleHarness h(code);
        h.set("oversample", high);
        h.set("index", 4);
        h.input("phase", 1,
                [](int, std::int64_t n) { return static_cast<double>(n * 19 % 480) / 480.0; });
        h.input("mod", 1, [](int, std::int64_t i) { return sine(i, 6300); });
        h.run(14400);
        // The fourth upper sideband (27.1 kHz) would fold onto 20.9 kHz
        // at an amplitude of 0.281 in an unfiltered phase lookup.
        const double alias = gainAt(h.output("out"), 20900, 48000, 2400);
        CHECK(alias < (high ? 0.003 : 0.11));
        CHECK(gainAt(h.output("out"), 14500, 48000, 2400) > 0.15);
    }
}

TEST_CASE("FM Operator feedback brightens a stationary ratio without changing its pitch") {
    ModuleHarness h(stock("fm"));
    h.input("pitch", 1, constant(octaveOf(330)));
    h.set("feedback", 40);
    h.run(4800);
    CHECK(gainAt(h.output("out"), 660, 48000, 100) > 0.2);
    CHECK(gainAt(h.output("out"), 990, 48000, 100) > 0.08);
    CHECK(frequency(slice(h.output("out"), 100), 48000) == doctest::Approx(330).epsilon(0.001));
}
