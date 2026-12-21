// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Turn Echo shortens one side and crosses only the returns") {
    ModuleHarness h(stock("echo"));
    h.set("time", 10);
    h.set("skew", 25);
    h.set("mix", 100);
    h.set("motion", 0);
    h.set("cross", 100);
    h.set("feedback", 60);
    h.input("in_l", 2, [](int c, std::int64_t n) { return n == 7 ? 0.2 * (1 + c) : 0.0; });
    h.input("in_r", 1, constant(0));
    h.run(1500);
    CHECK(h.channels("out_l") == 1);
    CHECK(h.output("wet_l") == h.output("out_l"));
    CHECK(h.output("wet_r") == h.output("out_r"));
    CHECK(peak(slice(h.output("out_l"), 0, 487)) < 1e-12);
    CHECK(h.output("out_l")[487] == doctest::Approx(0.3));
    CHECK(peak(slice(h.output("out_r"), 0, 847)) < 1e-12);
    CHECK(h.output("out_r")[847] > 0.06);
    CHECK(h.output("out_l")[1327] > 0.015);
}

TEST_CASE("Turn Echo inserts break the normal without muting the initial echo") {
    ModuleHarness h(stock("echo"), 8000);
    h.set("time", 2);
    h.set("skew", 0);
    h.set("motion", 0);
    h.set("cross", 0);
    h.input("in_l", 1, [](int, std::int64_t n) { return n == 0 ? 0.7 : 0.0; });
    h.input("loop_l", 1, constant(0));
    h.run(256);
    CHECK(h.output("wet_l")[16] == 0.7);
    CHECK(h.output("wet_r")[16] == 0.7);
    CHECK(peak(slice(h.output("wet_l"), 17)) == 0.0);
    CHECK(h.output("wet_r")[32] > 0.25);
}

TEST_CASE("Turn Echo moves reproducibly on a seek split into single frames") {
    ModuleHarness a(stock("echo")), b(stock("echo")), c(stock("echo"), 48000, 12367);
    for (auto* h : {&a, &b, &c}) {
        h->startAt(3217);
        h->set("time", 7);
        h->set("motion", 1.4);
        h->set("rate", 3.2);
        h->set("mix", 100);
        h->set("feedback", 67);
        h->modulate("feedback", 1, [](int, std::int64_t n) { return sine(n, 1.2); }, 30);
        h->input("in_l", 1, [](int, std::int64_t n) { return sine(n, 733, 0.8); });
    }
    a.run(33000);
    b.runSplit(33000, {1, 1, 1, 19, 13, 101});
    c.run(33000);
    CHECK(a.output("out_l") == b.output("out_l"));
    CHECK(a.output("out_r") == b.output("out_r"));
    CHECK(a.output("out_l") != a.output("out_r"));
    CHECK(a.output("out_l") != c.output("out_l"));
    CHECK(peak(a.output("out_l")) < 1.1);
}

TEST_CASE("Turn Echo preserves full-scale first passes and bounds a hot external return") {
    ModuleHarness h(stock("echo"));
    h.set("time", 5);
    h.set("skew", 0);
    h.set("motion", 0);
    h.set("cross", 0);
    h.set("feedback", 98);
    h.input("in_l", 1, [](int, std::int64_t n) { return n == 0 ? 1.0 : 0.0; });
    h.input("loop_l", 1, [](int, std::int64_t n) { return n >= 1 ? -100.0 : 0.0; });
    h.run(720);
    CHECK(h.output("wet_l")[240] == 1);
    CHECK(h.output("wet_l")[241] < -1);
    CHECK(peak(h.output("wet_l")) <= 1.08);
}
