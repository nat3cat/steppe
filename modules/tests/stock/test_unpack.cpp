// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <string>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("unpack: the rack's mono broadcast never invents voices") {
    ModuleHarness h(stock("unpack"));
    h.input("in", 1, constant(0.7));
    h.run(1);
    CHECK(h.output("out_1")[0] == 0.7);
    CHECK(h.output("out_2")[0] == 0);
    CHECK(h.output("more")[0] == 0);
    CHECK(h.output("width")[0] == 1.0 / 16.0);
}
TEST_CASE("unpack: all sixteen signals round trip through two banks") {
    ModuleHarness one(stock("unpack")), two(stock("unpack"));
    one.input("in", 16, [](int c, std::int64_t n) { return c + n / 100.0; });
    one.run(100);
    CHECK(one.channels("more") == 8);
    two.input("in", 8, [&](int c, std::int64_t n) {
        return one.output("more", c)[static_cast<std::size_t>(n)];
    });
    two.run(100);
    for (int c = 0; c < 8; ++c) {
        const auto key = "out_" + std::to_string(c + 1);
        CHECK(one.output(key).back() == doctest::Approx(c + 0.99));
        CHECK(two.output(key).back() == doctest::Approx(c + 8.99));
    }
}
