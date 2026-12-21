// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Friction Bow sustains independent strings at pitch and exposes a moving contact") {
    for (const int rate : {8000, 48000, 384000}) {
        CAPTURE(rate);
        ModuleHarness h(stock("bow"), rate);
        h.set("grain", 0);
        h.input("gate", 1, constant(1));
        h.input("pitch", 2, [](int c, std::int64_t) { return octaveOf(220.0) + c; });
        h.run(rate / 2);
        for (int c = 0; c < 2; ++c) {
            CAPTURE(c);
            const auto held = slice(h.output("out", c), rate / 4);
            const double target = c == 0 ? 220.0 : 440.0;
            const double cents = 1200 * std::log2(frequency(held, rate) / target);
            CHECK(std::abs(cents) < 2.0);
            CHECK(amplitudeAt(held, target, rate) > 0.2);
            CHECK(amplitudeAt(held, target * 2, rate) > 0.025);
            CHECK(rms(slice(h.output("force", c), rate / 4)) > 0.01);
            CHECK(peak(held) < 1.0);
        }
    }
}

TEST_CASE("Friction Bow reverses the stroke and damps away when lifted") {
    ModuleHarness h(stock("bow"));
    h.set("grain", 0);
    h.input("motion", 2, [](int c, std::int64_t) { return c == 0 ? 1.0 : -1.0; });
    h.input("gate", 1, [](int, std::int64_t n) { return n >= 480 && n < 24000 ? 1.0 : 0.0; });
    h.run(52000);
    CHECK(peak(slice(h.output("out"), 0, 480)) == 0.0);
    CHECK(rms(slice(h.output("out"), 12000, 24000)) > 0.1);
    CHECK(peak(slice(h.output("out"), 48000)) < 0.001);
    for (const auto* key : {"out", "force", "slip"}) {
        const auto& forward = h.output(key);
        const auto& reverse = h.output(key, 1);
        double error = 0.0;
        for (std::size_t i = 0; i < forward.size(); ++i)
            error = std::max(error, std::abs(forward[i] + reverse[i]));
        CHECK(error < 1e-12);
    }
}

TEST_CASE("Friction Bow can be played by pressure alone or by vibrating the open string") {
    ModuleHarness bow(stock("bow"));
    bow.input("press", 2, [](int c, std::int64_t) { return c == 0 ? 1.0 : 0.0; });
    bow.run(24000);
    CHECK(rms(slice(bow.output("out"), 12000)) > 0.1);
    CHECK(peak(bow.output("out", 1)) == 0.0);

    ModuleHarness h(stock("bow"));
    h.set("point", 50);
    h.input("pitch", 1, constant(octaveOf(300.0)));
    h.input("in", 2, [](int c, std::int64_t n) {
        return n < 4800 ? sine(n, c == 0 ? 300 : 600, 0.05) : 0.0;
    });
    h.run(12000);
    const double fundamental = rms(slice(h.output("out"), 4800, 9600));
    const double node = rms(slice(h.output("out", 1), 4800, 9600));
    CHECK(fundamental > 0.05);
    CHECK(fundamental > node * 20.0);
    CHECK(peak(h.output("force")) == 0.0);
}

TEST_CASE("Friction Bow factory strokes sound from a held gate without external excitation") {
    const auto& code = stock("bow");
    for (const auto& patch : code.factoryPatches()) {
        CAPTURE(patch.name);
        ModuleHarness h(code);
        for (const auto& [id, value] : patch.values)
            for (const auto& p : code.params())
                if (p.id == id) h.set(p.key, value);
        h.input("gate", 1, constant(1.0));
        h.run(24000);
        CHECK(peak(h.output("out")) < 1.122);
        CHECK(rms(slice(h.output("out"), 12000)) > 0.06);
    }
}
