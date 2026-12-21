// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("downsample: reject an image above Nyquist and retain the neighbouring voice") {
    ModuleHarness h(stock("downsample"));
    h.set("oversample", 1);
    h.input("bus", 8, [](int c, std::int64_t n) {
        return sine(n * 4 + c % 4, (c < 4 ? 31000.0 : 7000.0) / 4.0);
    });
    h.run(2048);
    CHECK(h.channels("out") == 2);
    CHECK(peak(h.output("fault")) == 0);
    CHECK(peak(slice(h.output("out"), 400)) < 0.0001);
    CHECK(amplitudeAt(slice(h.output("out", 1), 400), 7000, 48000) > 0.999);
}
TEST_CASE("downsample: malformed cable does not turn poly notes into a single loud voice") {
    ModuleHarness h(stock("downsample"));
    h.set("oversample", 1);
    h.input("bus", 3, constant(1));
    h.input("dry", 1, constant(0.5));
    h.set("mix", 75);
    h.run(256);
    CHECK(h.output("fault").back() == 1);
    CHECK(h.output("out").back() == 0.5);
    h.disconnect("dry");
    h.run(256);
    CHECK(h.output("fault").back() == 1);
    CHECK(h.output("out").back() == 0);
}
TEST_CASE("downsample: a direct Send to Return round trip matches Dry, also at 96 kHz") {
    for (double rate : {44100.0, 96000.0}) {
        ModuleHarness send(stock("upsample"), rate), ret(stock("downsample"), rate);
        send.set("oversample", 1);
        ret.set("oversample", 1);
        send.input("in", 3, [](int c, std::int64_t n) { return sine(n, 1000.0 * (c + 1), 0.3); });
        send.run(1024);
        ret.input("bus", 12, [&](int c, std::int64_t n) {
            return send.output("bus", c)[static_cast<std::size_t>(n)];
        });
        ret.runSplit(1024, {1, 7, 31, 19});
        REQUIRE(ret.channels("out") == 3);
        for (int c = 0; c < 3; ++c) CHECK(ret.output("out", c) == send.output("dry", c));
    }
}

TEST_CASE("downsample: native rate by default, no filtering or change in polyphony") {
    ModuleHarness h(stock("downsample"));
    h.input("bus", 16, [](int c, std::int64_t n) { return n == c ? -0.75 : 0.0; });
    h.run(64);
    CHECK(h.channels("out") == 16);
    for (int c = 0; c < 16; ++c) CHECK(h.output("out", c)[static_cast<std::size_t>(c)] == -0.75);
}

TEST_CASE("downsample: a paired Dry cable protects both switching orders, even with four voices") {
    for (int voices : {1, 2, 3, 4})
        for (int first : {0, 1}) {
            ModuleHarness h(stock("downsample"));
            h.input("dry", voices, [](int c, std::int64_t) { return 0.1 * (c + 1); });
            h.set("oversample", first);
            h.input("bus", first ? voices : 4 * voices, constant(1.0));
            h.run(64);
            CHECK(h.channels("out") == voices);
            CHECK(h.output("fault").back() == 1.0);
            for (int c = 0; c < voices; ++c) CHECK(h.output("out", c).back() == 0.1 * (c + 1));
            h.set("oversample", 1 - first);
            h.run(512);
            CHECK(h.channels("out") == voices);
            CHECK(h.output("fault").back() == 0.0);
            for (int c = 0; c < voices; ++c)
                CHECK(h.output("out", c).back() == doctest::Approx(1.0).epsilon(0.0001));
        }
}
