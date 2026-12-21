// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <algorithm>
#include <initializer_list>
#include <string>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

namespace {

void row(ModuleHarness& h, const std::string& lane, std::initializer_list<int> hits) {
    for (int j = 1; j <= 16; ++j)
        h.set(lane + "_" + std::to_string(j),
              std::find(hits.begin(), hits.end(), j) != hits.end() ? 1.0 : 0.0);
}

}  // namespace

TEST_CASE("Beat Bridges interpolates actual onset positions, with independent endpoint outputs") {
    ModuleHarness h(stock("breakbeat"));
    row(h, "a", {1, 7, 15});
    row(h, "b", {5, 11, 13});
    h.input("clock", 1, clockOf(200));
    h.modulate("morph", 3, [](int c, std::int64_t) { return 0.5 * c; }, 100);
    h.run(3200);
    CHECK(h.output("gate", 0) == h.output("a", 0));
    CHECK(h.output("gate", 2) == h.output("b", 2));
    CHECK(rises(h.output("gate", 1)) == std::vector<std::int64_t>{400, 1600, 2600});
    CHECK(h.output("travel", 1)[400] == doctest::Approx(0.25));
    CHECK(h.output("travel", 1)[2600] == doctest::Approx(-0.125));
}

TEST_CASE("Beat Bridges splits one onset into three and recombines without double triggers") {
    ModuleHarness h(stock("breakbeat"));
    row(h, "a", {5});
    row(h, "b", {1, 5, 13});
    h.input("clock", 1, clockOf(200));
    h.run(3200);
    CHECK(rises(h.output("gate")) == std::vector<std::int64_t>{800});
    h.set("morph", 50);
    h.run(3200);
    CHECK(rises(h.output("gate"), 3200) == std::vector<std::int64_t>{3600, 4000, 4800});
    h.set("morph", 100);
    h.run(3200);
    CHECK(rises(h.output("gate"), 6400) == std::vector<std::int64_t>{6400, 7200, 8800});
}

TEST_CASE("Beat Bridges fades against silence and gives the neighbouring step a softer ghost") {
    ModuleHarness h(stock("breakbeat"));
    row(h, "a", {1});
    row(h, "b", {4});
    h.set("morph", 25);
    h.set("ghost", 80);
    h.input("clock", 1, clockOf(200));
    h.run(3200);
    CHECK(rises(h.output("gate")) == std::vector<std::int64_t>{0, 200});
    CHECK(h.output("velocity")[0] == doctest::Approx(0.2));
    CHECK(h.output("velocity")[200] == doctest::Approx(0.875));
    row(h, "a", {});
    h.run(3200);
    CHECK(rises(h.output("gate"), 3200) == std::vector<std::int64_t>{3800});
    CHECK(h.output("velocity")[3800] == doctest::Approx(0.25));
    row(h, "b", {});
    h.run(3200);
    CHECK(rises(h.output("gate"), 6400).empty());
}

TEST_CASE("Beat Bridges reads only the active window, restarts it, and follows song position") {
    ModuleHarness h(stock("breakbeat"), 8000);
    row(h, "a", {1, 3, 6, 7, 15});
    h.set("steps", 5);
    h.input("reset", 1, pulseAt(5000));
    song(h, 120, 1);
    h.run(8500);
    CHECK(rises(h.output("first")) == std::vector<std::int64_t>{1000, 5000});
    CHECK(rises(h.output("gate")) == std::vector<std::int64_t>{1000, 3000, 5000, 7000});
}

TEST_CASE("Beat Bridges honours reset on a song tick rounded up to the next audio frame") {
    ModuleHarness h(stock("breakbeat"), 8000);
    song(h, 130);
    // The second sixteenth starts at frame 923.0769. A reset on the first
    // frame of the new cell must include its clock edge.
    h.input("reset", 1, pulseAt(924));
    h.runSplit(2000, {7, 15, 12, 49});
    CHECK(rises(h.output("first")) == std::vector<std::int64_t>{0, 924});
}
