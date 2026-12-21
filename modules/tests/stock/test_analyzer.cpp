// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("analyzer: band, strongest partial and power share separate simultaneous tones") {
    ModuleHarness h(stock("analyzer"));
    h.set("center", 750);
    h.set("threshold", -10);
    h.set("decay", 0);
    h.input("in", 2,
            [](int c, std::int64_t n) { return c == 0 ? sine(n, 750) : sine(n, 3000, 0.5); });
    h.run(6144);
    CHECK(h.channels("band") == 1);
    CHECK(h.output("band").back() == doctest::Approx(0.5).epsilon(0.01));
    CHECK(h.output("gate").back() == 1.0);
    CHECK(h.output("peak").back() ==
          doctest::Approx(std::log2(750 / 261.6255653005986)).epsilon(0.003));
    CHECK(h.output("centroid").back() ==
          doctest::Approx(std::log2(1200 / 261.6255653005986)).epsilon(0.005));
    CHECK(h.output("share").back() == doctest::Approx(0.8).epsilon(0.02));
    h.set("center", 3000);
    h.run(5000);
    CHECK(h.output("share").back() == doctest::Approx(0.2).epsilon(0.02));
    CHECK(h.output("gate").back() == 0.0);
}
TEST_CASE("analyzer: silence releases the band and retains pitch") {
    ModuleHarness h(stock("analyzer"));
    h.set("center", 440);
    h.set("decay", 0);
    h.input("in", 1, [](int, std::int64_t n) { return n < 4096 ? sine(n, 440) : 0.0; });
    h.run(8500);
    CHECK(h.output("band").back() == 0.0);
    CHECK(h.output("gate").back() == 0.0);
    CHECK(h.output("share").back() == 0.0);
    CHECK(h.output("peak")[4000] == doctest::Approx(0.75).epsilon(0.01));
    CHECK(h.output("peak").back() == h.output("peak")[7000]);
}
