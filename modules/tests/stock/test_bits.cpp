// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Bit Sampler recycles sub-step input into the correct long-term average") {
    ModuleHarness h(stock("bits"));
    h.set("bits", 2);
    h.set("feedback", 100);
    h.set("rate", 48000);
    h.input("in", 1, constant(0.125));
    h.run(1024);
    CHECK(mean(h.output("out")) == 0.125);
    CHECK(peak(h.output("out")) == 1.0);
}

TEST_CASE("Bit Sampler uses the first frame, clock edges and a phase-reset sample exactly") {
    ModuleHarness internal(stock("bits"));
    internal.set("rate", 12000);
    internal.input("in", 1, [](int, std::int64_t n) { return n / 16.0; });
    internal.input("reset", 1, pulseAt(6));
    internal.run(16);
    const double expected[] = {0, 0, 0, 0, 4, 4, 6, 6, 6, 6, 10, 10, 10, 10, 14, 14};
    for (int n = 0; n < 16; ++n) CHECK(internal.output("held")[n] * 16 == expected[n]);

    ModuleHarness external(stock("bits"));
    external.set("bits", 2);
    external.input("in", 1, [](int, std::int64_t n) { return n < 7 ? -0.7 : 0.34; });
    external.input("clock", 1,
                   [](int, std::int64_t n) { return (n >= 3 && n <= 8) || n == 11 ? 1.0 : 0.0; });
    external.input("reset", 1, pulseAt(11));
    external.run(20);
    CHECK(external.output("out")[2] == 0.0);
    CHECK(external.output("out")[3] == -1.0);
    CHECK(external.output("out")[10] == -1.0);
    CHECK(external.output("error")[10] == doctest::Approx(0.3));
    CHECK(external.output("out")[11] == 0.0);
    CHECK(external.output("error")[11] == doctest::Approx(0.34));
}

TEST_CASE("Bit Sampler dither is repeatable per voice and its residual restores every held value") {
    ModuleHarness a(stock("bits")), b(stock("bits"));
    for (auto* h : {&a, &b}) {
        h->set("dither", 100);
        h->set("bits", 4);
        h->set("rate", 16000);
        h->input("in", 2, constant(0.33));
        h->run(2048);
    }
    CHECK(a.output("out", 0) == b.output("out", 0));
    CHECK(a.output("out", 0) != a.output("out", 1));
    const auto& dry = a.output("held");
    const auto& wet = a.output("out");
    const auto& error = a.output("error");
    double difference = 0;
    for (std::size_t n = 0; n < dry.size(); ++n)
        difference = std::max(difference, std::abs(dry[n] - wet[n] - error[n]));
    CHECK(difference < 1e-14);
    CHECK(mean(wet) == doctest::Approx(0.33).epsilon(0.03));
}

TEST_CASE("Bit Sampler clears a half-step error at silence even with full recycling") {
    ModuleHarness h(stock("bits"));
    h.set("bits", 2);
    h.set("feedback", 100);
    h.set("rate", 48000);
    h.input("in", 1, [](int, std::int64_t n) { return n == 0 ? 0.5 : 0.0; });
    h.run(64);
    CHECK(h.output("out")[0] == 1.0);
    CHECK(peak(slice(h.output("out"), 1)) == 0.0);
}
