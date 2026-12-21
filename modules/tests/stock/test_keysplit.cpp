// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE(
    "keysplit: strike simultaneous pads, retrigger the same one and leave melody gates intact") {
    ModuleHarness h(stock("keysplit"));
    h.input("pitch", 5, [](int c, std::int64_t) { return c <= 2 ? -2.0 : (c == 3 ? -1.5 : 0.0); });
    h.input("gate", 5, [](int c, std::int64_t i) { return c == 2 && i < 12 ? 0.0 : 1.0; });
    h.input("velocity", 5, [](int c, std::int64_t) { return 0.25 + 0.125 * c; });
    h.run(100);
    CHECK(h.channels("spare") == 5);
    CHECK(h.channels("hit_1") == 1);
    CHECK(rises(h.output("hit_1")) == std::vector<std::int64_t>{0, 13});
    CHECK(h.output("hit_1")[60] == 1);
    CHECK(h.output("hit_1")[61] == 0);
    CHECK(h.output("level_1")[11] == 0.375);
    CHECK(h.output("level_1")[13] == 0.5);
    CHECK(h.output("level_3")[0] == 0.625);
    CHECK(h.output("spare", 4)[0] == 1);
    CHECK(h.output("spare", 0)[0] == 0);
}
TEST_CASE("keysplit: during a note, pitch bend and pad edits cannot reroute a held gate") {
    ModuleHarness h(stock("keysplit"));
    h.set("sustain", 1);
    h.set("key_f", 36);
    h.input("pitch", 1, [](int, std::int64_t n) { return n < 8 ? -2.0 : -1.5; });
    h.input("gate", 1, clockOf(145));
    h.run(35);
    h.set("key_a", 48);
    h.run(155);
    CHECK(h.output("hit_1")[99] == 1);
    CHECK(h.output("hit_6")[99] == 1);
    CHECK(h.output("hit_1")[100] == 0);
    CHECK(rises(h.output("hit_3")) == std::vector<std::int64_t>{145});
    CHECK(rises(h.output("spare")).empty());
}
