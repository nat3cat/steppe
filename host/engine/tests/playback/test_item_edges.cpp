// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// An item that begins or ends in the middle of its source (docs/specs/midi.md, "The edges of an
// item"). The state instrument sounds its notes on the left and its controllers on the right.
#include <random>
#include <set>

#include "midi/heard_midi.h"
#include "playback/chase_fixture.h"
#include "playback/plan_compile.h"
#include "supple/model/session_edits.h"

namespace {

using namespace chase_fixture;
using midi::ControlKind;

constexpr double kEnd = 6.0;  // seconds, twelve beats

// Any controllers, on two channels, under a few notes.
Song crowdedSong(std::mt19937& random) {
    const auto within = [&](int from, int to) {
        return from + static_cast<int>(random() % static_cast<unsigned>(to - from));
    };
    Song song;
    for (int i = 0; i < 12; ++i)
        song.notes.push_back({within(0, 11000), within(20, 4000), 0,
                              static_cast<std::uint8_t>(within(50, 90)), 100, 0});
    for (int i = 0; i < 60; ++i) {
        midi::Control c{within(0, 11000), ControlKind::CC, static_cast<std::uint8_t>(within(0, 2)),
                        0, within(0, 128)};
        constexpr std::array<int, 10> kNumbers{0, 1, 6, 11, 32, 38, 64, 98, 7, 121};
        c.number = static_cast<std::uint8_t>(kNumbers[random() % kNumbers.size()]);
        if (i % 6 == 0) c.kind = ControlKind::ProgramChange;
        if (i % 6 == 1) c.kind = ControlKind::ChannelPressure;
        if (i % 6 == 2) {
            c.kind = ControlKind::PitchBend;
            c.value = within(-8192, 8192);
        }
        if (c.kind != ControlKind::CC) c.number = 0;
        song.controls.push_back(c);
        if (c.number == 98) {  // half of a parameter's number, and the other
            c.number = 99;
            song.controls.push_back(c);
        }
    }
    return song;
}

model::Id addItem(model::EditTxn& t, model::Id track, const midi::Sequence& played, double position,
                  double length, double offset = 0) {
    model::MidiSource source;
    source.sequence = played;
    source.sequence.canonicalize();
    model::Take take;
    take.source = t.create(source);
    take.startOffset = offset;
    model::Item item;
    item.track = track;
    item.position = position;
    item.length = length;
    item.takes = {t.create(take)};
    item.activeTake = item.takes[0];
    return t.create(item);
}

// What `session` plays from `at` seconds of `heard` on is what `want` plays from there.
void checkAlike(const model::Session& heard, const model::Session& want, double at) {
    const auto a = rendered(heard, 0, kEnd), b = rendered(want, 0, kEnd);
    const auto from = static_cast<std::size_t>(std::llround(at * 48000));
    for (int side = 0; side < 2; ++side) {
        const auto& x = a.audio.channels[std::size_t(side)];
        const auto& y = b.audio.channels[std::size_t(side)];
        REQUIRE(x.size() == y.size());
        std::size_t first = x.size();
        for (std::size_t i = x.size(); i-- > from;)
            if (x[i] != y[i]) first = i;
        INFO("side " << side << ", first difference at frame " << first);
        CHECK(first == x.size());
    }
}

// The controllers' side at `seconds`: 0 with all of them at rest.
float controllersAt(const model::Session& session, double seconds) {
    const auto out = rendered(session, 0, kEnd);
    return out.audio.channels[1][static_cast<std::size_t>(std::llround(seconds * 48000))];
}

model::Id onlyItem(const model::Session& s) { return s.items.begin()->id; }

midi::Sequence pedalled(std::vector<midi::Control> controls, std::int64_t beats = 12) {
    midi::Sequence out;
    out.ppq = 960;
    out.length = beats * 960;
    out.controls = std::move(controls);
    return out;
}

// Where the track of the only item moves controller `number`, in beats, and to what.
using Moved = std::vector<std::pair<double, int>>;
Moved movesOf(const model::Session& s, int number) {
    Moved out;
    for (const auto& e : detail::compileTrackEvents(s, s.items.begin()->value->track, 0, 48000))
        if (e.event.kind == host::Event::Kind::Midi && (e.event.midi[0] & 0xf0) == 0xb0 &&
            e.event.midi[1] == number)
            out.emplace_back(static_cast<double>(e.sample) / 24000, e.event.midi[2]);
    return out;
}

// What the only item of `s` plays, as the commands write it down.
midi::Sequence writtenDown(const model::Session& s) {
    const model::Item& item = *s.items.begin()->value;
    const model::Take& take = *s.takes.find(*item.activeTake);
    midi::Sequence out;
    out.ppq = 960;
    detail::heardMidi(s, item, take, s.midi.find(*take.source)->sequence, 0, out);
    out.canonicalize();
    return out;
}

}  // namespace

TEST_CASE("an item that begins within its source has the controllers from before it") {
    for (unsigned seed = 0; seed < 30; ++seed) {
        CAPTURE(seed);
        std::mt19937 random(seed);
        Song song = crowdedSong(random);
        const auto whole = songSession(song);
        const double cut = double(1 + random() % 40) / 4;
        CAPTURE(cut);
        song.position = song.offset = cut;
        song.length = 12 - cut;
        checkAlike(songSession(song), whole, cut / 2);
    }
}

TEST_CASE("an item that begins within held notes has what was done to them") {
    // Two notes that the sostenuto pedal catches, one key pressed twice, and a pedal that is down.
    Song song{.notes = {{0, 9000, 0, 60, 100, 0},
                        {500, 9000, 0, 64, 90, 0},
                        {600, 1000, 0, 67, 80, 0},
                        {2880, 4000, 0, 72, 70, 0}},
              .controls = {{700, ControlKind::PolyPressure, 0, 64, 30},
                           {900, ControlKind::PolyPressure, 0, 67, 90},
                           {1000, ControlKind::CC, 0, 66, 127},
                           {1200, ControlKind::PolyPressure, 0, 64, 55},
                           {1300, ControlKind::CC, 0, 66, 100},
                           {8000, ControlKind::PolyPressure, 0, 60, 20},
                           {8500, ControlKind::CC, 0, 66, 0}}};
    const auto whole = songSession(song);
    for (const double cut : {1.0, 2.0, 2.875, 8.5}) {
        CAPTURE(cut);
        song.position = song.offset = cut;
        song.length = 12 - cut;
        checkAlike(songSession(song), whole, cut / 2);
    }
    // One that repeats its source has the pressure of a note that rings into this pass.
    song = {.notes = {{960, 3840, 0, 60, 100, 0}},
            .controls = {{2000, ControlKind::PolyPressure, 0, 60, 40}},
            .source = 4 * 960,
            .looped = true};
    const auto looped = songSession(song);
    song.position = song.offset = 4.5;
    song.length = 12 - 4.5;
    checkAlike(songSession(song), looped, 4.5 / 2);
}

TEST_CASE("an item that was split plays as before") {
    for (unsigned seed = 100; seed < 130; ++seed) {
        CAPTURE(seed);
        std::mt19937 random(seed);
        Song song = crowdedSong(random);
        song.looped = seed % 3 == 0;
        if (song.looped) song.source = 4 * 960;
        const auto whole = songSession(song);
        model::EditTxn t(whole, 2);
        model::Id last = onlyItem(whole);
        for (double at : {2.25, 5.0, 9.5}) {
            auto parts = model::splitItem(t, last, at);
            REQUIRE(parts);
            last = parts->second;
        }
        const auto split = t.commit().value();
        CHECK(split.items.size() == 4);
        checkAlike(split, whole, 0);
        // No pedal comes up on the way: that would end what it holds.
        const auto ups = [&](const model::Session& s) {
            std::multiset<std::int64_t> out;
            for (const auto& e :
                 detail::compileTrackEvents(s, s.items.begin()->value->track, 0, 48000))
                if (e.event.kind == host::Event::Kind::Midi && (e.event.midi[0] & 0xf0) == 0xb0 &&
                    e.event.midi[1] == 64 && e.event.midi[2] == 0)
                    out.insert(e.sample);
            return out;
        };
        CHECK((ups(split) == ups(whole)));
    }
}

TEST_CASE("an item that ends before its source lets go of what it holds") {
    // A pedal, a wheel and a bend that go back after four beats, and a volume.
    const auto played = pedalled({{100, ControlKind::CC, 0, 64, 127},
                                  {200, ControlKind::CC, 0, 1, 50},
                                  {300, ControlKind::PitchBend, 0, 0, 4000},
                                  {3900, ControlKind::CC, 0, 64, 0},
                                  {3900, ControlKind::CC, 0, 1, 0},
                                  {3900, ControlKind::PitchBend, 0, 0, 0}});
    const auto empty = songSession({});
    const model::Id track = empty.items.begin()->value->track;
    const auto with = [&](auto&& add) {
        model::EditTxn t(empty, 2);
        add(t);
        return t.commit().value();
    };
    const auto cut = with([&](auto& t) { addItem(t, track, played, 0, 2); });
    CHECK(controllersAt(cut, 0.9) != 0);
    CHECK(controllersAt(cut, 1.1) == 0);

    // What follows is heard with its own controllers, and what the source leaves stays.
    const auto left = pedalled({{100, ControlKind::CC, 0, 1, 50}}, 4);
    const auto stays = with([&](auto& t) { addItem(t, track, left, 0, 2); });
    CHECK(controllersAt(stays, 1.1) == controllersAt(stays, 0.9));
    CHECK(controllersAt(stays, 1.1) != 0);
    const auto next = pedalled({{0, ControlKind::CC, 0, 1, 20}}, 4);
    const auto followed = with([&](auto& t) {
        addItem(t, track, played, 0, 2);
        addItem(t, track, next, 2, 4);
    });
    const auto alone = with([&](auto& t) { addItem(t, track, next, 2, 4); });
    checkAlike(followed, alone, 1.0);

    // A loop that ends within a pass, and one that ends with it.
    const auto looped = [&](double length) {
        return with([&](auto& t) {
            const auto id = addItem(t, track,
                                    pedalled({{100, ControlKind::CC, 0, 64, 127},
                                              {960, ControlKind::CC, 0, 64, 0},
                                              {1000, ControlKind::CC, 0, 1, 50}},
                                             2),
                                    0, length);
            t.template modify<model::Item>(id, [](model::Item& it) { it.loop = true; });
        });
    };
    CHECK(controllersAt(looped(4.5), 2.2) != controllersAt(looped(4.5), 2.3));
    CHECK(controllersAt(looped(4), 2.2) == controllersAt(looped(4), 1.9));
}

TEST_CASE("a looped item may begin before its source: it begins in the pass before") {
    for (unsigned seed = 200; seed < 212; ++seed) {
        std::mt19937 random(seed);
        Song song = crowdedSong(random);
        song.looped = true;
        song.source = 4 * 960;
        const double before = double(1 + random() % 40) / 4;
        CAPTURE(seed);
        CAPTURE(before);
        song.offset = -before;
        const auto slipped = songSession(song);
        song.offset = 4 * std::ceil(before / 4) - before;
        const auto within = songSession(song);
        checkAlike(slipped, within, 0);
        CHECK((writtenDown(slipped) == writtenDown(within)));
    }
}

TEST_CASE("each pass of a loop lets go of what its source lets go of at its end") {
    // As it is recorded with the pedal still down: that comes up where the take ends.
    Song song{.controls = {{1920, ControlKind::CC, 0, 64, 127}, {3840, ControlKind::CC, 0, 64, 0}},
              .length = 8,
              .source = 4 * 960,
              .looped = true};
    CHECK(movesOf(songSession(song), 64) == Moved{{2, 127}, {4, 0}, {6, 127}, {8, 0}});
    // An item that ends or begins within a pass.
    song.length = 7;
    CHECK(movesOf(songSession(song), 64) == Moved{{2, 127}, {4, 0}, {6, 127}, {7, 0}});
    song.length = 5;
    CHECK(movesOf(songSession(song), 64) == Moved{{2, 127}, {4, 0}});
    song.offset = 3;
    CHECK(movesOf(songSession(song), 64) == Moved{{0, 127}, {1, 0}, {3, 127}, {5, 0}});
    song.offset = 5;
    CHECK(movesOf(songSession(song), 64) == Moved{{0, 0}, {1, 127}, {3, 0}});
    // What lies further behind the loop's end is never heard, but it is let go of all the same.
    song.offset = 0;
    song.length = 8;
    song.controls[1].tick = 5000;
    CHECK(movesOf(songSession(song), 64) == Moved{{2, 127}, {4, 0}, {6, 127}, {8, 0}});
    const std::vector<midi::Control> want{{1920, ControlKind::CC, 0, 64, 127},
                                          {3840, ControlKind::CC, 0, 64, 0},
                                          {5760, ControlKind::CC, 0, 64, 127},
                                          {7680, ControlKind::CC, 0, 64, 0}};
    CHECK((writtenDown(songSession(song)).controls == want));
    // Its pieces do so too, wherever it is split.
    const auto whole = songSession(song);
    for (const double at : {2.5, 4.0, 5.0, 6.5}) {
        CAPTURE(at);
        model::EditTxn t(whole, 2);
        REQUIRE(model::splitItem(t, whole.items.begin()->id, at));
        CHECK(movesOf(t.commit().value(), 64) == movesOf(whole, 64));
    }
}

TEST_CASE("a pedal that a loop holds from its end into its beginning stays down there") {
    Song song{.controls = {{0, ControlKind::CC, 0, 64, 127}, {3840, ControlKind::CC, 0, 64, 0}},
              .length = 8,
              .source = 4 * 960,
              .looped = true};
    CHECK(movesOf(songSession(song), 64) == Moved{{0, 127}, {4, 127}, {8, 0}});
    // Where the next pass would lift it, the last one does as it ends.
    song.controls = {{0, ControlKind::CC, 0, 64, 0}, {2880, ControlKind::CC, 0, 64, 127}};
    CHECK(movesOf(songSession(song), 64) == Moved{{0, 0}, {3, 127}, {4, 0}, {7, 127}, {8, 0}});
}

TEST_CASE("the commands that write down what an item plays write its edges' controllers") {
    const auto played = pedalled({{0, ControlKind::PitchBend, 0, 0, 100},
                                  {100, ControlKind::CC, 0, 64, 127},
                                  {7000, ControlKind::CC, 0, 64, 0}});
    const auto empty = songSession({});
    model::EditTxn t(empty, 2);
    const auto id = addItem(t, empty.items.begin()->value->track, played, 1, 2, 3);
    const auto session = t.commit().value();
    const model::Item& item = *session.items.find(id);
    const model::Take& take = *session.takes.find(*item.activeTake);
    midi::Sequence heard;
    heard.ppq = 960;
    detail::heardMidi(session, item, take, played, 0, heard);
    heard.canonicalize();
    const std::vector<midi::Control> want{{0, ControlKind::CC, 0, 64, 127},
                                          {0, ControlKind::PitchBend, 0, 0, 100},
                                          {2 * 960, ControlKind::CC, 0, 64, 0}};
    CHECK((heard.controls == want));

    // Consolidated, a pedal that goes on through a split stays down, however the items are named.
    const auto whole = songSession(
        {.controls = {{100, ControlKind::CC, 0, 64, 127}, {7000, ControlKind::CC, 0, 64, 0}}});
    for (const bool backwards : {false, true}) {
        model::EditTxn u(whole, 2);
        const auto parts = model::splitItem(u, onlyItem(whole), 3).value();
        const auto pieces = u.commit().value();
        model::EditTxn v(pieces, 3);
        std::vector<model::Id> ids{parts.first, parts.second};
        if (backwards) std::swap(ids[0], ids[1]);
        REQUIRE(detail::mergeMidi(pieces, v, ids).ok());
        checkAlike(v.commit().value(), whole, 0);
    }
}

TEST_CASE("a take with an instrument of its own keeps its controllers from the track's") {
    Song song;
    song.where = Where::Take;
    song.notes = {{0, 3000, 0, 60, 100, 0}};
    song.controls = {{0, ControlKind::CC, 0, 64, 127}, {960, ControlKind::PitchBend, 0, 0, 900}};
    const auto alone = songSession(song);
    model::EditTxn t(alone, 2);
    const model::Id track = alone.items.begin()->value->track;
    engine_fixture::addFx(t, track, engine_fixture::fxOf("com.suppleaudio.test.midi-state"));
    const auto both = t.commit().value();
    checkAlike(both, alone, 0);
}
