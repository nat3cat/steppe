// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <algorithm>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE(
    "Pulse Bank starts at the song phase, holds a gate and leaves the first partial tick alone") {
    ModuleHarness h(stock("pulsebank"), 8000);
    h.startAt(17);
    h.set("beats", 2);
    h.set("width", 50);
    song(h, 120, 1.3125);
    h.runSplit(6900, {1, 128, 5, 37});
    CHECK(h.output("phase").front() == doctest::Approx(0.3125));
    CHECK(h.output("step_phase").front() == doctest::Approx(0.25));
    CHECK(h.output("gate").front() == 1.0);
    CHECK(h.output("gate")[249] == 1.0);
    CHECK(h.output("gate")[250] == 0.0);
    CHECK(rises(h.output("tick")) ==
          std::vector<std::int64_t>{750, 1750, 2750, 3750, 4750, 5750, 6750});
    CHECK(rises(h.output("beat")) == std::vector<std::int64_t>{2750, 6750});
    CHECK(rises(h.output("down")) == std::vector<std::int64_t>{2750});
    h.transport({});
    h.run(800);
    CHECK(h.output("gate")[6900] == 0.0);
    CHECK(h.output("phase").back() == 0.0);
    CHECK(h.output("tick").back() == 0.0);
}

TEST_CASE("Pulse Bank free clock latches steps per beat and starts afresh after a pause") {
    ModuleHarness h(stock("pulsebank"), 44100);
    h.set("mode", 1);
    h.set("tempo", 120);
    h.set("steps", 3);
    h.set("beats", 2);
    h.input("run", 1, [](int, std::int64_t n) { return n < 47000 || n >= 50001 ? 1.0 : 0.0; });
    h.modulate("steps", 1, [](int, std::int64_t n) { return n > 1000 ? 1.0 : 0.0; }, -1.0);
    h.run(62000);
    CHECK(rises(h.output("beat")) == std::vector<std::int64_t>{0, 22050, 44100, 50001});
    CHECK(rises(h.output("tick")) ==
          std::vector<std::int64_t>{0, 7350, 14700, 22050, 33075, 44100, 50001, 61026});
    CHECK(rises(h.output("down")) == std::vector<std::int64_t>{0, 44100, 50001});
    CHECK(h.output("tick")[44] == 1.0);
    CHECK(h.output("tick")[45] == 0.0);
    CHECK(h.output("gate")[47000] == 0.0);
    CHECK(h.output("phase")[50001] == 0.0);
}

TEST_CASE("Pulse Bank conducts the measured interval and waits for a missing external beat") {
    ModuleHarness h(stock("pulsebank"), 8000);
    h.set("steps", 4);
    h.input("clock", 1, [](int, std::int64_t n) {
        return n == 100 || n == 900 || n == 2900 || n == 3700 ? 1.0 : 0.0;
    });
    h.input("reset", 1, pulseAt(2900));
    h.run(6000);
    CHECK(rises(h.output("tick")) ==
          std::vector<std::int64_t>{100, 900, 1100, 1300, 1500, 2900, 3700, 3900, 4100, 4300});
    CHECK(rises(h.output("beat")) == std::vector<std::int64_t>{100, 900, 2900, 3700});
    CHECK(rises(h.output("down")) == std::vector<std::int64_t>{100, 2900});
    CHECK(h.output("phase")[1300] == doctest::Approx(0.5));
    CHECK(h.output("phase")[2800] > 0.999);
    CHECK(h.output("gate")[2800] == 0.0);
}

TEST_CASE("Pulse Bank coasts at a tapped tempo on each voice until its dial moves") {
    ModuleHarness h(stock("pulsebank"), 8000);
    h.set("mode", 1);
    h.input("tap", 2,
            [](int c, std::int64_t n) { return n == 0 || n == 3000 + c * 2000 ? 1.0 : 0.0; });
    h.run(12001);
    CHECK(rises(h.output("beat")) == std::vector<std::int64_t>{0, 3000, 6000, 9000, 12000});
    CHECK(rises(h.output("beat", 1)) == std::vector<std::int64_t>{0, 4000, 5000, 10000});
    h.set("tempo", 240);
    h.run(4500);
    CHECK(rises(h.output("beat"), 12001) == std::vector<std::int64_t>{14000, 16000});
}

TEST_CASE("Pulse Bank receives a reset between song ticks and rebases every output together") {
    ModuleHarness h(stock("pulsebank"), 8000);
    song(h, 120);
    h.input("reset", 1, pulseAt(597));
    h.run(5000);
    CHECK(rises(h.output("beat")) == std::vector<std::int64_t>{0, 597, 4597});
    CHECK(rises(h.output("tick")) == std::vector<std::int64_t>{0, 597, 1597, 2597, 3597, 4597});
    CHECK(h.output("phase")[597] == 0.0);
    CHECK(h.output("step_phase")[597] == 0.0);
}

TEST_CASE("Pulse Bank accepts both panel tap directions and the saved button position is inert") {
    ModuleHarness h(stock("pulsebank"), 8000);
    h.set("mode", 1);
    h.set("tap_button", 1);
    h.run(2500);
    h.set("tap_button", 0);
    h.run(3000);
    h.set("tap_button", 1);
    h.run(6100);
    CHECK(rises(h.output("beat")) == std::vector<std::int64_t>{0, 2500, 5500, 8500, 11500});
    CHECK(h.output("running").back() == 1.0);
    h.set("enabled", 0);
    h.run(100);
    CHECK(h.output("running")[11600] == 0.0);
    CHECK(h.output("gate")[11600] == 0.0);
    CHECK(h.output("phase")[11600] == 0.0);
}

TEST_CASE("Pulse Bank finds a fractional song boundary when the first frame is the tick itself") {
    ModuleHarness h(stock("pulsebank"), 8000);
    h.startAt(924);
    song(h, 130, 924.0 * 130.0 / 60.0 / 8000.0);
    h.run(1000);
    CHECK(rises(h.output("tick")) == std::vector<std::int64_t>{0, 923});
    CHECK(rises(h.output("beat")).empty());
}
