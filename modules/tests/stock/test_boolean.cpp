// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("boolean: all eight states reach independent entries of the editable truth table") {
    ModuleHarness h(stock("boolean"));
    for (int k = 0; k < 3; ++k) {
        const char* key = k == 0 ? "a" : k == 1 ? "b" : "c";
        h.input(key, 8, [k](int c, std::int64_t) { return (c >> k) & 1; });
    }
    h.run(1);
    h.set("rule", 202);
    h.run(1);
    for (int c = 0; c < 8; ++c) {
        CHECK(h.output("result", c)[0] == (c == 3 || c >= 5 ? 1.0 : 0.0));
        CHECK(h.output("result", c)[1] == ((c & 4) != 0 ? ((c >> 1) & 1) : (c & 1)));
        CHECK(h.output("both", c)[0] == (c == 7 ? 1.0 : 0.0));
        CHECK(h.output("either", c)[0] == (c == 0 ? 0.0 : 1.0));
    }
}
TEST_CASE("boolean: a missing C does not defeat two-input AND and gate hysteresis") {
    ModuleHarness h(stock("boolean"));
    h.input("a", 1, constant(1));
    h.input("b", 1, [](int, std::int64_t n) { return n < 50 ? 1.0 : n < 100 ? 0.35 : 0.0; });
    h.run(200);
    CHECK(h.output("both")[99] == 1);
    CHECK(h.output("parity")[99] == 0);
    CHECK(h.output("parity")[100] == 1);
    CHECK(h.output("inverse").back() == 0);
    CHECK(rises(h.output("change")) == std::vector<std::int64_t>{0, 100});
}
