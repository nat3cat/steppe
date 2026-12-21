// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("speaker: subsonic force moves the cone without radiating a sustained signal") {
    ModuleHarness h(stock("speaker"));
    h.input("in", 1, constant(0.8));
    h.run(9600);
    CHECK(h.output("motion").back() > 0.45);
    CHECK(std::abs(h.output("emf").back()) < 1e-9);
    CHECK(std::abs(h.output("out").back()) < 1e-9);
    CHECK(peak(h.output("out")) > 0.15);
}
TEST_CASE("speaker: edge placement darkens the mic, cone travel stays independent of the mic") {
    ModuleHarness h(stock("speaker"));
    h.input("in", 1, [](int, std::int64_t n) { return sine(n, 5000, 0.5) + sine(n, 400, 0.2); });
    h.modulate("edge", 2, [](int c, std::int64_t) { return c == 0 ? -1.0 : 1.0; }, 100);
    h.run(14400);
    const auto a = slice(h.output("out"), 2400);
    const auto b = slice(h.output("out", 1), 2400);
    CHECK(amplitudeAt(a, 5000, 48000) > 2.8 * amplitudeAt(b, 5000, 48000));
    CHECK(amplitudeAt(a, 400, 48000) == doctest::Approx(amplitudeAt(b, 400, 48000)).epsilon(0.01));
    CHECK(h.output("motion") == h.output("motion", 1));
    CHECK(h.output("emf") == h.output("emf", 1));
}
TEST_CASE("speaker: moving the cone frequency and rim delay stays finite at low rates") {
    ModuleHarness h(stock("speaker"), 8000);
    h.input("in", 1, [](int, std::int64_t n) { return std::sin(n * 0.71); });
    h.modulate("depth", 1, [](int, std::int64_t n) { return std::cos(n * 0.22); }, 1);
    h.set("cutoff", 14000);
    h.run(8000);
    CHECK(h.status().outOfRange.load() == 0);
    CHECK(peak(h.output("out")) < 1.5);
}
