// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE(
    "rectifier: full wave doubles frequency, subtracting the halves reconstructs the original") {
    ModuleHarness h(stock("rectifier"));
    h.input("in", 1, [](int, std::int64_t n) { return sine(n, 750); });
    h.run(2048);
    CHECK(amplitudeAt(h.output("full"), 1500, 48000) > 0.4);
    CHECK(amplitudeAt(h.output("full"), 750, 48000) < 0.001);
    for (std::size_t i = 0; i < 64; ++i)
        CHECK(h.output("positive")[i] - h.output("negative")[i] ==
              sine(static_cast<std::int64_t>(i), 750));
}
TEST_CASE("rectifier: a rounded dead zone can be modulated per voice") {
    ModuleHarness h(stock("rectifier"));
    h.set("bend", 100);
    h.input("in", 1, constant(-0.5));
    h.modulate("drop", 2, [](int c, std::int64_t) { return 0.25 * (c + 1); }, 1);
    h.run(1);
    CHECK(h.output("negative")[0] == doctest::Approx(0.0625));
    CHECK(h.output("notch", 1)[0] == 0.0);
}
