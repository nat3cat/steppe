// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include "stock_test.h"

TEST_CASE("Spectral Trail with one band is a pure hop-quantised delay at any sample rate") {
    for (int sr : {8000, 48000, 96000, 384000}) {
        const int window = sr == 8000 ? 256 : sr == 48000 ? 1024 : sr == 96000 ? 2048 : 4096;
        const int hop = window / 4;
        const int extra = hop * static_cast<int>(std::round(sr * 0.025 / hop));
        ModuleHarness h(stock("blur"), sr);
        CHECK(h.outputLatency("out") == window - 1);
        CHECK(h.outputLatency("dry") == window - 1);
        CHECK(h.outputLatency("age") == 0);
        h.set("bands", 1);
        h.set("feedback", 0);
        h.set("time", 25);
        h.set("mix", 100);
        h.input("in", 1, [](int, std::int64_t n) { return sine(n, 623, 0.73); });
        h.run(window + extra + 3500);
        auto& x = h.output("dry");
        auto& y = h.output("out");
        double error = 0.0;
        for (int j = 0; j < window + 3400; ++j)
            error = std::max(error, std::abs(y[j + extra] - x[j]));
        CHECK(error < 1e-6);
        CHECK(x[window] == sine(1, 623, 0.73));
        CHECK(h.output("age").back() == doctest::Approx(static_cast<double>(extra) / sr));
        CHECK(h.status().outOfRange.load() == 0);
    }
}

TEST_CASE("Spectral Trail makes the low note arrive before the high one, or the other way around") {
    for (int order : {0, 1}) {
        ModuleHarness h(stock("blur"));
        h.set("order", order);
        h.set("bands", 2);
        h.set("centre", 750);
        h.set("feedback", 0);
        h.set("time", 0);
        h.set("spread", 250);
        h.set("mix", 100);
        h.input("in", 1,
                [](int, std::int64_t n) { return sine(n, 375, 0.4) + sine(n, 1500, 0.4); });
        h.run(20000);
        auto early = slice(h.output("out"), 3000, 11000);
        CHECK(amplitudeAt(early, order == 0 ? 375.0 : 1500.0, 48000) > 0.399);
        CHECK(amplitudeAt(early, order == 0 ? 1500.0 : 375.0, 48000) < 0.0001);
        CHECK(gainAt(h.output("out"), 375, 48000, 15000) > 0.399);
        CHECK(gainAt(h.output("out"), 1500, 48000, 15000) > 0.399);
    }
}

TEST_CASE("Spectral Trail can sustain a completed loop while its input goes quiet") {
    ModuleHarness h(stock("blur"));
    h.set("bands", 1);
    h.set("feedback", 0);
    h.set("time", 128);
    h.set("mix", 100);
    h.input("in", 1, [](int, std::int64_t n) { return n < 9600 ? sine(n, 375, 0.5) : 0.0; });
    h.input("hold", 1, [](int, std::int64_t n) { return n >= 9400 && n < 34000 ? 1.0 : 0.0; });
    h.run(46200);
    CHECK(amplitudeAt(slice(h.output("out"), 23000, 33000), 375, 48000) > 0.49);
    CHECK(peak(slice(h.output("out"), 43000)) < 1e-12);
}
