// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Slice visits every frame once when seven cuts divide an uneven take") {
    ModuleHarness h(stock("slice"));
    h.set("count", 7);
    h.input("span", 1, [](int, std::int64_t n) { return n < 17 ? 0.0 : 1003.0 / 192000; });
    h.runSplit(1030, {11, 1, 31});
    CHECK(peak(slice(h.output("level"), 0, 17)) == 0);
    auto& a = h.output("address");
    double error = 0;
    for (int j = 0; j < 1003; ++j) error = std::max(error, std::abs(a[17 + j] * 1003 - j));
    CHECK(error < 1e-10);
    CHECK(a[1020] == 0);
    CHECK(rises(h.output("hit")) ==
          std::vector<std::int64_t>{17, 160, 303, 446, 590, 733, 876, 1020});
    CHECK(h.output("level")[17] == 0);
    CHECK(h.output("level")[70] == 1);
    CHECK(h.output("level")[159] == 0);
}

TEST_CASE("Slice restarts on joint reset and clock and repeats the same cut while waiting") {
    ModuleHarness h(stock("slice"));
    h.set("take", 20);
    h.set("count", 4);
    h.set("step", -1);
    h.input("clock", 1, clockOf(360));
    h.input("reset", 1, pulseAt(720));
    h.input("reverse", 1, [](int, std::int64_t n) { return n >= 360 ? 1.0 : 0.0; });
    h.run(810);
    auto& a = h.output("address");
    CHECK(a[0] == 0);
    CHECK(a[239] == 239.0 / 960);
    CHECK(a[240] == 0);
    CHECK(a[360] == 959.0 / 960);
    CHECK(a[361] == 958.0 / 960);
    CHECK(a[720] == 239.0 / 960);
    CHECK(rises(h.output("hit")) == std::vector<std::int64_t>{0, 240, 360, 600, 720});
}

TEST_CASE("Slice addresses and pitches each playback channel separately") {
    ModuleHarness h(stock("slice"));
    h.input("pick", 2, [](int c, std::int64_t n) { return n == 0 ? c : 0; });
    h.input("pitch", 2, [](int c, std::int64_t) { return c; });
    h.run(220);
    CHECK(h.output("address", 0)[99] == 99.0 / 48000);
    CHECK(h.output("address", 1)[99] == 42198.0 / 48000);
}

TEST_CASE("Slice can cross multiple single-frame cuts on a two-octave jump") {
    ModuleHarness h(stock("slice"));
    h.set("count", 32);
    h.input("span", 1, constant(13.0 / 192000));
    h.input("pitch", 1, constant(2));
    h.run(48);
    for (int j = 0; j < 48; ++j) CHECK(h.output("address")[j] == (j * 4 % 13) / 13.0);
}
