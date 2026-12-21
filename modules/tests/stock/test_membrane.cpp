// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Twin Heads excites the circular modes selected by strike radius") {
    ModuleHarness h(stock("membrane"));
    h.set("air", 0);
    h.set("flex", 0);
    h.set("tune", 0);
    h.set("decay", 3000);
    h.set("radius", 0);
    h.input("pitch", 1, constant(octaveOf(300)));
    h.input("strike", 1, pulseAt(0));
    h.modulate("radius", 2, [](int c, std::int64_t) { return c * 1.0; }, 48);
    h.run(24000);
    const auto& center = h.output("skin");
    const auto& side = h.output("skin", 1);
    CHECK(amplitudeAt(center, 300, 48000) > 0.26);
    CHECK(amplitudeAt(center, 300 * 1.59334, 48000) < 1e-6);
    CHECK(amplitudeAt(center, 300 * 2.29542, 48000) > 0.015);
    CHECK(amplitudeAt(side, 300 * 1.59334, 48000) > 0.075);
    CHECK(amplitudeAt(side, 300 * 2.13555, 48000) > 0.025);
    CHECK(peak(h.output("under")) == 0.0);
    CHECK(peak(h.output("rattle")) == 0.0);
}

TEST_CASE("Twin Heads splits equal tunings into common and differential modes") {
    ModuleHarness h(stock("membrane"));
    h.set("lower", 0);
    h.set("air", 100);
    h.set("radius", 0);
    h.set("flex", 0);
    h.set("decay", 2400);
    h.input("pitch", 1, constant(octaveOf(400)));
    h.input("strike", 1, pulseAt(0));
    h.run(12000);
    auto sum = h.output("skin");
    auto difference = sum;
    for (std::size_t i = 0; i < sum.size(); ++i) {
        sum[i] += h.output("under")[i];
        difference[i] -= h.output("under")[i];
    }
    CHECK(amplitudeAt(sum, 200, 48000) > 0.3);
    CHECK(amplitudeAt(sum, 240, 48000) < 0.001);
    CHECK(amplitudeAt(difference, 240, 48000) > 0.3);
    CHECK(amplitudeAt(difference, 200, 48000) < 0.001);
    CHECK(rms(h.output("rattle")) > 0.07);
}

TEST_CASE("Twin Heads responds to external sound, stores finite energy and damps both skins") {
    ModuleHarness h(stock("membrane"), 8000);
    h.set("decay", 4000);
    h.input("in", 1, [](int, std::int64_t n) { return n < 1200 ? sine(n, 900, 2) : 0.0; });
    h.input("damp", 1, [](int, std::int64_t n) { return n >= 3000 ? 1.0 : 0.0; });
    h.run(4000);
    CHECK(peak(h.output("energy")) <= 1.0);
    CHECK(peak(h.output("energy")) > 0.2);
    for (auto key : {"skin", "under", "rattle"}) {
        CHECK(rms(slice(h.output(key), 1200, 1800)) > 0.02);
        CHECK(peak(slice(h.output(key), 3500)) < 1e-8);
    }
}

TEST_CASE(
    "Twin Heads keeps a ringing upper head independent while the free lower head crosses it") {
    ModuleHarness h(stock("membrane"));
    h.set("air", 0);
    h.set("lower", 0);
    h.set("flex", 0);
    h.set("decay", 2400);
    h.input("strike", 1, pulseAt(0));
    h.modulate("lower", 2, [](int c, std::int64_t n) { return c == 0 ? 1.0 : sine(n, 3.0); }, 7);
    h.run(24000);
    CHECK(rms(h.output("skin", 1)) > 0.1);
    CHECK(peak(h.output("under", 1)) == 0.0);
    double error = 0.0;
    for (std::size_t i = 0; i < h.output("skin").size(); ++i)
        error = std::max(error, std::abs(h.output("skin")[i] - h.output("skin", 1)[i]));
    CHECK(error < 1e-10);
}
