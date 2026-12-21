// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <algorithm>
#include <array>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

namespace {
constexpr int beat = 128;
constexpr int phrase = beat * 6;
constexpr std::array<double, 6> line{0.0, 2.0, 0.0, 4.0, 0.0, 7.0};
void learn(ModuleHarness& h) {
    h.input("in", 1, [](int, std::int64_t n) { return line[n / beat % 6] / 12; });
    h.input("write", 1, clockOf(beat));
    h.input("touch", 1, [](int, std::int64_t n) { return (n / beat % 6 + 1) / 6.0; });
    h.run(phrase);
    h.input("freeze", 1, constant(1));
    h.input("clock", 1, clockOf(beat));
}
}  // namespace

TEST_CASE("After You matches the longest learned suffix before considering shorter ones") {
    ModuleHarness h(stock("afteryou"));
    learn(h);
    h.set("order", 3);
    h.set("shift", -12);
    h.input("pick", 1, constant(0));
    h.run(2 * phrase);
    // The first C has three successors. Once D,C is known, it has to lead
    // to E even though Pick always asks for the earliest legal note.
    for (int i = 0; i < 12; ++i) {
        const int at = phrase + i * beat;
        CHECK(h.output("pitch")[at] == doctest::Approx(line[i % 6] / 12 - 1));
        CHECK(h.output("match")[at] == doctest::Approx(std::min(3, i) / 3.0));
        CHECK(h.output("place")[at] == doctest::Approx((i % 6) / 5.0));
        CHECK(h.output("velocity")[at] == doctest::Approx((i % 6 + 1) / 6.0));
        CHECK(h.output("gate")[at] == 1);
        CHECK(h.output("gate")[at + 100] == 0);
        CHECK(h.output("fork")[at] == (i < 2 ? 1 : 0));
    }
    // The shortened memory contains no B to follow, so any note is legal.
    h.set("window", 2);
    h.input("prompt", 1, constant(11.0 / 12));
    h.run(beat);
    CHECK(h.output("match").back() == 0);
    CHECK(h.output("pitch").back() == -1);
}

TEST_CASE("After You gives each occurrence a vote and retains the exact performance") {
    ModuleHarness h(stock("afteryou"));
    h.input("write", 1, clockOf(beat));
    h.input("in", 2, [](int c, std::int64_t n) {
        constexpr std::array<double, 6> melody{0, 207, 10, 502, -12, 502};
        return c + melody[n / beat % 6] / 1200;
    });
    h.input("touch", 1, [](int, std::int64_t n) { return n == 3 * beat ? 0.0 : 0.5; });
    h.run(phrase);
    h.disconnect("write");
    h.input("clock", 1, clockOf(beat));
    h.input("prompt", 2, [](int c, std::int64_t) { return static_cast<double>(c); });
    h.input("pick", 1, [](int, std::int64_t n) { return (n / beat % 3) * 0.5; });
    h.run(beat * 3);
    for (int c = 0; c < 2; ++c) {
        for (int i = 0; i < 3; ++i) {
            const int at = phrase + beat * i;
            CHECK(h.output("pitch", c)[at] == doctest::Approx(c + (i == 0 ? 207.0 : 502.0) / 1200));
            CHECK(h.output("gate", c)[at] == (i == 1 ? 0 : 1));
            CHECK(h.output("fork", c)[at] == 1);
            CHECK(h.output("match", c)[at] == doctest::Approx(1.0 / 3));
        }
    }
    h.set("tolerance", 0);
    h.run(beat);
    CHECK(h.output("pitch").back() == doctest::Approx(207.0 / 1200));
    CHECK(h.output("fork")[phrase + 3 * beat] == 0);
}

TEST_CASE("After You rewinds the random stream, keeps 32 notes and clears before new input") {
    ModuleHarness h(stock("afteryou"));
    h.set("window", 32);
    h.set("freedom", 100);
    h.input("in", 1, [](int, std::int64_t n) { return (n / beat) / 40.0; });
    h.input("write", 1, clockOf(beat));
    h.run(40 * beat);
    h.input("freeze", 1, constant(1));
    h.input("clock", 1, clockOf(beat));
    h.input("reset", 1, clockOf(8 * beat));
    h.run(16 * beat);
    const auto& y = h.output("pitch");
    for (int i = 40 * beat; i < 48 * beat; ++i) {
        CHECK(y[i] >= 8.0 / 40);
        CHECK(y[i] < 1);
        CHECK(y[i] == y[i + 8 * beat]);
        CHECK(h.output("match")[i] == 0);
    }
    h.input("pick", 1, constant(0));
    h.run(beat);
    CHECK(y.back() == doctest::Approx(8.0 / 40));
    h.input("clear", 1, clockOf(beat));
    h.run(beat);
    CHECK(h.output("velocity").back() == 0);
    h.disconnect("freeze");
    h.run(beat);
    CHECK(y.back() == doctest::Approx(58.0 / 40));
    CHECK(h.output("gate")[58 * beat] == 1);
}

TEST_CASE("After You needs material before the song can play a reply") {
    ModuleHarness h(stock("afteryou"));
    song(h, 120);
    h.input("write", 1, pulseAt(250));
    h.run(37);
    h.run(24963);
    CHECK(rises(h.output("gate")) == std::vector<std::int64_t>{12000, 24000});
}
