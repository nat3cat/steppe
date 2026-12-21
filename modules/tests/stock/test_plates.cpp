// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Resonant Plate has the expected rectangular modes and nodal strike points") {
    for (const int stiffness : {0, 100}) {
        CAPTURE(stiffness);
        ModuleHarness h(stock("plates"));
        h.set("aspect", 1);
        h.set("stiff", stiffness);
        h.set("loss", 0);
        h.set("decay", 4000);
        h.set("x", 50);
        h.set("y", 50);
        h.input("strike", 1, pulseAt(0));
        h.input("pitch", 1, constant(octaveOf(200)));
        h.modulate("x", 2, [](int c, std::int64_t) { return -1.0 * c; }, 25);
        h.run(24000);
        const double second = 200 * (stiffness ? 2.5 : std::sqrt(2.5));
        CHECK(amplitudeAt(h.output("out"), second, 48000) < 1e-5);
        CHECK(amplitudeAt(h.output("out", 1), second, 48000) > 0.035);
        CHECK(amplitudeAt(h.output("out"), 200, 48000) > 0.09);
        CHECK(h.output("far") != h.output("out"));
        CHECK(frequency(h.output("root"), 48000) == doctest::Approx(200).epsilon(0.00001));
    }
}

TEST_CASE("Resonant Plate preserves tuning and decay time across the supported rate range") {
    for (const int rate : {8000, 48000, 384000}) {
        CAPTURE(rate);
        ModuleHarness h(stock("plates"), rate);
        h.set("decay", 100);
        h.set("tune", 12);
        h.input("strike", 1, pulseAt(5));
        h.input("pitch", 1, constant(octaveOf(125)));
        h.run(rate / 8);
        const auto& y = h.output("root");
        CHECK(peak(slice(y, 0, 5)) == 0.0);
        CHECK(frequency(slice(y, 5), rate) == doctest::Approx(250.0).epsilon(0.0001));
        const double early = rms(slice(y, 5, 5 + rate / 50));
        const double late = rms(slice(y, 5 + rate / 10, 5 + rate / 10 + rate / 50));
        CHECK(late / early == doctest::Approx(0.001).epsilon(0.0001));
    }
}

TEST_CASE("Resonant Plate rings on incoming audio alone and can be stopped by touch") {
    ModuleHarness h(stock("plates"));
    h.input("pitch", 1, constant(octaveOf(350)));
    h.input("in", 2, [](int c, std::int64_t n) {
        return n < 9600 ? sine(n, c == 0 ? 350 : 230, 0.1) : 0.0;
    });
    h.input("damp", 1, [](int, std::int64_t n) { return n >= 14400 ? 1.0 : 0.0; });
    h.run(18000);
    CHECK(peak(slice(h.output("root"), 9600, 12000)) > 0.8);
    CHECK(peak(slice(h.output("root", 1), 9600, 12000)) < 0.05);
    CHECK(rms(slice(h.output("out"), 9600, 12000)) > 0.03);
    CHECK(peak(slice(h.output("out"), 17000)) < 1e-5);
}

TEST_CASE("Resonant Plate bounds stored energy with sustained overdrive") {
    ModuleHarness h(stock("plates"), 8000);
    h.set("decay", 12000);
    h.set("drive", 30);
    h.set("loss", 0);
    h.input("in", 1, [](int, std::int64_t n) { return sine(n, 6 * kC4, 10); });
    h.input("strike", 1, clockOf(120));
    h.run(16000);
    for (std::string_view key : {"out", "far", "root"}) {
        CHECK(peak(h.output(key)) <= 1.0);
        CHECK(rms(h.output(key)) > 0.005);
    }
}
