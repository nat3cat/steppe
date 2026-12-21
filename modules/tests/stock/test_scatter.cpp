// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Scatter fans one signal equally to all four returns with alternating polarity") {
    ModuleHarness h(stock("scatter"));
    h.input("in_1", 1, constant(1));
    h.run(1);
    CHECK(h.output("out_1")[0] == doctest::Approx(0.5));
    CHECK(h.output("out_2")[0] == doctest::Approx(-0.5));
    CHECK(h.output("out_3")[0] == doctest::Approx(-0.5));
    CHECK(h.output("out_4")[0] == doctest::Approx(0.5));
}

TEST_CASE("Scatter is orthogonal at every sample while all three angles spin independently") {
    ModuleHarness h(stock("scatter"));
    for (int j = 0; j < 4; ++j)
        h.input("in_" + std::to_string(j + 1), 4,
                [j](int c, std::int64_t) { return j == c ? 1.0 : 0.0; });
    h.modulate("pair", 1, [](int, std::int64_t n) { return sine(n, 73); }, 120);
    h.modulate("across", 1, [](int, std::int64_t n) { return sine(n, 149); }, 120);
    h.modulate("twist", 1, [](int, std::int64_t n) { return sine(n, 1307); }, 180);
    h.run(256);
    for (int c = 0; c < 4; ++c) {
        for (int other = c; other < 4; ++other) {
            double error = 0;
            for (int n = 0; n < 256; ++n) {
                double dot = 0;
                for (int j = 0; j < 4; ++j) {
                    auto key = "out_" + std::to_string(j + 1);
                    dot += h.output(key, c)[n] * h.output(key, other)[n];
                }
                error = std::max(error, std::abs(dot - (c == other ? 1.0 : 0.0)));
            }
            CHECK(error < 1e-14);
        }
    }
}
