// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A take's or a clip's own instrument plays its notes and controllers, and the track's instrument
// everything else (docs/specs/midi.md).
#include "launcher/clip_player_support.h"
#include "playback/chase_fixture.h"

namespace {

using namespace chase_fixture;
constexpr const char* kState = "com.suppleaudio.test.midi-state";

Song controlled(Where where) {
    Song song{.length = 4, .where = where};
    song.controls = {{100, midi::ControlKind::CC, 0, 1, 40},
                     {1000, midi::ControlKind::PitchBend, 0, 0, 900}};
    song.notes = {{480, 960, 0, 60, 100, 0}};
    return song;
}

}  // namespace

TEST_CASE("a take's controllers go to its own instrument alone") {
    const model::Session alone = songSession(controlled(Where::Take));
    model::EditTxn t(alone, 1);
    engine_fixture::addFx(t, alone.items.begin()->value->track, engine_fixture::fxOf(kState));
    const model::Session both = t.commit().value();
    const OfflineResult one = rendered(alone, 0, 2), two = rendered(both, 0, 2);
    CHECK(one.audio.channels[1][30000] != 0);
    CHECK(one.audio.channels == two.audio.channels);
}

TEST_CASE("a send hears the controllers of a take with an instrument of its own") {
    const model::Session sent = songSession(controlled(Where::Sent));
    const OfflineResult want = rendered(sent, 0, 2);
    CHECK(want.audio.channels[1][30000] != 0);
    model::EditTxn t(sent, 1);
    const Id own = t.create(engine_fixture::fxOf(kState));
    t.modify<model::Take>(*sent.items.begin()->value->activeTake,
                          [&](model::Take& x) { x.chain = {own}; });
    // Both instruments sound the same.
    const OfflineResult both = rendered(t.commit().value(), 0, 2);
    for (std::size_t side = 0; side < 2; ++side)
        for (std::size_t i = 0; i < want.audio.frames(); ++i)
            REQUIRE(both.audio.channels[side][i] == 2 * want.audio.channels[side][i]);
}

TEST_CASE("a clip with its own instrument leaves the arrangement's notes to the track's") {
    using namespace clip_player_test;
    clip_player_test::Project p;
    p.run("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.midi-state"})");
    p.run("item.add", R"({"track": "tr_1", "position": 0, "notation": "1: C4:w"})");
    p.run("clip.add", R"({"track": "tr_1", "scene": "sc_1", "notation": "1: E4:w"})");
    p.run("fx.add", R"({"take": "tk_2", "plugin": "com.suppleaudio.test.midi-state"})");
    const auto plain = arrangement(p, 2);
    CHECK(plain[1000] != 0);
    // Launched at the arrangement's end: until then nothing is different.
    const auto launched = replay(p, 2, {launch(4 * kBeat, "cl_1")});
    CHECK(std::equal(plain.begin(), plain.begin() + 3 * kBeat, launched.begin()));
}
