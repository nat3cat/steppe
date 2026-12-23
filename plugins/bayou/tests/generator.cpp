// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>
#include "../../common/tests/stock_engine.h"
#include "supple/script_native.h"

namespace supple::script::bayou_test {
#include "../../common/script/hash.h"
#include "../script/brush.h"
#include "../script/loom.h"

#include "../script/wiring.h"
}  // namespace supple::script::bayou_test
namespace B = supple::script::bayou_test;

TEST(foldback_stays_on_pitch_class_and_is_the_nearest_available_octave) {
    for (int k = -24; k < 176; ++k) {
        const int w = B::pitchWheel(k);
        CHECK(w >= 0 && w < B::kWheels);
        CHECK((k - w) % 12 == 0);
        if (k < 24)
            CHECK(w < 12);
        else if (k <= 114)
            CHECK(w == k - 24);
        else
            CHECK(w >= B::kWheels - 12);
    }
}
TEST(wheel_voltage_follows_the_shaft_even_after_a_long_silence) {
    auto train = std::make_unique<B::Generator>();
    train->prepare(48000.);
    train->set(440., 0.);
    for (int n = 0; n < 1130000; ++n) {
        train->turn(0., 0., 0.);
        if (n > 10 && n % 2071 != 0) continue;
        for (int j = 0; j < B::kWheels; ++j) {
            const auto& w = train->pick[j];
            const double f = 440. * std::exp2((24. + j - 69.) / 12.);
            const double v =
                w.trim * std::sin(2. * supple::dsp::kPi * (w.zero + (n + 1) * f / 48000.));
            CHECK_NEAR(train->output(j, 0.), v, .0000005);
        }
    }
}
TEST(rewiring_does_not_move_a_contact_under_a_finger_or_leave_a_wheel_loaded) {
    auto train = std::make_unique<B::Generator>();
    train->prepare(48000.);
    train->set(440., 1.);
    train->turn(.5, .5, .5);
    B::Banks bus;
    bus.prepare(48000.);
    bus.action(48000., .5, 15., 480.);
    supple::script::Random random;
    random.seed(84);
    for (int i = 0; i < 9; ++i) bus.switchBar(i, 8, 8, 0);
    const int w = B::pitchWheel(54);
    const double unloaded = train->output(w, 0.);
    B::Finger a, b;
    a.on(54, 1, .8, .7, 48000., *train, bus, random);
    CHECK(train->pick[w].load == 9);
    CHECK_NEAR(train->output(w, 0.), unloaded / (1. + 8. * .038), 1.e-12);
    for (int i = 0; i < 9; ++i) bus.switchBar(i, 5, 4, B::stepOf(i));
    b.on(54, 2, 1., .7, 48000., *train, bus, random);
    CHECK(train->pick[w].load == 10);
    for (int i = 0; i < 9; ++i) CHECK(a.wires[i].wheel == w);
    b.disconnect(*train);
    b.disconnect(*train);
    CHECK(train->pick[w].load == 9);
    a.disconnect(*train);
    CHECK(train->pick[w].load == 0);
    CHECK_NEAR(train->output(w, 0.), unloaded, 1.e-12);
}
TEST(scanning_contacts_preserve_dc_and_move_without_a_corner) {
    for (double sr : {22050., 44100., 48000., 96000., 192000., 384000.}) {
        B::Scanner s;
        s.prepare(sr);
        double residual = 0.;
        for (int j = 0; j < 40000; ++j) {
            s.scan(.34, -.71, 1 + (j / 5000) % 6, 5.34, .81);
            if (j > 3000)
                residual = std::max({residual, std::abs(s.left - .34), std::abs(s.right + .71)});
        }
        CHECK_NEAR(residual, 0., 1.e-10);
        for (int i = 0; i < 19; ++i) s.l.tap[i] = std::sin(i * .42);
        for (int j = 1; j <= 16; ++j) {
            const double a = j + .5;
            const double corner =
                s.l.collect(a + .0001) - 2. * s.l.collect(a) + s.l.collect(a - .0001);
            CHECK_NEAR(corner, 0., 2.e-9);
        }
    }
}
namespace {
std::vector<double> play(int route, int channel, int block, bool rewire, bool mono = false) {
    supple::test::StockEngine e;
    e.set("Manuals", route);
    e.set("Last B key", 57);
    e.set("Cabinet", 0.);
    CHECK(e.activate(48000., block, 0, mono ? 1 : 2));
    std::vector<double> l(14400), r(14400);
    for (int j = 0; j < 14400;) {
        const int frames = std::min(block, (j < 4800 ? 4800 : 14400) - j);
        double* outs[] = {l.data() + j, r.data() + j};
        if (j == 4800 && rewire) {
            e.set("Manuals", route == 1 ? 0 : 1);
            e.set("Contact 3", 11.);
            e.set("Contact 1", 22.);
        }
        if (j == 0) {
            supple::test::OneEvent event;
            event.event.type = supple::EngineEvent::Type::Note;
            event.event.note.key = 57;
            event.event.note.channel = static_cast<int16_t>(channel);
            e.process<double>(nullptr, outs, frames, event);
        } else
            e.process<double>(nullptr, outs, frames);
        j += frames;
    }
    CHECK(*std::max_element(l.begin(), l.end()) > .004);
    if (!mono) CHECK(l == r);
    return l;
}
}  // namespace
TEST(channels_and_split_agree_and_latch_at_key_down) {
    const auto a = play(0, 0, 127, false), b = play(1, 0, 115, false);
    CHECK(a != b);
    CHECK(play(2, 0, 41, true) == a);
    CHECK(play(2, 1, 167, true) == b);
    CHECK(play(2, 3, 73, false, true) == a);
    CHECK(play(1, 0, 113, true) == b);
}
TEST(pedal_and_voice_stealing_leave_a_fresh_percussion_trigger) {
    supple::test::StockEngine e;
    e.set("Cabinet", 0.);
    for (auto bar : {"A 16'", "A 5 1/3'", "A 8'", "A 4'", "A 1 1/3'", "A 1'"}) e.set(bar, 0.);
    e.set("Decay", 90.);
    CHECK(e.activate(48000., 256, 0, 1));
    double out[256]{};
    double* dst[] = {out};
    auto note = [&](int i, bool on) {
        supple::test::OneEvent v;
        v.event.type = supple::EngineEvent::Type::Note;
        v.event.note.type = on ? supple::NoteEvent::Type::On : supple::NoteEvent::Type::Off;
        v.event.note.noteId = i;
        v.event.note.key = static_cast<int16_t>(30 + i);
        e.process<double>(nullptr, dst, 80, v);
    };
    auto damper = [&](int value) {
        supple::test::OneEvent v;
        v.event.type = supple::EngineEvent::Type::Midi;
        v.event.midi = supple::MidiMessage::cc(0, 64, value);
        e.process<double>(nullptr, dst, 256, v);
    };
    auto hold = [&](int count) {
        double peak = 0.;
        for (int i = 0; i < count; ++i) {
            e.process<double>(nullptr, dst, 256);
            for (double v : out) peak = std::max(peak, std::abs(v));
        }
        return peak;
    };
    damper(127);
    for (int j = 0; j < 65; ++j) {
        note(j, true);
        note(j, false);
    }
    hold(70);
    note(66, true);
    CHECK(hold(4) < 1.e-7);
    note(66, false);
    damper(0);
    hold(90);
    CHECK(hold(4) < 1.e-9);
    note(34, true);
    CHECK(hold(4) > .03);
    CHECK(e.safetyResets() == 0);
}
SUPPLE_TEST_MAIN
