// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("lfo: the named Random Steps preset is an eighth note sample and hold") {
    const auto& code = stock("lfo");
    const auto& patches = code.factoryPatches();
    const auto found = std::find_if(patches.begin(), patches.end(),
                                    [](const auto& p) { return p.name == "Random Steps"; });
    REQUIRE(found != patches.end());
    const std::vector<std::string> keys = {"sine",   "triangle",       "saw",          "ramp",
                                           "square", "stepped_random", "smooth_random"};
    CHECK(code.params().front().choiceKeys == keys);
    ModuleHarness line(code), located(code);
    for (ModuleHarness* h : {&line, &located})
        for (const auto& [id, v] : found->values)
            for (const auto& p : code.params())
                if (p.id == id) h->set(p.key, v);
    song(line, 120);
    line.run(36001);
    const auto& y = line.output("out");
    CHECK(y.front() == y[11999]);
    CHECK(y[12000] != y.front());
    CHECK(y[12000] == y[23999]);
    CHECK(y[12000] != y[24000]);
    song(located, 120, 1.25);
    located.run(32);
    CHECK(located.output("out")[0] == y[30000]);
    CHECK(located.output("phase")[0] == doctest::Approx(0.5));
}

TEST_CASE("lfo: an exact free cycle, independent reset and four voices a quarter turn apart") {
    ModuleHarness h(stock("lfo"));
    h.set("rate", 10);
    h.set("voices", 4);
    h.input("reset", 4, [](int c, std::int64_t n) { return c == 1 && n == 100 ? 1.0 : 0.0; });
    h.run(5000);
    CHECK(h.channels("out") == 4);
    for (int c = 0; c < 4; ++c) CHECK(h.output("phase", c)[0] == 0.25 * c);
    CHECK(h.output("out")[0] == -1);
    CHECK(h.output("out")[2400] == doctest::Approx(1));
    CHECK(h.output("phase", 1)[100] == 0.25);
    CHECK(h.output("trigger", 1)[100] == 1);
    CHECK(h.output("trigger")[100] == 0);
    CHECK(h.output("phase")[4800] == 0);
    CHECK(rises(h.output("trigger")) == std::vector<std::int64_t>{4800});
}

TEST_CASE("lfo: stopped playback ignores cursor jitter, follows a seek and relocks to the song") {
    ModuleHarness h(stock("lfo"));
    h.set("sync", 1);
    ModuleHarness::Transport t;
    t.playing = false;
    t.beats = 7.25;
    t.tempo = 120;
    h.transport(t);
    h.run(3000);
    t.beats += 0.0001;
    h.transport(t);
    h.run(3001);
    CHECK(h.output("phase")[6000] == doctest::Approx(0.5));
    t.beats = 1.125;
    h.transport(t);
    h.run(1000);
    CHECK(h.output("phase")[6001] == doctest::Approx(0.125));
    song(h, 120, 3.75);
    h.run(6200);
    CHECK(h.output("phase")[7001] == doctest::Approx(0.75));
    CHECK(h.output("trigger")[13004] == 1);
}

TEST_CASE("lfo: an external ramp can scrub across shapes and reversible random cycles") {
    ModuleHarness h(stock("lfo"));
    h.set("shape", 2);
    h.set("level", 50);
    h.set("polarity", 1);
    h.set("width", 25);
    h.set("spread", 0);
    h.input("phase_in", 1, [](int, std::int64_t n) {
        return static_cast<double>((n < 1000 ? n : 2000 - n) % 400) / 400;
    });
    h.modulate(
        "shape", 4,
        [](int c, std::int64_t) { return c == 0   ? 0.5
                                         : c == 1 ? 2.0
                                         : c == 2 ? 3.0
                                                  : 4.0; }, 1);
    h.run(2000);
    CHECK(h.output("out")[42] == doctest::Approx(0.25));  // saw and ramp cancel
    CHECK(h.output("out", 1)[99] == 0.5);
    CHECK(h.output("out", 1)[100] == 0.0);
    CHECK(h.output("out", 2)[20] != h.output("out", 2)[420]);
    CHECK(h.output("out", 2)[20] == h.output("out", 2)[1980]);
    CHECK(h.output("out", 3)[250] == h.output("out", 3)[1750]);
    CHECK(std::abs(h.output("out", 3)[399] - h.output("out", 3)[400]) < 0.0001);
}

TEST_CASE("lfo: a voices cable changes channel count at the next grid boundary only") {
    ModuleHarness h(stock("lfo"));
    h.modulate("voices", 1, [](int, std::int64_t i) { return i < 9 ? 0.0 : 1.0; }, 7);
    h.run(11);
    h.run(21);
    CHECK(h.channels("phase") == 1);
    h.run(1);
    CHECK(h.channels("phase") == 8);
}
