// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// An edit behind the playhead of what a playing song holds (docs/specs/midi.md, "Starting in the
// middle"): from there it sounds as an offline render of the edited song. The state instrument
// sounds the keys and the controllers it holds, so one left where the song no longer has it is
// heard.
#include <random>

#include "playback/chase_fixture.h"

namespace {

using namespace chase_fixture;
using Kind = midi::ControlKind;

// The edit comes at beat 2 (becomes).
std::vector<midi::Control> performed() {
    return {{100, Kind::CC, 0, 7, 70},
            {200, Kind::CC, 0, 0, 2},
            {200, Kind::ProgramChange, 0, 0, 5},
            {300, Kind::CC, 0, 1, 90},
            {480, Kind::CC, 0, 64, 127},
            {600, Kind::PitchBend, 0, 0, 2048},
            {700, Kind::ChannelPressure, 1, 0, 50},
            {6000, Kind::CC, 0, 64, 0},
            {6000, Kind::PitchBend, 0, 0, 0}};
}

Song edited(std::vector<midi::Control> controls, Where where, double rate = 1) {
    return {
        .notes = {{0, 11000, 0, 60, 100, 0}, {960, 480, 0, 64, 80, 0}, {5000, 960, 0, 67, 90, 0}},
        .controls = std::move(controls),
        .rate = rate,
        .where = where};
}

struct Change {
    const char* name;
    void (*make)(std::vector<midi::Control>&);
    bool back = true;  // a parameter that is no longer set has no rest to go to
};
const Change kChanges[] = {
    {"the pedal is gone",
     [](auto& c) { std::erase_if(c, [](const midi::Control& x) { return x.number == 64; }); }},
    {"the bend is shorter", [](auto& c) { c[8].tick = 1000; }},
    {"the wheel stands elsewhere", [](auto& c) { c[3].value = 30; }},
    {"another program of another bank", [](auto& c) { c[1].value = 3, c[2].value = 9; }},
    {"the same program of another bank", [](auto& c) { c[1].value = 3; }},
    {"a parameter is set",
     [](auto& c) {
         c.push_back({800, Kind::CC, 0, 101, 0});
         c.push_back({800, Kind::CC, 0, 100, 0});
         c.push_back({801, Kind::CC, 0, 6, 12});
     },
     false},
    {"all are reset", [](auto& c) { c.push_back({900, Kind::CC, 0, 121, 0}); }},
    {"nothing", [](auto&) {}},
};

// The item of `session` as a clip of `length` beats, and its launch.
std::pair<model::Session, LaunchRequest> asClip(const model::Session& session, double length) {
    model::EditTxn t(session, session.version + 1);
    const auto& item = *session.items.begin();
    model::Clip clip;
    clip.track = item.value->track;
    clip.scene = t.create(model::Scene{"A", "", 0});
    clip.length = length;
    clip.takes = item.value->takes;
    clip.activeTake = item.value->activeTake;
    t.remove<model::Item>(item.id);
    const Id made = t.create(clip);
    return {requireValue(t.commit()), LaunchRequest{.track = clip.track, .clip = made}};
}

}  // namespace

TEST_CASE("an edited controller stands where the song has it from the edit on") {
    for (const Where where :
         {Where::Track, Where::Take, Where::LateTake, Where::Sent, Where::Relayed, Where::Waiting})
        for (const Change& change : kChanges) {
            CAPTURE(int(where));
            INFO(std::string(change.name));
            auto controls = performed();
            const auto one = songSession(edited(controls, where));
            change.make(controls);
            const auto other = songSession(edited(controls, where));
            becomes(one, other);
            if (change.back) becomes(other, one);
        }
}

TEST_CASE("any edit of a song's controllers leaves each where the song has it") {
    for (unsigned seed = 0; seed < 40; ++seed) {
        CAPTURE(seed);
        std::mt19937 random(seed);
        const auto within = [&](int from, int to) {
            return from + static_cast<int>(random() % static_cast<unsigned>(to - from));
        };
        const auto any = [&] {
            midi::Control c{within(20, 6000), Kind::CC, std::uint8_t(within(0, 2)), 0,
                            within(0, 128)};
            constexpr std::array<int, 11> kNumbers{0, 1, 6, 7, 11, 32, 38, 64, 66, 67, 121};
            c.number = std::uint8_t(kNumbers[random() % kNumbers.size()]);
            const int kind = within(0, 8);
            if (kind == 0) c.kind = Kind::ProgramChange;
            if (kind == 1) c.kind = Kind::ChannelPressure;
            if (kind == 2) c.kind = Kind::PitchBend, c.value = within(-8192, 8192);
            if (c.kind != Kind::CC) c.number = 0;
            return c;
        };
        // What has no rest is set from the start, so that an edit can't leave it unset, and no
        // other parameter is selected later. The first data entry sets none.
        std::vector<midi::Control> controls;
        for (const std::uint8_t channel : {std::uint8_t(0), std::uint8_t(1)}) {
            std::int64_t at = 0;
            for (const int number : {6, 0, 32, 7, 99, 98, 6, 38, 101, 100, 6, 38})
                controls.push_back({at++, Kind::CC, channel, std::uint8_t(number), number % 5});
            controls.push_back({at, Kind::ProgramChange, channel, 0, 5});
        }
        const std::size_t fixed = controls.size();
        while (controls.size() < fixed + 24) controls.push_back(any());
        const Where where = std::array{Where::Track, Where::Take, Where::LateTake, Where::Sent,
                                       Where::Waiting}[seed % 5];
        const double rate = seed % 3 ? 1.0 : 1.25;
        const auto one = songSession(edited(controls, where, rate));
        for (int edits = within(1, 5); edits-- > 0;) {
            const auto at = fixed + std::size_t(within(0, int(controls.size() - fixed)));
            switch (within(0, 3)) {
                case 0:
                    controls[at] = any();
                    break;
                case 1:
                    controls.push_back(any());
                    break;
                default:
                    controls.erase(controls.begin() + std::ptrdiff_t(at));
            }
        }
        const auto other = songSession(edited(controls, where, rate));
        becomes(one, other);
        becomes(other, one);
    }
}

TEST_CASE("an edited controller stands where the song has it under a master playrate") {
    for (const Where where : {Where::Track, Where::Take, Where::LateTake, Where::Sent})
        for (const std::size_t change : {0u, 1u, 3u}) {
            CAPTURE(int(where));
            INFO(std::string(kChanges[change].name));
            auto controls = performed();
            const auto one = songSession(edited(controls, where, 1.25));
            kChanges[change].make(controls);
            const auto other = songSession(edited(controls, where, 1.25));
            becomes(one, other);
            becomes(other, one);
        }
}

TEST_CASE("an item that is moved away or deleted takes its pedals and wheels along") {
    // On a track that plays another item under it, whose volume stays.
    for (const Where where : {Where::Track, Where::Sent, Where::Relayed}) {
        CAPTURE(int(where));
        auto controls = performed();
        std::erase_if(controls, [](const midi::Control& c) {
            return c.number == 7 || c.number == 0 || c.kind == Kind::ProgramChange;
        });
        const auto alone = songSession(edited({{100, Kind::CC, 0, 7, 70}}, where));
        model::EditTxn t(alone, alone.version + 1);
        model::MidiSource source;
        source.sequence.ppq = 960;
        source.sequence.length = 12 * 960;
        source.sequence.controls = controls;
        model::Take take;
        take.source = t.create(source);
        model::Item item;
        item.track = alone.items.begin()->value->track;
        item.length = 12;
        item.takes = {t.create(take)};
        item.activeTake = item.takes.front();
        const Id pedals = t.create(item);
        const auto both = requireValue(t.commit());
        becomes(both, alone);
        becomes(alone, both);
        model::EditTxn moves(both, both.version + 1);
        moves.modify<model::Item>(pedals, [](model::Item& x) { x.position = 4; });
        becomes(both, requireValue(moves.commit()));
    }
}

TEST_CASE("an edited controller of a playing clip stands where the clip has it") {
    // Clips of three quarters of a second and of a second and a half: the edit comes in the second
    // pass, whose pedal is still down from the first, and within the first.
    for (const double length : {1.5, 3.0})
        for (const bool ownInstrument : {false, true}) {
            CAPTURE(length);
            CAPTURE(ownInstrument);
            const auto clipped = [&](bool pedalled) {
                std::vector<midi::Control> controls = {{200, Kind::CC, 0, 1, pedalled ? 90 : 20}};
                if (pedalled) {
                    controls.push_back({1000, Kind::CC, 0, 64, 127});
                    controls.push_back({1100, Kind::PitchBend, 0, 0, 2048});
                }
                return asClip(
                    songSession(edited(controls, ownInstrument ? Where::Take : Where::Track)),
                    length);
            };
            const auto [with, launch] = clipped(true);
            const auto [without, same] = clipped(false);
            REQUIRE(launch.clip == same.clip);
            becomes(with, without, 2, &launch);
            becomes(without, with, 2, &launch);
        }
}

TEST_CASE("an edit elsewhere leaves what a clip before the playing one has moved") {
    // The first clip turns the volume down, which has no rest to go back to, and the second leaves
    // it as it is.
    for (const Where where : {Where::Track, Where::Sent}) {
        CAPTURE(int(where));
        const auto song = songSession(edited({}, where));
        model::EditTxn t(song, song.version + 1);
        const Id track = song.items.begin()->value->track;
        const Id take = *song.items.begin()->value->activeTake;
        t.remove<model::Item>(song.items.begin()->id);
        t.remove<model::Take>(take);
        std::vector<Id> clips;
        for (const int volume : {90, 0}) {
            model::MidiSource source;
            source.sequence.ppq = 960;
            source.sequence.length = 1920;
            source.sequence.notes = {{0, 1900, 0, std::uint8_t(60 + volume / 10), 100, 0}};
            if (volume) source.sequence.controls = {{200, Kind::CC, 0, 7, volume}};
            model::Take played;
            played.source = t.create(source);
            model::Clip clip;
            clip.track = track;
            clip.scene = t.create(model::Scene{"A", "", int(clips.size())});
            clip.length = 2;
            clip.takes = {t.create(played)};
            clip.activeTake = clip.takes.front();
            clips.push_back(t.create(clip));
        }
        const auto was = requireValue(t.commit());
        model::EditTxn elsewhere(was, was.version + 1);
        engine_fixture::addFx(elsewhere, engine_fixture::addChannel(elsewhere),
                              engine_fixture::fxOf("com.suppleaudio.test.gain", false));
        const auto is = requireValue(elsewhere.commit());
        for (const auto& options : {kInCallback, EngineOptions{.renderBlock = 64, .workers = 0}}) {
            INFO(std::string(nameOf(options)));
            std::vector<float> heard[2];
            for (const bool edits : {false, true}) {
                Playing live(was, options, 64, 3 * 48000);
                const auto launch = [&](Id clip) {
                    const LaunchRequest request{.track = track, .clip = clip};
                    REQUIRE(live.engine.launch({&request, 1}, model::LaunchQuantize::None));
                };
                launch(clips[0]);
                live.engine.play();
                live.run(48000);
                launch(clips[1]);
                live.run(24000);
                if (edits) REQUIRE(live.engine.load(is));
                if (edits) REQUIRE(live.engine.awaitPlan());
                live.run(48000);
                heard[edits] = live.backend.capture().channels[1];
            }
            // The volume of the first clip, long after it.
            for (const auto& side : heard)
                CHECK(std::all_of(side.begin() + 90000, side.begin() + 115000,
                                  [&](float x) { return x != 0 && x == heard[0][90000]; }));
        }
    }
}

TEST_CASE("a held note that an edit ends before the playhead ends at once") {
    // It is made shorter, it is deleted, or its item ends before it. The note after it plays.
    using Notes = std::vector<midi::Note>;
    const Notes played = {
        {0, 11000, 0, 60, 100, 0}, {960, 6000, 0, 64, 80, 0}, {5000, 960, 0, 67, 90, 0}};
    Notes shorter = played, deleted = played;
    shorter[1].length = 480;
    deleted.erase(deleted.begin() + 1);
    for (const Where where :
         {Where::Track, Where::Take, Where::LateTake, Where::Sent, Where::Relayed, Where::Waiting})
        for (const double rate : {1.0, 1.25}) {
            CAPTURE(int(where));
            CAPTURE(rate);
            const auto song = [&](const Notes& notes, double length = 12) {
                return songSession(
                    {.notes = notes, .length = length, .rate = rate, .where = where});
            };
            const auto item = song(played);
            becomes(item, song(shorter), 1);
            becomes(item, song(deleted), 1);
            becomes(item, song(played, 1.5), 1);
            const auto [clip, launch] = asClip(item, 12);
            for (const Notes& notes : {shorter, deleted}) {
                CAPTURE(notes.size());
                INFO("a clip");
                becomes(clip, asClip(song(notes), 12).first, 1, &launch);
            }
        }
}
