// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

namespace {
void oneCut(ModuleHarness& h) {
    h.set("gap", 0);
    h.set("spray", 0);
    h.set("drift", 0);
    h.set("width", 0);
    h.set("reverse", 0);
    h.set("size", 8);
    h.input("in", 1, [](int, std::int64_t n) { return static_cast<double>(n) / 1024; });
    h.input("trigger", 1, pulseAt(384));
}
}  // namespace

TEST_CASE("Grain Field launches the same complete cut in either direction even across a freeze") {
    for (bool backwards : {false, true}) {
        ModuleHarness h(stock("grain"), 8000);
        oneCut(h);
        h.set("reverse", backwards ? 100 : 0);
        h.input("hold", 1, [](int, std::int64_t n) { return n >= 402 && n < 425 ? 1.0 : 0.0; });
        h.run(500);
        CHECK(rises(h.output("hit")) == std::vector<std::int64_t>{384});
        CHECK(h.output("hit")[391] == 1);
        CHECK(h.output("hit")[392] == 0);
        CHECK(h.output("out_l") == h.output("out_r"));
        CHECK(peak(slice(h.output("out_l"), 0, 385)) == 0);
        for (int j : {4, 21, 31, 48, 61}) {
            const double w = 0.5 - 0.5 * std::cos(2 * kPi * j / 63.0);
            const int read = backwards ? 382 - j : 319 + j;
            CHECK(h.output("cover")[384 + j] == doctest::Approx(w));
            CHECK(h.output("out_l")[384 + j] ==
                  doctest::Approx(read * w / (1024 * std::sqrt(2.0))));
        }
        CHECK(peak(slice(h.output("out_l"), 448)) == 0);
    }
}

TEST_CASE("Grain Field plays a pitched chord from one trigger without a gain jump") {
    ModuleHarness h(stock("grain"), 8000);
    oneCut(h);
    h.input("pitch", 2, [](int c, std::int64_t) { return c; });
    h.run(450);
    CHECK(h.channels("out_l") == 1);
    CHECK(h.output("cover")[415] == 1);
    // Grain one reads frame 350. The octave head starts 126 frames
    // behind frame 382, then advances by two frames per sample.
    CHECK(h.output("out_l")[415] == doctest::Approx((350 + 318) / (2048 * std::sqrt(2.0))));
}

TEST_CASE("Grain Field is repeatable by seed and resumes the last frozen texture") {
    ModuleHarness a(stock("grain"), 8000, 23), b(stock("grain"), 8000, 23),
        c(stock("grain"), 8000, 42);
    for (auto* h : {&a, &b, &c}) {
        h->input("in", 1, [h, &b](int, std::int64_t n) {
            if (n < 4000) return sine(n, 700);
            return h == &b ? 0.5 : 0.0;
        });
        h->input("hold", 1, [](int, std::int64_t n) { return n >= 4000 ? 1.0 : 0.0; });
        h->run(12500);
    }
    CHECK(rms(slice(a.output("out_l"), 10000)) > 0.1);
    CHECK(a.output("out_l") == b.output("out_l"));
    CHECK(a.output("out_l") != c.output("out_l"));
}
