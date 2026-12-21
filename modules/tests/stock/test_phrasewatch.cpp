// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <cstdint>
#include <vector>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

namespace {
void line(ModuleHarness& h, const std::vector<double>& notes) {
    h.input("in", 1, [notes](int, std::int64_t i) { return notes.at(i / 240) / 12.0; });
    h.input("strike", 1, clockOf(240));
}
}  // namespace
TEST_CASE("Phrase Watch catches a theme, inversion and retrograde in different keys") {
    ModuleHarness h(stock("phrasewatch"));
    line(h, {3, 5, 10, 8, -1, -3, -8, -6, 12, 14, 9, 7});
    h.input("touch", 1, constant(0.37));
    h.run(12 * 240);
    CHECK(rises(h.output("gate")) == std::vector<std::int64_t>{720});
    CHECK(rises(h.output("mirror")) == std::vector<std::int64_t>{1680});
    CHECK(rises(h.output("back")) == std::vector<std::int64_t>{2640});
    CHECK(h.output("progress")[240] == doctest::Approx(1.0 / 3));
    CHECK(h.output("progress")[480] == doctest::Approx(2.0 / 3));
    CHECK(h.output("progress")[720] == 1.0);
    CHECK(h.output("score")[720] == 1.0);
    CHECK(h.output("velocity").back() == 0.37);
    CHECK(h.output("pitch").back() == 0.25);
}
TEST_CASE("Phrase Watch learns a microtonal pattern including the coincident attack, then resets") {
    ModuleHarness h(stock("phrasewatch"));
    line(h, {0, 1.5, -1, 4.7, 4, 5.5, 3, 8.7, 7, 9, 14, 12});
    h.set("tolerance", 0);
    h.input("learn", 2, [](int c, std::int64_t i) { return c == 1 && i == 720 ? 1.0 : 0.0; });
    h.input("reset", 1, pulseAt(1920));
    h.run(12 * 240);
    CHECK(rises(h.output("gate")) == std::vector<std::int64_t>{2640});
    CHECK(rises(h.output("gate", 1)) == std::vector<std::int64_t>{1680, 2640});
    CHECK(h.output("pitch", 1)[1680] == doctest::Approx(4.0 / 12));
}
TEST_CASE("Phrase Watch recognizes contour and octave changes with overlapping windows") {
    for (int mode = 0; mode < 3; ++mode) {
        ModuleHarness h(stock("phrasewatch"));
        h.set("length", 3);
        h.set("mode", mode);
        h.set("step_1", 2);
        h.set("step_2", 2);
        line(h, {0, 2, 4.3, 6.3, 9.3, -0.7, 1.3});
        h.run(7 * 240);
        const auto hits = rises(h.output("gate"));
        if (mode == 0) CHECK(hits == std::vector<std::int64_t>{480, 720});
        if (mode == 1) CHECK(hits == std::vector<std::int64_t>{480, 720, 960});
        if (mode == 2) CHECK(hits == std::vector<std::int64_t>{480, 720, 1440});
    }
}
