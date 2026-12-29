// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include "stock_test.h"

namespace {
double interval(std::int64_t n) { return sine(n, 468.75, 0.5) + sine(n, 937.5, 0.25); }
}  // namespace

TEST_CASE("Spectral Cut separates a key's frequencies and holds a transposable stencil") {
    ModuleHarness h(stock("spectral"));
    h.input("in", 1, [](int, std::int64_t n) { return interval(n); });
    h.input("key", 1, [](int, std::int64_t n) { return n < 10000 ? sine(n, 468.75) : 0.0; });
    h.input("hold", 1, [](int, std::int64_t n) { return n >= 8800 && n < 24000 ? 1.0 : 0.0; });
    h.set("release", 0);
    h.set("bleed", 0);
    h.run(14000);
    CHECK(gainAt(h.output("out"), 468.75, 48000, 4000) > 0.499);
    CHECK(gainAt(h.output("out"), 937.5, 48000, 4000) < 0.001);
    CHECK(gainAt(h.output("rest"), 937.5, 48000, 4000) > 0.249);
    CHECK(h.output("share").back() == doctest::Approx(0.8).epsilon(1e-5));
    h.set("shift", 12);
    h.run(10000);
    CHECK(gainAt(h.output("out"), 937.5, 48000, 20000) > 0.245);
    CHECK(gainAt(h.output("out"), 468.75, 48000, 20000) < 0.001);
    CHECK(h.output("share").back() == doctest::Approx(0.2).epsilon(1e-5));
    h.run(2400);
    CHECK(peak(slice(h.output("out"), 25200)) < 1e-12);
}

TEST_CASE("Spectral Cut's halves reconstruct the input after one window less one sample") {
    for (double sr : {8000.0, 22050.0, 44100.0, 96000.0, 192000.0, 384000.0}) {
        ModuleHarness h(stock("spectral"), sr);
        const int lag = sr <= 12000   ? 255
                        : sr <= 24000 ? 511
                        : sr <= 48000 ? 1023
                        : sr <= 96000 ? 2047
                                      : 4095;
        CHECK(h.outputLatency("out") == lag);
        CHECK(h.outputLatency("rest") == lag);
        CHECK(h.outputLatency("share") == 0);
        h.input("in", 2, [](int c, std::int64_t n) { return c == 0 ? interval(n) : 0.0; });
        h.modulate("threshold", 1, [](int, std::int64_t n) { return sine(n, 61); }, 40);
        h.runSplit(10000, {1, 511, 63, 33, 41});
        const auto& a = h.output("out");
        const auto& b = h.output("rest");
        double error = 0.0;
        for (int j = 0; j < 10000; ++j) {
            double input = j < lag ? 0.0 : interval(j - lag) * 0.5;
            error = std::max(error, std::abs(a[j] + b[j] - input));
        }
        CHECK(error < 1e-15);
        CHECK(h.channels("out") == 1);
        CHECK(h.status().outOfRange.load() == 0);
    }
}
