// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Reed Pipe starts from breath and sustains the bore's fundamental across registers") {
    for (const int rate : {8000, 48000, 384000}) {
        CAPTURE(rate);
        ModuleHarness h(stock("reeds"), rate);
        h.input("pitch", 3, [](int c, std::int64_t) { return octaveOf(110.0) + 1.5 * c; });
        h.input("breath", 1, constant(1));
        h.set("air", 0);
        h.run(rate / 2);
        for (int c = 0; c < 3; ++c) {
            CAPTURE(c);
            const auto y = slice(h.output("out", c), rate / 4);
            const double target = 110.0 * std::exp2(1.5 * c);
            const double root = amplitudeAt(y, target, rate);
            const double second = amplitudeAt(y, 2 * target, rate);
            const double third = amplitudeAt(y, 3 * target, rate);
            const double cents = 1200 * std::log2(frequency(y, rate) / target);
            CHECK(std::abs(cents) < (rate == 8000 ? 2.0 : 0.2));
            CHECK(root > 0.22);
            CHECK(second < root * 0.2);
            CHECK(third > root * 0.08);
            CHECK(third < root * 0.6);
            CHECK(peak(y) < 1.0);
            CHECK(std::abs(mean(y)) < 0.015);
        }
    }
}

TEST_CASE("Reed Pipe separates air flow, pressure control and note release") {
    ModuleHarness h(stock("reeds"));
    h.set("attack", 5);
    h.input("gate", 1, [](int, std::int64_t n) { return n >= 480 && n < 24000 ? 1.0 : 0.0; });
    h.run(48000);
    CHECK(peak(slice(h.output("out"), 0, 480)) == 0.0);
    CHECK(h.output("wind")[719] == doctest::Approx(1.0 - std::exp(-1.0)));
    CHECK(h.output("wind")[24239] == doctest::Approx(std::exp(-1.0)));
    CHECK(rms(slice(h.output("out"), 12000, 23500)) > 0.08);
    CHECK(rms(slice(h.output("flow"), 12000, 23500)) > 0.01);
    CHECK(peak(slice(h.output("out"), 44000)) < 0.001);
}

TEST_CASE("Reed Pipe resonates on an audio cable alone, with no airflow") {
    ModuleHarness h(stock("reeds"));
    h.input("pitch", 1, constant(octaveOf(400.0)));
    h.input("in", 2, [](int c, std::int64_t n) {
        return n < 9600 ? sine(n, c == 0 ? 400 : 800, 0.1) : 0.0;
    });
    h.run(14400);
    const double on = rms(slice(h.output("out"), 9600, 11200));
    const double off = rms(slice(h.output("out", 1), 9600, 11200));
    CHECK(on > 0.04);
    CHECK(on > off * 10.0);
    CHECK(peak(h.output("wind")) == 0.0);
    CHECK(peak(h.output("flow")) == 0.0);
}

TEST_CASE("Reed Pipe factory patches sound from a held gate without external excitation") {
    const auto& code = stock("reeds");
    for (const auto& patch : code.factoryPatches()) {
        CAPTURE(patch.name);
        ModuleHarness h(code);
        for (const auto& [id, value] : patch.values)
            for (const auto& p : code.params())
                if (p.id == id) h.set(p.key, value);
        h.input("gate", 1, constant(1.0));
        h.run(24000);
        CHECK(peak(h.output("out")) < 1.122);
        CHECK(rms(slice(h.output("out"), 12000)) > 0.012);
    }
}
