// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Key Ring rotates the selected pattern before transposing it") {
    ModuleHarness h(stock("keyring"));
    h.set("root", 2);
    h.set("mode", 1);
    h.run(1);
    REQUIRE(h.channels("scale") == 7);
    const int dorian[] = {2, 4, 5, 7, 9, 11, 12};
    for (int c = 0; c < 7; ++c) CHECK(h.output("scale", c)[0] * 12.0 == doctest::Approx(dorian[c]));
    h.set("key_f", 0);
    h.set("key_b", 0);
    h.set("mode", 6);
    h.run(1);
    REQUIRE(h.channels("scale") == 5);
    const int pent[] = {2, 4, 7, 9, 12};
    for (int c = 0; c < 5; ++c) CHECK(h.output("scale", c)[1] * 12.0 == doctest::Approx(pent[c]));
    for (const char* key : {"key_c", "key_d", "key_e", "key_g", "key_a"}) h.set(key, 0);
    h.run(1);
    CHECK(h.channels("scale") == 1);
    CHECK(h.output("scale")[2] * 12.0 == doctest::Approx(2.0));
}

TEST_CASE("Key Ring treats negative octaves and ties consistently across the root") {
    ModuleHarness h(stock("keyring"));
    h.input("in", 3, [](int c, std::int64_t n) {
        return (c == 0 ? -11.0 : c == 1 ? -0.25 : 11.0) / 12.0 + (n >= 96 ? 1.0 : 0.0);
    });
    h.modulate("aim", 3, [](int c, std::int64_t) { return c; }, 1);
    h.run(160);
    CHECK(h.output("pitch", 0)[0] * 12.0 == doctest::Approx(-10.0));
    CHECK(h.output("pitch", 1)[0] * 12.0 == doctest::Approx(-1.0));
    CHECK(h.output("pitch", 2)[0] * 12.0 == doctest::Approx(11.0));
    CHECK(rises(h.output("gate")) == std::vector<std::int64_t>{0, 96});
    CHECK(h.output("gate")[47] == 1.0);
    CHECK(h.output("gate")[48] == 0.0);
}

TEST_CASE("Key Ring holds the attack while a modulated scale keeps moving") {
    ModuleHarness h(stock("keyring"));
    h.input("strike", 1, clockOf(130));
    h.input("base", 1, [](int, std::int64_t n) { return n < 50 ? 0.0 : 0.02; });
    h.input("touch", 1, [](int, std::int64_t n) { return n < 20 ? 0.3 : 2.0; });
    h.modulate("mode", 1, [](int, std::int64_t n) { return n < 30 ? 0.0 : 1.0; }, 1.0);
    h.runSplit(140, {3, 5, 7});
    CHECK(h.output("scale", 2)[31] * 12.0 == doctest::Approx(3.0));
    CHECK(h.output("pitch")[80] == 0.0);
    CHECK(h.output("velocity")[80] == 0.3);
    CHECK(h.output("gate")[110] == 0.0);
    CHECK(h.output("pitch")[130] == doctest::Approx(0.02));
    CHECK(h.output("velocity")[130] == 1.0);
}

TEST_CASE("Key Ring forgets an old gate when its channel leaves the rack") {
    ModuleHarness h(stock("keyring"));
    h.input("in", 2, constant(0.0));
    h.input("strike", 2, constant(1.0));
    h.run(32);
    h.input("in", 1, constant(0.0));
    h.input("strike", 1, constant(0.0));
    h.run(32);
    h.input("in", 2, constant(7.0 / 12.0));
    h.input("strike", 2, constant(1.0));
    h.run(32);
    CHECK(h.output("gate", 1)[64] == 1.0);
    CHECK(h.output("pitch", 1)[64] * 12.0 == doctest::Approx(7.0));
}
