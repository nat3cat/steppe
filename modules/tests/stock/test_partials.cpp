// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"
#include "supple/rack/module_type.h"

using namespace supple::rack::test;

TEST_CASE("Partials separates odd and even harmonics and recombines them without loss") {
    ModuleHarness h(stock("partials"));
    h.input("pitch", 1, constant(octaveOf(300)));
    h.run(12000);
    const auto& out = h.output("out");
    const auto& odd = h.output("odd");
    const auto& even = h.output("even");
    double error = 0.0;
    for (std::size_t n = 0; n < out.size(); ++n)
        error = std::max(error, std::abs(out[n] - (odd[n] + even[n])));
    CHECK(error == 0.0);
    const double first = amplitudeAt(odd, 300, 48000);
    const double second = amplitudeAt(even, 600, 48000);
    CHECK(first > 0.25);
    CHECK(second / first ==
          doctest::Approx(std::pow(10.0, -6.0 / 20.0) * 256.0 / 257.0).epsilon(0.0001));
    CHECK(amplitudeAt(even, 300, 48000) < 1e-7);
    CHECK(amplitudeAt(odd, 600, 48000) < 1e-7);
}

TEST_CASE("Partials follows audio phase and can invert one harmonic per voice") {
    ModuleHarness h(stock("partials"));
    for (int j = 1; j <= 16; ++j) h.set("bar_" + std::to_string(j), 0);
    h.set("tilt", 0);
    h.set("center", 5);
    h.set("turn", 90);
    h.modulate("bar_5", 2, [](int c, std::int64_t) { return c == 0 ? -1.0 : 1.0; }, 85);
    h.input("phase", 1, [](int, std::int64_t n) { return static_cast<double>(n % 200) / 200.0; });
    h.run(4000);
    CHECK(h.output("out", 0)[0] == doctest::Approx(-0.85));
    CHECK(h.output("out", 1)[0] == doctest::Approx(0.85));
    CHECK(amplitudeAt(h.output("odd"), 1200, 48000) == doctest::Approx(0.85));
    CHECK(peak(h.output("even")) == 0.0);
}

TEST_CASE("Partials sweeps a narrow passband and retires harmonics before Nyquist") {
    ModuleHarness h(stock("partials"));
    h.set("tilt", 0);
    h.set("center", 8);
    h.set("width", 0.25);
    h.input("pitch", 2, [](int c, std::int64_t) { return octaveOf(c == 0 ? 500 : 3500); });
    h.run(9600);
    CHECK(amplitudeAt(h.output("out"), 4000, 48000) > 0.7);
    CHECK(amplitudeAt(h.output("out"), 3500, 48000) < 0.05);
    CHECK(amplitudeAt(h.output("out", 1), 20000, 48000) < 1e-7);
    CHECK(amplitudeAt(h.output("out", 1), 17500, 48000) > 0.003);
}

TEST_CASE("Partials presents all sixteen harmonic controls in order") {
    using Kind = supple::rack::PanelItem::Kind;
    const auto face = supple::rack::layoutOf(stock("partials"));
    REQUIRE(face.custom);
    int bars = 0;
    double last = 0.0;
    for (const auto& item : face.items) {
        if (item.kind != Kind::Slider) continue;
        CHECK(item.index == bars);
        CHECK(item.x >= last);
        last = item.x + item.w;
        CHECK(last <= face.width);
        ++bars;
    }
    CHECK(bars == 16);
}

TEST_CASE("Partials accounts for audio-rate Turn in the pitch of each partial") {
    ModuleHarness h(stock("partials"));
    for (int j = 1; j <= 16; ++j) h.set("bar_" + std::to_string(j), j == 8 ? 100 : 0);
    h.set("tilt", 0);
    h.set("center", 8);
    h.input("pitch", 1, constant(octaveOf(2400)));
    h.modulate(
        "turn", 2,
        [](int c, std::int64_t n) {
            const double ramp = 2.0 * static_cast<double>(n % 8) / 8 - 1.0;
            return c == 0 ? ramp : -ramp;
        },
        180);
    h.run(4800);
    CHECK(peak(slice(h.output("out"), 8)) < 1e-12);
    CHECK(gainAt(h.output("out", 1), 13200, 48000, 8) > 0.99);
}
