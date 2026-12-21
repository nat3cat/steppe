// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Strike keeps the pulse width and brush decay in milliseconds across rates") {
    for (const int rate : {8000, 48000, 384000}) {
        CAPTURE(rate);
        ModuleHarness h(stock("strike"), rate);
        h.set("length", 2);
        h.set("decay", 20);
        h.input("trigger", 1, pulseAt(11));
        h.input("velocity", 1, constant(0.7));
        h.run(11 + rate / 40);
        const auto& contact = h.output("contact");
        CHECK(peak(slice(contact, 0, 11)) == 0);
        CHECK(peak(slice(contact, 11 + rate / 500)) == 0);
        CHECK(peak(contact) == doctest::Approx(0.7).epsilon(0.011));
        CHECK(mean(slice(contact, 11, 11 + rate / 500)) == doctest::Approx(0.35));
        CHECK(h.output("env")[11] == 0.7);
        CHECK(h.output("env")[11 + rate / 50] == doctest::Approx(0.0007));
        CHECK(h.output("hit")[11 + rate / 1000 - 1] == 1.0);
        CHECK(h.output("hit")[11 + rate / 1000] == 0.0);
    }
}

TEST_CASE("Strike shortens each rebound and keeps texture separate from pressure") {
    ModuleHarness h(stock("strike"));
    h.set("gap", 50);
    h.set("rebound", 80);
    h.set("mix", 100);
    h.input("trigger", 1, pulseAt(0));
    h.input("surface", 1, constant(0.0));
    h.run(12000);
    const auto hits = rises(h.output("hit"));
    REQUIRE(hits.size() == 8);
    CHECK(hits[0] == 0);
    CHECK(hits[1] == 2400);
    CHECK(hits[2] == 4128);
    CHECK(h.output("env")[hits[1]] == doctest::Approx(0.68));
    CHECK(peak(h.output("out")) < 1e-12);
    CHECK(peak(h.output("contact")) > 0.99);
}

TEST_CASE("Strike can cut a long brush and cancel future bounces") {
    ModuleHarness h(stock("strike"));
    h.input("trigger", 1, pulseAt(0));
    h.input("choke", 1, [](int, std::int64_t n) { return n >= 480 ? 1.0 : 0.0; });
    h.set("decay", 1000);
    h.set("rebound", 100);
    h.run(4800);
    CHECK(rises(h.output("hit")).size() == 1);
    CHECK(h.output("env")[480] > 0.9);
    CHECK(peak(slice(h.output("noise"), 1000)) < 1e-8);
}
