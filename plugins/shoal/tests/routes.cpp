// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <cmath>
#include <string>
#include <vector>

#include "../../common/tests/stems.h"

namespace {
using supple::EngineEvent;
using supple::test::OneEvent;
using supple::test::StockEngine;
using supple::test::stems::hit;
using supple::test::stems::peak;
using supple::test::stems::record;

TEST(every_routed_layer_leaves_the_main_bus_unless_mirrored) {
    StockEngine kit;
    const auto& ports = kit.definition()->info().auxOutputs;
    CHECK(ports.size() == 8);
    std::vector<EngineEvent> notes;
    for (int i = 0; i < 8; ++i) {
        CHECK(ports[i] == "Pair " + std::to_string(i + 1));
        notes.push_back(hit(36 + i, 31 + 181 * i));
    }
    const auto original = record(kit, notes, 12000);
    CHECK(peak(original[0]) > .03);
    for (int i = 1; i <= 8; ++i) {
        CHECK(peak(original[i]) == 0.);
        kit.set("Zone " + std::to_string(i) + " Pair", i);
    }
    const auto split = record(kit, notes, 12000, 67);
    CHECK(peak(split[0]) == 0.);
    kit.set("Mirror pairs", 1);
    const auto mirrored = record(kit, notes, 12000, 107);
    for (int i = 1; i <= 8; ++i) {
        CHECK(peak(split[i]) > .002);
        CHECK(mirrored[i] == split[i]);
    }
    for (int ch = 0; ch < 2; ++ch)
        for (size_t j = 0; j < 12000; ++j) {
            double sum = 0;
            for (int i = 1; i <= 8; ++i) sum += split[i][ch][j];
            CHECK_NEAR(sum, mirrored[0][ch][j], 1.e-13);
            CHECK_NEAR(sum, original[0][ch][j], 1.e-13);
        }
}

TEST(a_new_file_waits_for_a_new_strike_other_layers_keep_playing) {
    StockEngine kit;
    kit.set("Zone 2 First key", 36);
    kit.set("Zone 1 Pan", -1);
    kit.set("Zone 2 Pan", 1);
    CHECK(kit.activate(48000., 256, 0, 2));
    double l[256]{}, r[256]{};
    double* out[]{l, r};
    OneEvent stroke{hit(36, 0)};
    kit.process<double>(nullptr, out, 256, stroke);
    const auto top = [](auto& channel) {
        double p = 0;
        for (double x : channel) p = std::max(p, std::abs(x));
        return p;
    };
    CHECK(top(l) > .001);
    CHECK(top(r) > .001);
    CHECK(kit.setProperty(0, "factory:foam.flac", true));
    for (int i = 0; i < 7; ++i) kit.process<double>(nullptr, out, 256);
    CHECK(top(l) < 1.e-13);
    CHECK(top(r) > .0001);
    OneEvent next{hit(36, 0)};
    kit.process<double>(nullptr, out, 256, next);
    CHECK(top(l) > .001);
}

TEST(choke_cancels_even_a_pending_or_simultaneous_strike_without_killing_the_new_layers) {
    StockEngine kit;
    kit.set("Zone 2 First key", 36);
    kit.set("Zone 1 Choke", 1);
    kit.set("Zone 2 Choke", 1);
    kit.set("Zone 3 Choke", 1);
    kit.set("Zone 1 Pair", 1);
    kit.set("Zone 2 Pair", 2);
    kit.set("Zone 3 Pair", 3);
    kit.set("Zone 2 Delay", 25);
    const auto one = record(kit, {hit(36, 0)}, 5000);
    CHECK(peak(one[1]) > .01);
    CHECK(peak(one[2]) > .01);
    const auto gated = record(kit, {hit(36, 0), hit(38, 600)}, 5000, 143);
    CHECK(peak(gated[1]) > .01);
    CHECK(peak(gated[1], 3000) < 1.e-13);
    CHECK(peak(gated[2]) == 0.);
    CHECK(peak(gated[3]) > .01);
    const auto simultaneous = record(kit, {hit(36, 0), hit(38, 0)}, 5000);
    CHECK(peak(simultaneous[1]) == 0.);
    CHECK(peak(simultaneous[2]) == 0.);
    CHECK(peak(simultaneous[3]) > .01);
}

TEST(stealing_fully_layered_strikes_has_no_block_boundary) {
    StockEngine kit;
    for (int i = 1; i <= 16; ++i) {
        const auto name = "Zone " + std::to_string(i);
        kit.set(name + " First key", 36);
        kit.set(name + " Last key", 47);
        kit.set(name + " Choke", 0);
        kit.set(name + " Play", 2);
        kit.set(name + " Pair", i % 9);
        kit.set(name + " Delay", i * .27);
        kit.set(name + " Cycle", i < 8 ? i % 3 : 0);
    }
    kit.set("Order", 1);
    kit.set("Output", -27);
    std::vector<EngineEvent> run;
    for (int i = 0; i < 61; ++i)
        run.push_back(hit(36 + (i * 7) % 12, 112 * i, .37 + .05 * (i % 9), i));
    const auto a = record(kit, run, 9240, 127, 44100.);
    CHECK(a == record(kit, run, 9240, 1024, 44100.));
    CHECK(a == record(kit, run, 9240, 15, 44100.));
    for (const auto& bus : a) {
        CHECK(peak(bus) > .0005);
        CHECK(std::isfinite(peak(bus)));
    }
}
}  // namespace

SUPPLE_TEST_MAIN
