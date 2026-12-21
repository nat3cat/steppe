// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("flock: a positive pull can lock a pair or form a ring of eight") {
    for (int count : {2, 8}) {
        ModuleHarness unison(stock("flock"), 8000), wave(stock("flock"), 8000);
        wave.set("space", 100);
        for (auto* h : {&unison, &wave}) {
            h->set("rate", 2);
            h->set("drift", 0);
            h->set("pull", 100);
            h->set("voices", count);
            h->run(12000);
            CHECK(h->channels("out") == count);
            CHECK(h->channels("mean") == 1);
            CHECK(h->channels("unity") == 1);
            CHECK(h->output("unity")[0] < 0.8);
        }
        CHECK(unison.output("unity").back() > 0.999999);
        CHECK(wave.output("unity").back() < 1e-6);
        CHECK(std::abs(wave.output("mean").back()) < 1e-6);
        const double first = wave.output("phase", 0).back();
        for (int c = 0; c < count; ++c) {
            const double spacing = wave.output("phase", c).back() - first;
            CHECK(std::abs(std::remainder(spacing - c * 1.0 / count, 1.0)) < 1e-6);
        }
    }
}

TEST_CASE("flock: no coupling leaves independent octave-spaced rates and a true mono mean") {
    ModuleHarness h(stock("flock"), 8000);
    h.set("voices", 3);
    h.set("rate", 2);
    h.set("drift", 100);
    h.set("pull", 0);
    h.run(1601);
    for (int c = 0; c < 3; ++c) {
        const auto& phase = h.output("phase", c);
        const double difference = phase.back() - phase.front() - std::exp2(c) * 0.2;
        CHECK(std::abs(std::remainder(difference, 1.0)) < 1e-9);
    }
    const double sum = h.output("out")[142] + h.output("out", 1)[142] + h.output("out", 2)[142];
    CHECK(h.output("mean")[142] == doctest::Approx(sum / 3.0));
}

TEST_CASE("flock: a mono conductor gathers poly channels and a group reset scatters them again") {
    ModuleHarness h(stock("flock"), 8000);
    h.set("voices", 2);
    h.set("rate", 2);
    h.set("drift", 0);
    h.set("pull", 0);
    h.set("follow", 100);
    h.input("guide", 1, [](int, std::int64_t n) { return std::fmod(0.25 + n / 4000.0, 1.0); });
    h.input("reset", 5,
            [](int c, std::int64_t n) { return n == (c == 0 ? 8000 : 7800) ? 1.0 : 0.0; });
    h.run(8010);
    CHECK(h.channels("phase") == 5);
    for (int c = 0; c < 5; ++c) {
        CHECK(h.output("phase", c)[7900] == doctest::Approx(0.225));
        CHECK(h.output("phase", c)[8000] == h.output("phase", c)[0]);
    }
}
