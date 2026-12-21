// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Pitch Prism puts adjacent octaves on different sides of a steady root") {
    ModuleHarness h(stock("prism"));
    h.input("pitch", 1, constant(octaveOf(440)));
    h.set("rate", 0);
    h.set("spread", 0);
    h.set("anchor", 0);
    h.set("width", 100);
    h.run(19200);
    const auto& l = h.output("left");
    const auto& r = h.output("right");
    CHECK(amplitudeAt(l, 220, 48000) > 0.25);
    CHECK(amplitudeAt(l, 880, 48000) < 1e-6);
    CHECK(amplitudeAt(r, 220, 48000) < 1e-6);
    CHECK(amplitudeAt(r, 880, 48000) > 0.25);
    CHECK(amplitudeAt(h.output("root"), 440, 48000) == doctest::Approx(1.0));
}

TEST_CASE("Pitch Prism moves the entire ladder by half a step without moving Root") {
    ModuleHarness h(stock("prism"));
    h.input("pitch", 1, constant(octaveOf(440)));
    h.input("sweep", 1, constant(0.0625));
    h.set("spread", 0);
    h.set("anchor", 0);
    h.set("width", 0);
    h.run(12000);
    CHECK(h.output("left") == h.output("right"));
    CHECK(amplitudeAt(h.output("left"), 440 * std::sqrt(2.0), 48000) > 0.20);
    CHECK(amplitudeAt(h.output("left"), 440, 48000) < 1e-5);
    CHECK(amplitudeAt(h.output("root"), 440, 48000) == doctest::Approx(1.0));
}

TEST_CASE("Pitch Prism crosses a wrap quietly and returns to its seeded voicing on reset") {
    ModuleHarness h(stock("prism"), 8000);
    h.set("rate", -2);
    h.set("step", 0.0);
    h.set("spread", 20.0);
    h.input("reset", 1, clockOf(32000));
    h.run(64000);
    CHECK(h.output("orbit")[0] == 0.0);
    CHECK(h.output("orbit")[8000] == doctest::Approx(0.75));
    for (std::string_view key : {"left", "right"}) {
        const auto& y = h.output(key);
        CHECK(slice(y, 0, 32000) == slice(y, 32000));
        CHECK(peak(y) <= 1.0);
        double delta = 0.0;
        for (std::size_t i = 1; i < 32000; ++i) delta = std::max(delta, std::abs(y[i] - y[i - 1]));
        CHECK(delta < 0.22);
    }
}
