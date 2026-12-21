// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Seedbed adds notes between every old pair without disturbing the previous contour") {
    ModuleHarness broad(stock("seedbed")), fine(stock("seedbed"));
    broad.set("layers", 2);
    fine.set("layers", 4);
    for (ModuleHarness* h : {&broad, &fine}) {
        h->input("clock", 2, clockOf(120));
        h->set("detail", 100);
        h->run(64 * 120);
    }
    for (int c = 0; c < 2; ++c) {
        for (std::size_t k = 0; k < 16; ++k) {
            CHECK(broad.output("curve", c)[120 * k] == fine.output("curve", c)[480 * k]);
            CHECK(broad.output("pitch", c)[120 * k] == fine.output("pitch", c)[480 * k]);
        }
        for (std::size_t k = 0; k < 64; ++k) {
            int key = static_cast<int>(std::round(12 * fine.output("pitch", c)[120 * k]));
            int note = (key + 36) % 12;
            bool inPalette = note == 0 || note == 3 || note == 7 || note == 10;
            CHECK(inPalette);
        }
    }
    CHECK(fine.output("curve", 0) != fine.output("curve", 1));
    CHECK(rises(fine.output("anchor")) == std::vector<std::int64_t>{0, 1920, 3840, 5760});
}

TEST_CASE("Seedbed preserves structural notes and returns after the requested pages") {
    ModuleHarness h(stock("seedbed"));
    h.set("layers", 1);
    h.set("pages", 3);
    h.set("detail", 0);
    h.input("clock", 1, clockOf(160));
    h.input("root", 1, constant(-1));
    h.input("freeze", 1, pulseAt(1280));
    h.run(5 * 1280);
    const auto& line = h.output("curve");
    CHECK(std::equal(line.begin(), line.begin() + 1280, line.begin() + 1280));
    CHECK_FALSE(std::equal(line.begin(), line.begin() + 1280, line.begin() + 2560));
    CHECK(std::equal(line.begin(), line.begin() + 1280, line.begin() + 5120));
    CHECK(h.output("variant")[2560] == 0.5);
    CHECK(h.output("variant")[3840] == 1);
    CHECK(h.output("variant")[5120] == 0);
    CHECK(rises(h.output("gate")) == rises(h.output("anchor")));
    CHECK(h.output("pitch")[0] == -1);
    CHECK(h.output("pitch")[320] == doctest::Approx(-5.0 / 12));
    CHECK(h.output("pitch")[640] == doctest::Approx(-0.75));
    CHECK(h.output("pitch")[960] == doctest::Approx(-2.0 / 12));
    CHECK(h.output("velocity")[160] == 0);
}

TEST_CASE("Seedbed can rebuild all sixteen deepest trees on a single feedback frame") {
    ModuleHarness h(stock("seedbed"));
    h.set("layers", 4);
    h.input("clock", 16, clockOf(120));
    h.input("reset", 1, pulseAt(0));
    h.run(1);
    CHECK(h.channels("pitch") == 16);
    CHECK(h.output("gate", 15)[0] == 1);
    CHECK(h.status().outOfRange.load() == 0);
    CHECK(h.status().budgetExceeded.load() == 0);
}
