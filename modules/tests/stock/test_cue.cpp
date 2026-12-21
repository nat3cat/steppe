// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Cue Sheet counts bars in the current metre, including an off-grid 7/8 start") {
    ModuleHarness h(stock("cue"), 8000);
    h.startAt(17);
    h.set("length", 2);
    h.set("bars_1", 2);
    h.set("bars_2", 1);
    ModuleHarness::Transport t;
    t.playing = true;
    t.tempo = 120;
    t.beats = 5;
    t.barStart = 5;
    t.timeSigNumerator = 7;
    t.timeSigDenominator = 8;
    h.transport(t);
    h.runSplit(45000, {64, 5, 13, 22});
    CHECK(rises(h.output("change")) == std::vector<std::int64_t>{0, 28000, 42000});
    CHECK(rises(h.output("done")) == std::vector<std::int64_t>{42000});
    CHECK(rises(h.output("first")) == std::vector<std::int64_t>{0, 42000});
    CHECK(h.output("progress")[7000] == doctest::Approx(0.25));
    CHECK(h.output("progress")[21000] == doctest::Approx(0.75));
    CHECK(h.output("soon")[13999] == 0);
    CHECK(h.output("soon")[14000] == 1);
    CHECK(h.output("next")[14000] == doctest::Approx(1.0 / 3));
    CHECK(h.output("scene")[28000] == doctest::Approx(1.0 / 3));
    CHECK(h.output("a")[27999] == 1);
    CHECK(h.output("a")[28000] == 0);
    CHECK(h.output("b")[28000] == 1);
    t.playing = false;
    h.transport(t);
    h.run(900);
    CHECK(h.output("a").back() == 0);
}

TEST_CASE(
    "Cue Sheet queues a jump across a held section, previews its destination and latches it") {
    ModuleHarness h(stock("cue"));
    h.set("target", 4);
    h.input("clock", 1, clockOf(200));
    h.input("launch", 1, pulseAt(125));
    h.input("advance", 1, pulseAt(200));
    h.input("hold", 1, constant(1));
    h.run(400);
    CHECK(h.output("scene")[196] == 0);
    CHECK(h.output("next")[196] == doctest::Approx(2.0 / 3));
    CHECK(h.output("c")[200] == 1);
    CHECK(h.output("soon")[196] == 1);
    h.set("scene_4", 3);
    h.set("bars_4", 1);
    h.run(300);
    CHECK(h.output("c")[600] == 1);
    h.input("advance", 1, pulseAt(750));
    h.input("reset", 1, pulseAt(1000));
    h.input("launch", 1, pulseAt(1000));
    h.run(480);
    CHECK(h.output("b")[800] == 1);
    CHECK(h.output("a")[1000] == 1);
    CHECK(rises(h.output("change")) == std::vector<std::int64_t>{0, 200, 800, 1000});
}

TEST_CASE("Cue Sheet emits Done once after the final duration and can launch out of Hold or Stop") {
    for (int end : {1, 2}) {
        ModuleHarness h(stock("cue"));
        h.set("length", 1);
        h.set("bars_1", 3);
        h.set("ending", end);
        h.input("clock", 1, clockOf(150));
        h.input("launch", 1, pulseAt(750));
        h.run(1190);
        CHECK(rises(h.output("done")) == std::vector<std::int64_t>{450});
        CHECK(rises(h.output("first")) == std::vector<std::int64_t>{0, 750});
        CHECK(h.output("a")[600] == (end == 1 ? 1.0 : 0.0));
        CHECK(h.output("progress")[600] == 1);
        CHECK(h.output("a")[750] == 1);
    }
}

TEST_CASE("Cue Sheet carries a complete 80 bar default movement and restarts it on count 81") {
    ModuleHarness h(stock("cue"));
    h.input("clock", 1, clockOf(120));
    h.run(81 * 120);
    CHECK(rises(h.output("change")) ==
          std::vector<std::int64_t>{0, 480, 1440, 2400, 4320, 5280, 6720, 8640, 9600});
    CHECK(rises(h.output("done")) == std::vector<std::int64_t>{9600});
    for (std::size_t i = 0; i < 81 * 120; i += 120) {
        CHECK(h.output("a")[i] + h.output("b")[i] + h.output("c")[i] + h.output("d")[i] == 1);
    }
}

TEST_CASE("Cue Sheet enters the next cue on the exact bar even when the grid starts late") {
    ModuleHarness h(stock("cue"), 8000);
    h.startAt(3);
    song(h, 125);
    h.runSplit(61500, {63, 17, 1});
    CHECK(rises(h.output("change")) == std::vector<std::int64_t>{0, 61440});
    CHECK(h.output("progress")[61440] == 0);
}

TEST_CASE("Cue Sheet holds across a bar line without sending a backwards phase on release") {
    ModuleHarness h(stock("cue"), 8000);
    song(h, 120);
    h.input("hold", 1, [](int, std::int64_t n) { return n >= 12000 && n < 18000 ? 1.0 : 0.0; });
    h.run(32001);
    const auto& phase = h.output("progress");
    CHECK(phase[11999] == phase[17999]);
    CHECK(phase[18000] >= phase[17999]);
    CHECK(phase[32000] == doctest::Approx(0.25));
    CHECK(std::is_sorted(phase.begin(), phase.end()));
}
