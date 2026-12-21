// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Wall Taps times the four walls at the speed of sound") {
    ModuleHarness h(stock("taps"), 34300);
    h.set("width", 4);
    h.set("depth", 7);
    h.set("pan", 0);
    h.set("reach", 0);
    h.set("spacing", 0);
    h.input("in", 2, [](int c, std::int64_t n) { return n == 0 && c == 1 ? 1.0 : 0.0; });
    h.run(810);
    CHECK(h.channels("out_l") == 1);
    CHECK(h.output("direct")[0] == 0.5);
    CHECK(h.output("out_l") == h.output("out_r"));
    CHECK(h.output("left") == h.output("right"));
    CHECK(h.output("front") == h.output("rear"));
    CHECK(peak(slice(h.output("left"), 0, 400)) == 0);
    CHECK(h.output("left")[400] > 0.2);
    CHECK(peak(slice(h.output("front"), 0, 700)) == 0);
    CHECK(h.output("front")[700] > 0.15);
    CHECK(h.output("out_l")[400] == 0.5 * h.output("left")[400]);
}

TEST_CASE("Wall Taps swaps the stereo field when a source moves across the centre") {
    ModuleHarness a(stock("taps")), b(stock("taps"));
    a.set("pan", 72);
    b.set("pan", -72);
    for (auto* h : {&a, &b}) {
        h->input("in", 1, [](int, std::int64_t n) { return sine(n, 659); });
        h->run(4800);
    }
    CHECK(a.output("out_l") != a.output("out_r"));
    CHECK(a.output("out_l") == b.output("out_r"));
    CHECK(a.output("right") == b.output("left"));
    CHECK(peak(a.output("right")) > peak(a.output("left")));
}
