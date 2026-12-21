// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("upsample: four consecutive samples per voice and an aligned dry path") {
    ModuleHarness h(stock("upsample"));
    h.set("oversample", 1);
    h.input("in", 4, [](int c, std::int64_t n) { return c == 0 ? sine(n, 3000.0) : 0.1 * c; });
    h.run(512);
    CHECK(h.channels("bus") == 16);
    CHECK(h.channels("dry") == 4);
    for (int c = 1; c < 4; ++c) {
        for (int k = 0; k < 4; ++k)
            CHECK(h.output("bus", 4 * c + k)[511] == doctest::Approx(c * 0.1).epsilon(1e-4));
        CHECK(h.output("dry", c)[511] == doctest::Approx(c * 0.1).epsilon(1e-4));
    }
    // Re-interleave into a 192 kHz trace.
    std::vector<double> high;
    for (int i = 256; i < 512; ++i)
        for (int k = 0; k < 4; ++k) high.push_back(h.output("bus", k)[static_cast<std::size_t>(i)]);
    CHECK(frequency(high, 192000) == doctest::Approx(3000.0).epsilon(1e-4));
    CHECK(amplitudeAt(high, 3000, 192000) > 0.999);
    CHECK(amplitudeAt(high, 45000, 192000) < 0.0001);
}
TEST_CASE("upsample: excess voices never spill into another lane") {
    ModuleHarness h(stock("upsample"));
    h.set("oversample", 1);
    h.input("in", 16, [](int c, std::int64_t) { return c > 3 ? 1.0 : 0.0; });
    h.run(100);
    CHECK(h.channels("bus") == 16);
    for (int c = 0; c < 16; ++c) CHECK(peak(h.output("bus", c)) == 0);
    CHECK(h.status().outOfRange.load() == 0);
}

TEST_CASE("upsample: native rate by default, no filtering or change in polyphony") {
    ModuleHarness h(stock("upsample"));
    h.input("in", 16, [](int c, std::int64_t n) { return n == c ? -0.75 : 0.0; });
    h.run(64);
    CHECK(h.channels("bus") == 16);
    for (int c = 0; c < 16; ++c) CHECK(h.output("bus", c)[static_cast<std::size_t>(c)] == -0.75);
}
