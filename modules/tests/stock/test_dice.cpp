// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Ticket Bag exhausts exact counts without replacement, for each voice independently") {
    ModuleHarness h(stock("dice"));
    h.input("clock", 2, clockOf(160));
    h.set("tickets_1", 0);
    h.set("tickets_6", 4);
    h.input("reset", 1, pulseAt(3840));
    h.run(160 * 36);
    CHECK(rises(h.output("fresh")) == std::vector<std::int64_t>{0, 1920, 3840});
    CHECK(h.output("value") != h.output("value", 1));
    for (int c = 0; c < 2; ++c) {
        const auto& v = h.output("value", c);
        CHECK(std::equal(v.begin(), v.begin() + 1920, v.begin() + 3840));
        for (int b = 0; b < 3; ++b) {
            for (int k = 1; k <= 6; ++k) {
                auto events =
                    rises(h.output("pick_" + std::to_string(k), c), b * 1920, (b + 1) * 1920);
                CHECK(events.size() == (k == 1 ? 0U : k == 6 ? 4U : 2U));
                for (auto n : events) CHECK(v[static_cast<std::size_t>(n)] == (k - 1) / 5.0);
            }
        }
        CHECK(h.output("odds", c)[1760] == 1.0);
        CHECK(h.output("left", c)[1760] == 0.0);
    }
}

TEST_CASE("Ticket Bag clamps the chooser to real tickets and waits for refill to apply changes") {
    ModuleHarness h(stock("dice"), 8000);
    h.input("clock", 1, clockOf(200));
    h.input("choose", 1, [](int, std::int64_t n) { return n < 400 ? 1.5 : -0.5; });
    h.run(400);
    for (int k = 1; k <= 6; ++k) h.set("tickets_" + std::to_string(k), 0);
    h.run(200);
    CHECK(h.output("value")[0] == 1);
    CHECK(h.output("pick_6")[7] == 1);
    CHECK(h.output("pick_6")[8] == 0);
    CHECK(h.output("value")[400] == 0);
    CHECK(h.output("odds")[400] == doctest::Approx(0.2));
    h.input("refill", 1, pulseAt(600));
    h.run(400);
    CHECK(h.output("left")[600] == 0);
    CHECK(h.output("odds")[600] == 0);
    CHECK(rises(h.output("fresh")) == std::vector<std::int64_t>{0});
    for (int k = 1; k <= 6; ++k) CHECK(rises(h.output("pick_" + std::to_string(k)), 600).empty());
}
