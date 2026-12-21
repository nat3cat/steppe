// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Particle Rain clocking latches a note, its velocity and a one millisecond gate") {
    ModuleHarness h(stock("particle"));
    h.set("center", 500);
    h.set("span", 0);
    h.set("tail", 100);
    h.set("width", 0);
    h.input("root", 2, [](int c, std::int64_t) { return static_cast<double>(c); });
    h.input("trigger", 1, pulseAt(29));
    h.run(12000);
    for (int c = 0; c < 2; ++c) {
        const auto& y = h.output("left", c);
        CHECK(y == h.output("right", c));
        CHECK(peak(slice(y, 0, 29)) == 0);
        CHECK(rises(h.output("gate", c)) == std::vector<std::int64_t>{29});
        CHECK(h.output("gate", c)[76] == 1);
        CHECK(h.output("gate", c)[77] == 0);
        CHECK(h.output("pitch", c)[29] == doctest::Approx(octaveOf(500) + c));
        CHECK(frequency(slice(y, 29, 4800), 48000) ==
              doctest::Approx(500 * (c + 1)).epsilon(0.001));
        CHECK(h.output("velocity", c)[29] > 0.2);
        CHECK(h.output("velocity", c).back() == h.output("velocity", c)[29]);
        const double early = rms(slice(y, 29, 989));
        const double late = rms(slice(y, 4829, 5789));
        CHECK(late / early == doctest::Approx(0.001));
    }
}

TEST_CASE("Particle Rain clumps give longer gaps and more short intervals at comparable density") {
    for (int clump : {0, 100}) {
        CAPTURE(clump);
        ModuleHarness h(stock("particle"), 8000);
        h.set("clump", clump);
        h.set("rate", 24);
        h.run(160000);
        const auto onsets = rises(h.output("gate"));
        REQUIRE(onsets.size() > 180);
        REQUIRE(onsets.size() < 700);
        int shortGaps = 0, longGaps = 0;
        for (std::size_t n = 1; n < onsets.size(); ++n) {
            const auto gap = onsets[n] - onsets[n - 1];
            if (gap < 80) ++shortGaps;
            if (gap > 2000) ++longGaps;
        }
        const double fraction = static_cast<double>(shortGaps) / static_cast<double>(onsets.size());
        if (clump == 0) {
            CHECK(fraction < 0.30);
            CHECK(longGaps < 6);
        } else {
            CHECK(fraction > 0.45);
            CHECK(longGaps > 10);
        }
        CHECK(rms(h.output("left")) > 0.015);
        CHECK(h.output("left") != h.output("right"));
    }
}

TEST_CASE("Particle Rain stays bounded when collisions continually reuse all eight slots") {
    ModuleHarness h(stock("particle"), 8000);
    h.set("rate", 2000);
    h.set("tail", 1500);
    h.set("center", 16000);
    h.run(16000);
    CHECK(peak(h.output("left")) <= 1.0);
    CHECK(peak(h.output("right")) <= 1.0);
    CHECK(*std::max_element(h.output("pitch").begin(), h.output("pitch").end()) <=
          octaveOf(3360.0) + 1e-12);
}
