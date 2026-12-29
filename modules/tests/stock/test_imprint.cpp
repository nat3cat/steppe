// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <cstdint>

#include "stock_test.h"

namespace {
double programme(std::int64_t n) {
    return 0.3 * std::sin(0.083 * n) + 0.2 * std::cos(0.137 * n) + (n % 127 == 0 ? 0.37 : 0.0);
}
}  // namespace

TEST_CASE("Imprint matches linear convolution through all partitions in both directions") {
    for (int rate : {8000, 22050, 44100, 48000, 96000, 192000, 384000}) {
        CAPTURE(rate);
        const int hop = rate == 8000 ? 32 : rate == 22050 ? 64 : rate <= 48000 ? 128 : rate / 375;
        const int size = static_cast<int>(std::round(rate * 0.0397));
        std::vector<double> kernel(size);
        for (int i = 0; i < size; ++i) kernel[i] = std::sin(0.013 * i) / size;
        // Strong edges and widely spaced reflections reveal wrapped or lost samples.
        kernel[0] = 0.62;
        kernel[hop - 1] = -0.18;
        kernel[hop] = 0.33;
        kernel[size - 1] = -0.27;
        for (int reverse : {0, 1}) {
            CAPTURE(reverse);
            ModuleHarness h(stock("imprint"), rate);
            CHECK(h.outputLatency("out") == hop);
            CHECK(h.outputLatency("dry") == hop);
            CHECK(h.outputLatency("busy") == 0);
            CHECK(h.outputLatency("ready") == 0);
            h.set("length", 39.7);
            h.set("reverse", reverse);
            h.set("scale", 2);
            h.set("taper", 0);
            h.input("ir", 1, [&](int, std::int64_t n) {
                return n >= 17 && n < 17 + size ? kernel[n - 17] : 0.0;
            });
            h.input("in", 2, [](int channel, std::int64_t n) {
                return channel == 0 ? 2.0 * programme(n) : 0.0;
            });
            h.runSplit(hop * 43, {1, 31, 27, 64, 141});
            CHECK(h.channels("out") == 1);
            CHECK(h.output("busy")[16] == 0.0);
            CHECK(h.output("busy")[17] == 1.0);
            const auto& audio = h.output("out");
            double worst = 0.0;
            for (int n = 20 * hop; n < 43 * hop; n += 1 + hop / 8) {
                double direct = 0;
                for (int i = 0; i < size; ++i)
                    direct += programme(n - hop - i) * kernel[reverse ? size - 1 - i : i];
                worst = std::max(worst, std::abs(audio[n] - direct));
                CHECK(h.output("dry")[n] == programme(n - hop));
            }
            CHECK(worst < 1e-10);
            CHECK(h.status().outOfRange.load() == 0);
            CHECK(h.status().budgetExceeded.load() == 0);
        }
    }
}

TEST_CASE("Imprint changes bodies with no gap and rejects a silent replacement") {
    ModuleHarness h(stock("imprint"));
    h.set("length", 1);
    h.set("scale", 2);
    h.set("taper", 0);
    h.input("in", 1, constant(1));
    h.input("grab", 1, [](int, std::int64_t n) {
        // A grab in the middle of the first fade must do nothing.
        return n == 0 || n == 288 || n == 1024 || n == 2048 ? 1.0 : 0.0;
    });
    h.input("ir", 1, [](int, std::int64_t n) {
        return n == 0 ? 0.5 : n == 288 ? 1.0 : n == 1024 ? -0.75 : 0.0;
    });
    h.runSplit(3072, {33, 1, 99});
    const auto& y = h.output("out");
    const auto& ready = h.output("ready");
    const auto& busy = h.output("busy");
    CHECK(y[127] == 0.0);
    CHECK(y[128] == 1.0);
    CHECK(y[255] == 1.0);
    CHECK(y[383] == doctest::Approx(0.5));
    CHECK(y[1023] == doctest::Approx(0.5));
    CHECK(y[1279] == doctest::Approx(0.5));
    CHECK(y[1407] == doctest::Approx(-0.75));
    CHECK(y.back() == doctest::Approx(-0.75));
    for (int start : {0, 1024}) {
        CHECK(busy[start] == 1.0);
        CHECK(busy[start + 383] == 1.0);
        CHECK(busy[start + 384] == 0.0);
        CHECK(ready[start + 383] == 0.0);
        CHECK(ready[start + 384] == 1.0);
        CHECK(ready[start + 432] == 0.0);
        for (int i = 256; i < 384; ++i) CHECK(std::abs(y[start + i] - y[start + i - 1]) < 0.01);
    }
    CHECK(std::count(ready.begin(), ready.end(), 1.0) == 96);
}

TEST_CASE("Imprint can follow fresh attacks and bound coherent gain") {
    for (int follow : {0, 1})
        for (int scale : {0, 1, 2}) {
            CAPTURE(follow);
            CAPTURE(scale);
            ModuleHarness h(stock("imprint"));
            h.set("length", 1);
            h.set("taper", 50);
            h.set("scale", scale);
            h.set("follow", follow);
            h.input("in", 1, constant(0.25));
            h.input("ir", 1, [](int, std::int64_t n) {
                // The very last tap should have no effect after tapering.
                return n < 20 || n == 47 ? 1.0 : n == 1024 ? -0.8 : 0.0;
            });
            h.run(2048);
            const auto& y = h.output("out");
            const double first = scale == 0 ? 0.25 : 1.0;
            CHECK(y[512] == doctest::Approx(first));
            CHECK(y[1024] == doctest::Approx(first));
            const double second = scale == 2 ? -0.2 : -0.25;
            CHECK(y.back() == doctest::Approx(follow ? second : first));
        }
}

TEST_CASE("Imprint scales the first crossfade from unity dry and tapers before reversal") {
    ModuleHarness h(stock("imprint"));
    h.set("length", 1);
    h.set("scale", 2);
    h.set("taper", 50);
    h.set("reverse", 1);
    h.set("trim", -12);
    h.input("in", 1, [](int, std::int64_t n) { return n < 7000 || n == 8000 ? 1.0 : 0.0; });
    h.input("ir", 1, [](int, std::int64_t n) { return n == 4096 || n == 4143 ? 0.5 : 0.0; });
    h.run(8192);
    const auto& y = h.output("out");
    // Trim is part of the fade destination. Engaging it ahead of the fade
    // would step down by 12 dB between the last two samples below.
    CHECK(y[4351] == 1.0);
    CHECK(y[4352] > 0.99);
    CHECK(std::abs(y[8128]) < 1e-12);
    CHECK(y[8128 + 47] == doctest::Approx(0.5 * std::pow(10.0, -12.0 / 20)).epsilon(1e-5));
}
