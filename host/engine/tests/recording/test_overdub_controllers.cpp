// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The pedal and the wheels of what is played over several items (docs/specs/recording.md,
// "Replace, overdub, Track Tapes and takes"): each item gets its part of them, and together they
// sound as they were played.
#include <doctest/doctest.h>
#include <supple/engine/app.h>
#include <supple/test/result.h>

#include <algorithm>
#include <array>
#include <random>
#include <vector>

#include "app_rig.h"
#include "playback/plan_compile.h"

using namespace supple;
using namespace supple::engine;
using namespace app_test;

namespace {
constexpr double kRate = 48000;
constexpr std::int64_t kBeat = 24000;  // at 120 BPM

struct Played {
    double beat;
    std::uint8_t status, first, second = 0;
};
using Moved = std::vector<std::pair<double, int>>;  // beats, value

struct Overdub : AppRig {
    Overdub() {
        run("track.add", R"({"name": "Keys"})");
        run("track.set", R"({"track": "tr_1", "record_mode": "midi_overdub"})");
    }
    void item(double at, double length, bool loop = false) {
        auto args = j(R"({"track": "tr_1", "notation": "1: C3:w"})");
        args["position"] = at;
        args["length"] = length;
        const auto id = run("item.add", args).find("item")->asString();
        if (!loop) return;
        run("item.set", json::Value::object({{"item", id}, {"loop", true}}));
    }
    // Records `played` from `from` to `to`, in beats, in one run.
    void record(std::vector<Played> played, double from, double to) {
        std::stable_sort(played.begin(), played.end(),
                         [](const Played& a, const Played& b) { return a.beat < b.beat; });
        RecordedTake r;
        r.track = model::Id{model::Kind::Track, 1};
        r.isMidi = true;
        r.sampleRate = kRate;
        r.startSample = std::llround(from * kBeat);
        r.begins = r.startSample;
        r.frames = std::llround((to - from) * kBeat);
        r.segments = {{0, r.startSample}};
        for (const Played& p : played)
            r.midi.push_back({std::llround(p.beat * kBeat), 0, {p.status, p.first, p.second}});
        REQUIRE(app->commitTakes({r}));
    }
    std::vector<detail::TimedEvent> events(const model::Session& s) const {
        return detail::compileTrackEvents(s, model::Id{model::Kind::Track, 1}, 0, kRate);
    }
    // Where the track moves the sustain pedal.
    Moved pedal() const {
        Moved out;
        for (const auto& e : events(app->head()))
            if (e.event.kind == host::Event::Kind::Midi && e.event.midi[0] == 0xb0 &&
                e.event.midi[1] == 64)
                out.emplace_back(double(e.sample) / kBeat, e.event.midi[2]);
        return out;
    }
    // Whether it is down at `beat`.
    bool down(double beat) const {
        int value = 0;
        for (const auto& [at, to] : pedal())
            if (at <= beat) value = to;
        return value >= 64;
    }
};

// The pedal, the wheel and the bend of one channel.
struct Places {
    std::array<int, 3> at{0, 0, 8192};
    void hear(const std::uint8_t* midi) {
        if (midi[0] == 0xb0 && midi[1] == 64) at[0] = midi[2];
        if (midi[0] == 0xb0 && midi[1] == 1) at[1] = midi[2];
        if (midi[0] == 0xe0) at[2] = midi[2] * 128 + midi[1];
    }
    bool operator==(const Places&) const = default;
};
}  // namespace

TEST_CASE("a pedal that is held past the item it was pressed in stays down") {
    Overdub f;
    f.item(0, 4);
    const std::vector<Played> played{{3, 0xb0, 64, 127}, {5, 0x90, 60, 100},  {5.5, 0x80, 60},
                                     {7, 0xb0, 64, 0},   {7.5, 0x90, 62, 90}, {7.8, 0x80, 62}};
    SUBCASE("with nothing behind it") {}
    SUBCASE("with an item right behind it") { f.item(4, 4); }
    SUBCASE("with an item further behind it") { f.item(6, 4); }
    SUBCASE("with an item that begins before the pedal comes up, and one before that") {
        f.item(4, 1.5);
        f.item(6, 4);
    }
    f.record(played, 0, 8);
    CHECK_FALSE(f.down(2.9));
    for (const double beat : {3.1, 3.99, 4.0, 5.0, 5.9, 6.0, 6.9}) {
        CAPTURE(beat);
        CHECK(f.down(beat));
    }
    CHECK_FALSE(f.down(7.0));
    // It never comes up on the way.
    const Moved pedal = f.pedal();
    CHECK(std::count_if(pedal.begin(), pedal.end(), [](const auto& p) { return p.second == 0; }) ==
          1);
}

TEST_CASE("a pedal that is held into, through and past a loop is down in all of its passes") {
    Overdub f;
    f.item(4, 4);
    f.run("item.set", R"({"item": "it_1", "loop": true, "length": 12})");
    double pressed = 2;
    SUBCASE("from before it") {}
    SUBCASE("from its first pass") { pressed = 6; }
    f.record({{pressed, 0xb0, 64, 127},
              {pressed + 1, 0x90, 60, 100},
              {pressed + 1.5, 0x80, 60},
              {17, 0x90, 62, 100},
              {17.5, 0x80, 62},
              {18, 0xb0, 64, 0}},
             0, 20);
    for (const double beat : {2.0, 3.99, 4.0, 7.99, 8.0, 11.99, 12.0, 15.99, 16.0, 17.9}) {
        CAPTURE(beat);
        if (beat >= pressed) CHECK(f.down(beat));
    }
    CHECK_FALSE(f.down(18));
    const Moved pedal = f.pedal();
    CHECK(std::count_if(pedal.begin(), pedal.end(), [](const auto& p) { return p.second == 0; }) ==
          1);
}

TEST_CASE("a pedal that is held into an item goes on until that item moves it") {
    Overdub f;
    f.item(0, 4);
    f.run("item.add", R"({"track": "tr_1", "position": 4, "length": 4, "notation":
        "voice a; 1: C3:w\nlane cc sustain ch 1\n1.1 0; 1.3 127; 1.4 0"})");
    double cut = 0;
    SUBCASE("at its third beat") {}
    SUBCASE("where it is a piece whose pedal came up before it") { cut = 0.5; }
    if (cut > 0) {
        f.run("item.set", R"({"item": "it_2", "length": 3.5, "position": 4})");
        f.run("take.set", R"({"take": "tk_2", "start_offset": 0.5})");
    } else {
        f.run("midi.write", R"({"item": "it_2", "notation":
            "voice a; 1: C3:w\nlane cc sustain ch 1\n1.3 127; 1.4 0"})");
    }
    f.record({{3, 0xb0, 64, 127}, {5, 0x90, 60, 100}, {5.5, 0x80, 60}}, 0, 8);
    for (const double beat : {3.0, 3.99, 4.0, 5.0, 6.0, 6.4}) {
        CAPTURE(beat);
        CHECK(f.down(beat));
    }
    CHECK_FALSE(f.down(7 - cut));
}

TEST_CASE("a take that was recorded with the pedal down lets go of it in each pass of a loop") {
    Overdub f;
    f.record({{1, 0xb0, 64, 127}, {2, 0x90, 60, 100}}, 0, 4);
    CHECK(f.pedal() == Moved{{1, 127}, {4, 0}});
    f.run("item.set", R"({"item": "it_1", "loop": true, "length": 8})");
    CHECK(f.pedal() == Moved{{1, 127}, {4, 0}, {5, 127}, {8, 0}});
}

TEST_CASE("a pedal that is down as an overdub ends behind an item comes up there") {
    Overdub f;
    f.item(0, 4);
    f.record({{3, 0xb0, 64, 127}, {3.5, 0x90, 60, 100}, {3.9, 0x80, 60}}, 0, 6);
    CHECK(f.down(3.5));
    CHECK(f.down(5.9));  // what was struck in the item rings on
    CHECK_FALSE(f.down(6));
}

TEST_CASE("a pedal that goes through an item in which nothing was played is down there too") {
    Overdub f;
    f.item(4, 4);
    f.record({{2, 0xb0, 64, 127},
              {3, 0x90, 60, 100},
              {3.5, 0x80, 60},
              {9, 0x90, 62, 100},
              {9.5, 0x80, 62},
              {10, 0xb0, 64, 0}},
             0, 12);
    for (const double beat : {2.0, 4.0, 6.0, 7.99, 8.0, 9.9}) {
        CAPTURE(beat);
        CHECK(f.down(beat));
    }
    CHECK_FALSE(f.down(10));
}

TEST_CASE(
    "what is played over any items sounds with the controllers it was played with, and each "
    "item lets go of its own") {
    for (unsigned seed = 0; seed < 60; ++seed) {
        CAPTURE(seed);
        std::mt19937 random(seed);
        const auto within = [&](int from, int to) {
            return from + static_cast<int>(random() % static_cast<unsigned>(to - from));
        };
        Overdub f;
        double at = within(0, 9) / 2.0;
        for (int n = within(1, 4); n-- > 0;) {
            const double length = within(2, 9) / 2.0;
            f.item(at, length);
            at += length + (random() % 2 ? within(1, 5) / 2.0 : 0);
        }
        // One thing at a time, each a tick of its own.
        std::vector<Played> played;
        Places hands;
        std::vector<std::pair<double, Places>> struck;  // each note, and what it was played with
        std::uint8_t key = 40;
        for (double beat = within(1, 60) / 30.0; beat < 16; beat += within(4, 60) / 30.0) {
            Played p{beat, 0xb0, 64, static_cast<std::uint8_t>(random() % 2 ? 127 : 0)};
            const int what = within(0, 6);
            if (what == 0) p = {beat, 0xb0, 1, static_cast<std::uint8_t>(random() % 3 * 40)};
            if (what == 1) p = {beat, 0xe0, 0, static_cast<std::uint8_t>(64 + random() % 3 * 10)};
            if (what > 2) {
                struck.emplace_back(beat, hands);
                played.push_back({beat, 0x90, key, 100});
                played.push_back({beat + within(1, 90) / 30.0 + 0.01, 0x80, key++});
                continue;
            }
            played.push_back(p);
            const std::uint8_t bytes[]{p.status, p.first, p.second};
            hands.hear(bytes);
        }
        std::erase_if(played, [](const Played& p) { return p.beat >= 16; });
        f.record(played, 0, 16);
        // Of a note that is struck again where an item begins, the first counts.
        const model::Session heard = f.app->head();
        std::vector<std::pair<double, Places>> notes;
        Places now;
        int next = 40;
        for (const auto& e : f.events(heard)) {
            if (e.event.kind == host::Event::Kind::Midi) now.hear(e.event.midi);
            if (e.event.kind == host::Event::Kind::NoteOn && e.event.key == next) {
                notes.emplace_back(double(e.sample) / kBeat, now);
                ++next;
            }
        }
        REQUIRE(notes.size() == struck.size());
        for (std::size_t i = 0; i < notes.size(); ++i) {
            CAPTURE(struck[i].first);
            CHECK(notes[i].first == doctest::Approx(struck[i].first).epsilon(1e-3));
            CHECK((notes[i].second.at == struck[i].second.at));
        }
        CHECK((now == Places{}));
        // Wherever one of them goes alone, it takes all of that with it.
        for (const auto& kept : heard.items) {
            model::EditTxn t(heard, heard.version + 1);
            for (const auto& other : heard.items)
                if (other.id != kept.id)
                    t.modify<model::Item>(other.id, [](model::Item& it) { it.mute = true; });
            Places after;
            for (const auto& e : f.events(requireValue(t.commit())))
                if (e.event.kind == host::Event::Kind::Midi) after.hear(e.event.midi);
            CAPTURE(kept.id.str());
            CHECK((after == Places{}));
        }
    }
}
