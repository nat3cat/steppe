// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <algorithm>
#include <cmath>
#include <vector>

#include "../../common/tests/stock_engine.h"
#include "supple/script_native.h"

namespace supple::script::gallery {
#include "../../common/script/hash.h"
#include "../script/pipes.h"

#include "../script/chest.h"
}  // namespace supple::script::gallery
namespace G = supple::script::gallery;

TEST(pure_fifths_and_quarter_comma_major_thirds_at_each_home_key) {
    for (int home = 0; home < 12; ++home) {
        CHECK_NEAR(G::fifths(60 + home, home, 1), 0., 0.);
        CHECK_NEAR(G::fifths(72 + home, home, 2), 0., 0.);
        CHECK_NEAR(std::exp2((700 + G::fifths(67 + home, home, 1)) / 1200.), 1.5, 1.e-14);
        CHECK_NEAR(std::exp2((400 + G::fifths(64 + home, home, 2)) / 1200.), 1.25, 1.e-14);
    }
}

TEST(bellows_sag_on_a_chord_and_overshoot_on_release_at_every_rate) {
    for (double sr : {22050., 44100., 48000., 96000., 192000., 384000.}) {
        G::Supply supply;
        supply.prepare(sr);
        double low = 1., high = 1.;
        for (int k = 0; k < static_cast<int>(sr * 3); ++k) {
            supply.pump(k < sr ? 70. : 0., 1., 5., 0.);
            low = std::min(low, supply.head);
            high = std::max(high, supply.head);
        }
        CHECK(low > .79 && low < .84);
        CHECK(high > 1.005 && high < 1.05);
        CHECK_NEAR(supply.head, 1., .000001);
    }
}

namespace {
std::vector<double> sound(int route, int channel, int size, bool switchDivision, bool dry = false,
                          bool mono = false) {
    supple::test::StockEngine engine;
    engine.set("Division", route);
    engine.set("Last Pedal Key", 56);
    if (dry) engine.set("Width", 0);
    CHECK(engine.activate(48000., size, 0, mono ? 1 : 2));
    std::vector<double> l(36000), r(36000);
    for (int pos = 0; pos < 36000;) {
        if (pos == 9000 && switchDivision) engine.set("Division", route == 0 ? 3 : 0);
        const int frames = std::min(size, (pos < 9000 ? 9000 : 36000) - pos);
        double* output[] = {l.data() + pos, r.data() + pos};
        if (pos == 0) {
            supple::test::OneEvent event;
            event.event.type = supple::EngineEvent::Type::Note;
            event.event.note.key = 55;
            event.event.note.channel = static_cast<int16_t>(channel);
            event.event.note.velocity = .76;
            engine.process<double>(nullptr, output, frames, event);
        } else
            engine.process<double>(nullptr, output, frames);
        pos += frames;
    }
    if (dry && !mono) CHECK(l == r);
    CHECK(*std::max_element(l.begin(), l.end()) > .005);
    return l;
}
}  // namespace

TEST(the_valve_stays_on_the_same_chest_through_changes_of_division_and_block_size) {
    const auto manual = sound(0, 0, 511, false);
    const auto pedal = sound(3, 0, 64, false);
    CHECK(manual != pedal);
    CHECK(manual == sound(0, 0, 41, true));
    CHECK(manual == sound(2, 0, 31, true));
    CHECK(pedal == sound(2, 1, 511, true));
    CHECK(pedal == sound(1, 0, 57, true));
    CHECK(sound(3, 0, 257, false, true) == sound(3, 0, 61, false, true, true));
}

SUPPLE_TEST_MAIN
