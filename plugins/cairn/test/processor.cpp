// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "../../common/tests/stock_engine.h"

namespace {

using supple::EngineEvent;
using supple::NoteEvent;
using supple::test::StockEngine;

const std::vector<std::string> kChannels = {"Kick",  "Snare",   "Toms",   "Hat",
                                            "Rides", "Crashes", "Colour", "Room"};

EngineEvent hit(int16_t key, uint32_t frame, double velocity = 0.61, int id = -1) {
    EngineEvent event;
    event.type = EngineEvent::Type::Note;
    event.time = frame;
    event.note = {.key = key, .noteId = id, .velocity = velocity};
    return event;
}

EngineEvent pressure(int id, uint32_t frame, double pressure) {
    EngineEvent event;
    event.type = EngineEvent::Type::Expression;
    event.time = frame;
    event.expression = supple::NoteExpression::Type::Pressure;
    event.address.noteId = id;
    event.value = pressure;
    return event;
}

struct Events {
    const std::vector<EngineEvent>& sequence;
    size_t cursor = 0;
    uint32_t frame = 0;
    uint32_t end = 0;

    bool next(EngineEvent& item) {
        if (cursor == sequence.size() || sequence[cursor].time >= end) return false;
        item = sequence[cursor++];
        item.time -= frame;
        return true;
    }
};

using Pair = std::array<std::vector<double>, 2>;
using Recording = std::array<Pair, 9>;

Recording record(StockEngine& engine, const std::vector<EngineEvent>& notes, uint32_t frames,
                 uint32_t block = 256, double rate = 48000.0) {
    CHECK(engine.activate(rate, static_cast<int>(block), 0, 2));
    Recording take;
    for (auto& pair : take)
        for (auto& channel : pair) channel.resize(frames);
    Events events{notes};
    while (events.frame < frames) {
        std::array<std::array<double*, 2>, 9> output{};
        std::array<double* const*, 8> direct{};
        for (size_t b = 0; b < output.size(); ++b) {
            for (size_t c = 0; c < 2; ++c) output[b][c] = take[b][c].data() + events.frame;
            if (b > 0) direct[b - 1] = output[b].data();
        }
        const supple::AudioBuses<double> io{.out = output[0].data(), .aux = direct.data()};
        events.end = std::min(events.frame + block, frames);
        engine.process(io, static_cast<int>(events.end - events.frame), events);
        events.frame = events.end;
    }
    engine.deactivate();
    return take;
}

double peak(const Pair& pair, size_t start = 0) {
    double result = 0;
    for (const auto& channel : pair) {
        for (size_t i = start; i < channel.size(); ++i) {
            if (!std::isfinite(channel[i])) return INFINITY;
            result = std::max(result, std::abs(channel[i]));
        }
    }
    return result;
}

void route(StockEngine& engine, int mode) {
    for (const auto& name : kChannels) engine.set(name + " Output", mode);
}

TEST(every_strip_has_a_separate_stereo_pair_and_the_pairs_rebuild_the_dry_bus) {
    StockEngine kit;
    CHECK(kit.definition()->info().auxOutputs == kChannels);
    kit.set("Glue", 0);
    route(kit, 1);
    const std::vector<EngineEvent> notes = {
        hit(36, 31, .39),  hit(38, 900, .51),  hit(47, 2001, .5), hit(26, 2648, .37),
        hit(51, 3373, .5), hit(49, 5732, .51), hit(52, 7564, .46)};
    const auto both = record(kit, notes, 16384);
    CHECK(peak(both[0]) < 0.8);
    for (size_t b = 1; b < both.size(); ++b) {
        CHECK_MSG(peak(both[b]) > .008, "nothing on %s", kChannels[b - 1].c_str());
        CHECK(both[b][0] != both[b][1]);
    }
    for (size_t c = 0; c < 2; ++c) {
        double error = 0;
        for (size_t i = 0; i < both[0][c].size(); ++i) {
            double sum = 0;
            for (size_t b = 1; b < both.size(); ++b) sum += both[b][c][i];
            error = std::max(error, std::abs(sum - both[0][c][i]));
        }
        CHECK_NEAR(error, 0, 1e-14);
    }
    route(kit, 2);
    kit.set("Output", -23);
    kit.set("Glue", 100);
    const auto direct = record(kit, notes, 16384, 67);
    CHECK(peak(direct[0]) == 0);
    for (size_t b = 1; b < both.size(); ++b) CHECK(direct[b] == both[b]);
}

TEST(a_direct_microphone_still_feeds_the_room_and_the_send_is_post_fader) {
    StockEngine kit;
    kit.set("Sympathy", 0);
    kit.set("Kick Output", 2);
    kit.set("Glue", 0);
    kit.set("Room Output", 1);
    const std::vector<EngineEvent> notes{hit(36, 0)};
    const auto full = record(kit, notes, 12000);
    CHECK(full[0] == full[8]);
    CHECK(peak(full[1]) > .1);
    CHECK(peak(full[8]) > .001);
    CHECK(std::all_of(full[8][0].begin(), full[8][0].begin() + 200,
                      [](double sample) { return sample == 0; }));
    for (size_t b = 2; b < 8; ++b) CHECK(peak(full[b]) == 0);
    kit.set("Kick Level", -6.0);
    const auto quiet = record(kit, notes, 12000);
    const double gain = std::pow(10.0, -6.0 / 20.0);
    CHECK_NEAR(peak(quiet[1]), gain * peak(full[1]), 1e-10);
    CHECK_NEAR(peak(quiet[8]), gain * peak(full[8]), 1e-10);
    kit.set("Kick Send", -72.0);
    const auto dry = record(kit, notes, 12000);
    CHECK(dry[1] == quiet[1]);
    CHECK(peak(dry[0]) == 0);
    CHECK(peak(dry[8]) == 0);
}

TEST(pressure_can_catch_only_the_plate_that_the_finger_still_holds) {
    StockEngine kit;
    kit.set("Room Monitor", 2);
    kit.set("Crashes Output", 1);
    kit.set("Rides Output", 1);
    const std::vector<EngineEvent> notes{hit(49, 0, .77, 1), hit(51, 71, .72, 3),
                                         hit(49, 1153, .66, 2)};
    const auto ringing = record(kit, notes, 20480);
    CHECK(peak(ringing[6], 10000) > .005);
    auto seq = notes;
    seq.push_back(pressure(1, 3271, 1.0));
    CHECK(record(kit, seq, 20480, 37) == ringing);
    seq.push_back(pressure(2, 4193, 1.0));
    const auto caught = record(kit, seq, 20480, 127);
    CHECK(peak(caught[6], 10000) < .000001);
    CHECK(caught[5] == ringing[5]);
    auto release = hit(49, 4193, 0.0, 2);
    seq.pop_back();
    release.note.type = NoteEvent::Type::Off;
    seq.push_back(release);
    seq.push_back(pressure(2, 4737, 1.0));
    CHECK(record(kit, seq, 20480, 1024) == ringing);
    seq.pop_back();
    seq.back().note.type = NoteEvent::Type::Choke;
    const auto stopped = record(kit, seq, 20480);
    CHECK(peak(stopped[6], 10000) < .000001);
    CHECK(stopped[5] == ringing[5]);
}

TEST(the_tip_leaves_the_open_hat_under_the_original_fingers_control) {
    StockEngine kit;
    kit.set("Room Monitor", 2);
    kit.set("Hat Output", 1);
    const std::vector<EngineEvent> notes{hit(46, 0, .94, 15), hit(54, 4132, .88, 16)};
    const auto open = record(kit, notes, 23600);
    auto seq = notes;
    seq.push_back(pressure(16, 8503, 1.0));
    CHECK(record(kit, seq, 23600) == open);
    seq.back() = pressure(15, 8503, 1.0);
    const auto held = record(kit, seq, 23600);
    CHECK(peak(open[4], 19000) > .001);
    CHECK(peak(held[4], 19000) < .00001);
}

TEST(the_lightest_touch_keeps_the_pitch_and_motion_of_a_ringing_piece) {
    StockEngine kit;
    kit.set("Room Monitor", 2);
    kit.set("Glue", 0);
    kit.set("Sympathy", 0);
    constexpr uint32_t tap = 61 * 48;
    constexpr uint32_t end = 223 * 48;
    // Include a bell tap on a ringing edge and both directions between
    // bow and bell. They can have quite different attack and decay times.
    constexpr int16_t strokes[][2] = {{36, 36}, {41, 41}, {50, 50}, {38, 38}, {40, 40},
                                      {46, 46}, {42, 42}, {49, 49}, {31, 30}, {31, 59},
                                      {51, 53}, {53, 51}, {59, 30}, {30, 59}};
    for (const auto& keys : strokes) {
        const auto accent = hit(keys[0], 0, .97);
        const auto original = record(kit, {accent}, end);
        const auto touched = record(kit, {accent, hit(keys[1], tap, 1. / 127)}, end, 97);
        double energy = 0, change = 0;
        for (size_t c = 0; c < 2; ++c) {
            const auto& a = original[0][c];
            const auto& b = touched[0][c];
            CHECK(std::equal(a.begin(), a.begin() + tap, b.begin()));
            for (size_t i = tap; i < end; ++i) {
                energy += a[i] * a[i];
                change += (a[i] - b[i]) * (a[i] - b[i]);
            }
        }
        CHECK_MSG(change > 1e-10 * energy, "key %d ignored the tap", keys[1]);
        CHECK_MSG(change < .004 * energy, "key %d reset key %d", keys[1], keys[0]);
    }
}

TEST(the_ride_performance_survives_an_edit_to_the_rest_of_the_kit) {
    StockEngine kit;
    kit.set("Rides Output", 1);
    const std::vector<EngineEvent> notes{hit(51, 413, .85), hit(53, 5407, .43), hit(59, 11297, .75),
                                         hit(51, 19000, .52)};
    const auto first = record(kit, notes, 32768, 64);
    auto seq = notes;
    for (uint32_t frame = 0; frame <= 27000; frame += 3000) {
        seq.push_back(hit(42, frame));
        seq.push_back(hit(36, frame));
        seq.push_back(hit(38, frame + 191));
    }
    std::stable_sort(seq.begin(), seq.end(),
                     [](const auto& a, const auto& b) { return a.time < b.time; });
    const auto second = record(kit, seq, 32768, 317);
    CHECK(peak(first[5]) > .01);
    CHECK(first[5] == second[5]);
    CHECK(first[0] != second[0]);
}

TEST(a_busy_bar_is_invariant_to_block_boundaries_on_every_pair) {
    StockEngine kit;
    route(kit, 1);
    const std::vector<EngineEvent> notes = {
        hit(42, 0),     hit(36, 0),     hit(38, 19),    hit(26, 515),   hit(50, 1033),
        hit(47, 2151),  hit(46, 2222),  hit(35, 2900),  hit(44, 3911),  hit(40, 3911),
        hit(54, 4222),  hit(51, 6302),  hit(55, 6302),  hit(53, 6730),  hit(57, 7111),
        hit(22, 10902), hit(41, 11773), hit(25, 12003), hit(33, 12222), hit(38, 13083),
        hit(38, 14001)};
    const auto first = record(kit, notes, 16384, 4096);
    CHECK(first == record(kit, notes, 16384, 1));
    CHECK(first == record(kit, notes, 16384, 61));
}

TEST(all_playing_techniques_together_stay_finite_at_extreme_rates) {
    StockEngine kit;
    route(kit, 1);
    kit.set("Bronze Tune", 5);
    kit.set("Hat Tune", 6);
    kit.set("Tom Tune", 9);
    kit.set("Motion", 100);
    kit.set("Wash", 177);
    kit.set("Sheen", 6);
    kit.set("Width", -140);
    kit.set("Output", 12);
    kit.set("Variation", 100);
    kit.set("Sympathy", 100);
    kit.set("Room Air", 100);
    kit.set("Room Decay", 2600);
    std::vector<EngineEvent> notes;
    for (int16_t key = 19; key <= 59; ++key) {
        if (key != 58) notes.push_back(hit(key, 0, 1.0));
    }
    for (const double rate : {22050.0, 384000.0}) {
        const auto take = record(kit, notes, 12288, 128, rate);
        CHECK(peak(take[0]) < 1.0);
        for (const auto& pair : take) {
            CHECK(std::isfinite(peak(pair)));
            CHECK(peak(pair) > .001);
        }
    }
}

}  // namespace

SUPPLE_TEST_MAIN
