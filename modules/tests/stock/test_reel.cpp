// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

namespace {
void take64(ModuleHarness& h) {
    h.set("edge", 0);
    h.input("record", 1, [](int, std::int64_t n) { return n >= 3 && n < 67 ? 1.0 : 0.0; });
    h.input("in", 1, [](int, std::int64_t n) { return static_cast<double>(n + 1) / 1024; });
}
}  // namespace

TEST_CASE("Reel records the rising frame, plays from the falling frame and reports exact span") {
    ModuleHarness h(stock("reel"));
    take64(h);
    h.runSplit(225, {1, 19, 11, 35});
    CHECK(h.output("span")[66] == 0.0);
    CHECK(h.output("span")[67] == 64.0 / 192000);
    CHECK(h.output("out")[66] == 67.0 / 1024);
    CHECK(h.output("out")[67] == 4.0 / 1024);
    CHECK(h.output("out")[130] == 67.0 / 1024);
    CHECK(h.output("position")[130] == 63.0 / 64);
    CHECK(h.output("out")[131] == 4.0 / 1024);
    CHECK(rises(h.output("end")) == std::vector<std::int64_t>{131, 195});
}

TEST_CASE("Reel shares a mono take among independently triggered notes at different speeds") {
    ModuleHarness h(stock("reel"));
    take64(h);
    h.set("mode", 1);
    h.input("play", 3, [](int c, std::int64_t n) { return n == 78 + c ? 1.0 : 0.0; });
    h.input("pitch", 3, [](int c, std::int64_t) { return c - 1.0; });
    h.run(250);
    CHECK(h.channels("span") == 1);
    CHECK(h.channels("out") == 3);
    for (int c = 0; c < 3; ++c) {
        const int begin = 78 + c, end = begin + (128 >> c);
        auto& y = h.output("out", c);
        CHECK(y[begin - 1] == 0);
        CHECK(y[begin] == 4.0 / 1024);
        CHECK(y[begin + 5] == (4 + std::exp2(c - 1) * 5) / 1024);
        CHECK(y[end - 1] > 0.05);
        CHECK(y[end] == 0);
        CHECK(h.output("end", c)[end] == 1);
    }
}

TEST_CASE("Reel's address reads raw selected samples, even when playback has no trigger") {
    ModuleHarness h(stock("reel"));
    take64(h);
    h.set("start", 25);
    h.set("length", 50);
    h.set("mode", 2);
    h.input("play", 1, constant(0));
    h.input("address", 3, [](int c, std::int64_t) { return 0.5 * c; });
    h.run(68);
    CHECK(h.output("out", 0)[67] == 20.0 / 1024);
    CHECK(h.output("out", 1)[67] == 36.0 / 1024);
    CHECK(h.output("out", 2)[67] == 51.0 / 1024);
    CHECK(h.output("position", 2)[67] == 47.0 / 64);
}

TEST_CASE("Reel auto-record waits for sound and bounce turns without duplicate frames") {
    ModuleHarness h(stock("reel"), 8000);
    h.set("edge", 0);
    h.set("mode", 3);
    h.set("take", 10);
    h.input("in", 1,
            [](int, std::int64_t n) { return n < 11 ? 0.0 : static_cast<double>(n) / 512; });
    h.run(260);
    auto& y = h.output("out");
    CHECK(y[91] == 11.0 / 512);
    CHECK(y[170] == 90.0 / 512);
    CHECK(y[171] == 89.0 / 512);
    CHECK(y[249] == 11.0 / 512);
    CHECK(y[250] == 12.0 / 512);
    CHECK(h.output("end")[249] == 1);
}

TEST_CASE("Reel never reads through a short replacement into earlier material") {
    ModuleHarness h(stock("reel"));
    h.set("edge", 0);
    h.input("in", 1, [](int, std::int64_t n) { return n < 300 ? 0.75 : -0.25; });
    h.input("record", 1, [](int, std::int64_t n) { return n < 250 || n == 301 ? 1.0 : 0.0; });
    h.input("address", 1, constant(0.8));
    h.run(320);
    CHECK(h.output("out")[300] == 0.75);
    CHECK(h.output("out")[302] == -0.25);
    CHECK(h.output("out")[319] == -0.25);
    CHECK(h.status().outOfRange.load() == 0);
}

TEST_CASE("Reel starts a newly patched pitch channel without retriggering the other heads") {
    ModuleHarness h(stock("reel"));
    take64(h);
    h.run(96);
    h.input("pitch", 2, [](int c, std::int64_t) { return c; });
    h.run(10);
    CHECK(h.channels("out") == 2);
    CHECK(h.output("out", 0)[96] == 33.0 / 1024);
    CHECK(h.output("out", 1)[96] == 4.0 / 1024);
    CHECK(h.output("out", 1)[97] == 6.0 / 1024);
}
