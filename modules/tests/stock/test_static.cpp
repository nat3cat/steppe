// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <numeric>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Static spans five ordered spectra at similar power") {
    ModuleHarness h(stock("static"));
    h.set("color", 0);
    h.modulate("color", 5, [](int c, std::int64_t) { return 0.5 * (c - 2); }, 6);
    h.run(96000);
    CHECK((h.output("out", 0) == h.output("red", 0)));
    CHECK((h.output("out", 1) == h.output("pink", 1)));
    CHECK((h.output("out", 2) == h.output("white", 2)));
    double previous = 0.0;
    for (int c = 0; c < 5; ++c) {
        CAPTURE(c);
        const auto& y = h.output("out", c);
        const double slope = bandPower(y, 3200, 48000, 6) / bandPower(y, 400, 48000, 6);
        CAPTURE(slope);
        CHECK(rms(y) > 0.145);
        CHECK(rms(y) < 0.215);
        CHECK(slope > previous * 2.5);
        if (c == 1) CHECK(slope == doctest::Approx(1.0).epsilon(0.45));
        if (c == 2) CHECK(slope == doctest::Approx(8.0).epsilon(0.25));
        previous = slope;
    }
}

TEST_CASE("Static replays the exact texture at Reset and separates stereo width from pitch color") {
    ModuleHarness h(stock("static"));
    h.input("reset", 1, clockOf(512));
    h.modulate("link", 3, [](int c, std::int64_t) { return c - 1.0; }, 100);
    h.run(2048);
    CHECK((slice(h.output("pink"), 0, 512) == slice(h.output("pink"), 512, 1024)));
    CHECK((h.output("out", 2) == h.output("right", 2)));
    CHECK((h.output("out", 1) != h.output("right", 1)));
    const auto& l = h.output("out");
    const auto& r = h.output("right");
    CHECK(std::inner_product(l.begin(), l.end(), r.begin(), 0.0) ==
          doctest::Approx(-std::inner_product(l.begin(), l.end(), l.begin(), 0.0)));
    h.set("pattern", 4);
    h.run(512);
    CHECK((slice(h.output("white"), 0, 512) != slice(h.output("white"), 2048)));
}

TEST_CASE("Static keeps the stereo correlation dial calibrated") {
    ModuleHarness h(stock("static"));
    h.set("color", 0);
    h.set("link", 45);
    h.run(48000);
    const auto& l = h.output("out");
    const auto& r = h.output("right");
    const double corr =
        std::inner_product(l.begin(), l.end(), r.begin(), 0.0) / (48000 * rms(l) * rms(r));
    CHECK(corr == doctest::Approx(0.45).epsilon(0.03));
}
