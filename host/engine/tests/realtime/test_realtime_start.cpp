// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Playing from the middle of the song (docs/specs/midi.md, "Starting in the middle"): whatever
// takes the transport there, what is heard is the offline render from there. The state instrument
// sounds the notes and the controllers it holds.
#include "engine_fixture.h"
#include "playback/chase_fixture.h"

namespace {

using namespace chase_fixture;

// Long notes, ones that begin and end around every place used below, a bend and a pedal that is
// still down where the loop ends, and nothing of it where the loop begins.
Song longSong() {
    Song song;
    song.notes = {{0, 10000, 0, 48, 100, 0},  {1920, 5760, 0, 60, 90, 0},
                  {2400, 2400, 1, 64, 80, 0}, {3840, 480, 0, 67, 70, 0},
                  {4320, 4800, 0, 72, 60, 0}, {5000, 100, 0, 74, 50, 0},
                  {6000, 4000, 1, 55, 110, 0}};
    song.controls = {{100, midi::ControlKind::CC, 0, 1, 90},
                     {200, midi::ControlKind::ProgramChange, 0, 0, 12},
                     {2100, midi::ControlKind::CC, 1, 11, 60},
                     {2600, midi::ControlKind::PitchBend, 0, 0, 2048},
                     {4000, midi::ControlKind::CC, 0, 64, 127},
                     {4100, midi::ControlKind::ChannelPressure, 1, 0, 33},
                     {5500, midi::ControlKind::PitchBend, 0, 0, -512}};
    return song;
}

// `session` with one more channel; `played`: the keyboard is heard through it, so that the callback
// runs it and the renderer the rest.
model::Session withChannel(const model::Session& session, bool played) {
    model::EditTxn t(session, session.version + 1);
    model::Track track;
    track.name = "More";
    track.parent = model::kMaster;
    if (played) track.record.armed = true, track.record.monitor = model::Monitor::On;
    const model::Id id = t.create(track);
    t.modify<model::Track>(model::kMaster, [&](auto& master) { master.children.push_back(id); });
    if (played) {
        model::Route in;
        in.from.midiDevice = "key";
        in.to.track = id;
        in.midi = model::MidiRouting{};
        const model::Id route = t.create(in);
        t.modify<model::Track>(id, [&](auto& of) { of.record.input = route; });
    }
    return t.commit().value();
}

}  // namespace

TEST_CASE("playing from the middle of the song sounds as an offline render from there" *
          doctest::description("rt")) {
    constexpr std::int64_t kEach = 14000;
    for (const Where where :
         {Where::Track, Where::Take, Where::LateTake, Where::Sent, Where::Waiting})
        for (const double rate : {1.0, 1.25}) {
            Song song = longSong();
            song.where = where;
            song.rate = rate;
            const auto session = songSession(song);
            for (const EngineOptions& options : kBothExecutors)
                for (const std::uint32_t block : {256u, 333u}) {
                    CAPTURE(int(where));
                    CAPTURE(rate);
                    CAPTURE(block);
                    CAPTURE(options.workers);
                    INFO(nameOf(options));
                    Playing live(session, options, block, 8 * kEach);
                    const auto playsFrom = [&](double seconds) {
                        live.run(kEach);
                        const auto want = rendered(session, seconds, seconds + 1, block);
                        for (const auto& side : want.audio.channels) CHECK(side[64] != 0.f);
                        live.heard(live.began(), want, kEach - 1000);
                    };
                    live.engine.seek(1.3);  // stopped
                    live.engine.play();
                    playsFrom(1.3);
                    live.engine.seek(2.45);  // playing
                    playsFrom(2.45);
                    live.engine.pause();
                    live.run(3000);
                    if (rate == 1.0) {  // resumed, where it stopped
                        const double stopped = double(live.engine.transport().sample) / 48000;
                        CHECK(stopped > 2.6);
                        live.engine.play();
                        playsFrom(stopped);
                    }
                    CHECK(live.engine.processErrors() == 0);
                    live.engine.stop();
                }
        }
}

TEST_CASE("each pass of a loop in the middle of the song sounds as a start there" *
          doctest::description("rt")) {
    // 1.3 s to 2.2 s: notes held into the loop and across its end, a bend it moves, a pedal and a
    // pressure it leaves on, and a program that only plays before it.
    constexpr std::int64_t kFrom = 62400, kLength = 43200, kPasses = 3;
    for (const Where where :
         {Where::Track, Where::Take, Where::LateTake, Where::Sent, Where::Waiting}) {
        Song song = longSong();
        song.where = where;
        const auto session = songSession(song);
        const auto start = rendered(session, 0, 2.2);
        const auto pass = rendered(session, 1.3, 2.2);
        for (const EngineOptions& options : kBothExecutors)
            for (const std::uint32_t block : {256u, 333u}) {
                CAPTURE(int(where));
                CAPTURE(block);
                CAPTURE(options.workers);
                INFO(nameOf(options));
                const std::int64_t frames = kFrom + (kPasses + 1) * kLength;
                Playing live(session, options, block, frames + 4096);
                live.engine.setLoop(1.3, 2.2, true);
                live.engine.play();
                live.run(frames);
                // A channel that waits for another wraps with the transport, that much before its
                // pass has been heard to the end.
                const std::int64_t behind = live.engine.outputLatency();
                CHECK(behind == (where == Where::Waiting ? 64 : 0));
                live.heard(behind, start, kFrom + kLength - behind);
                // The look-ahead of a take with latency brings what its loop holds on time from the
                // second pass on; the first render of a take begins that much late.
                const std::int64_t late = where == Where::LateTake ? 64 : 0;
                for (std::int64_t k = 1; k <= kPasses; ++k)
                    live.heard(behind + kFrom + k * kLength + late, pass, kLength - late - behind,
                               late);
                CHECK(live.engine.processErrors() == 0);
                live.engine.stop();
            }
    }
}

TEST_CASE("under a playrate each pass of a loop in the middle of the song starts there" *
          doctest::description("rt")) {
    // The loop is a whole number of frames long at this rate, and wraps inside blocks.
    for (const Where where :
         {Where::Track, Where::Take, Where::LateTake, Where::Sent, Where::Waiting}) {
        Song song = longSong();
        song.where = where;
        song.rate = 1.25;
        const auto session = songSession(song);
        const auto pass = rendered(session, 1.3, 2.2);
        constexpr std::int64_t kLength = 34560;  // 43200 / 1.25
        for (const EngineOptions& options : kBothExecutors) {
            CAPTURE(int(where));
            CAPTURE(options.workers);
            INFO(nameOf(options));
            Playing live(session, options, 256, 6 * kLength);
            live.engine.setLoop(1.3, 2.2, true);
            live.engine.seek(1.3);
            live.engine.play();
            live.run(4 * kLength);
            const std::int64_t at = live.began();
            const std::int64_t late = where == Where::LateTake ? 64 : 0;
            for (std::int64_t k = 0; k < 3; ++k)
                live.heard(at + k * kLength + late, pass, kLength - late, late);
            CHECK(live.engine.processErrors() == 0);
            live.engine.stop();
        }
    }
}

TEST_CASE("a count-in in the middle of the song is silent, and the song begins after it" *
          doctest::description("rt")) {
    const auto session = songSession(longSong());
    const auto want = rendered(session, 1.3, 2.3);
    for (const EngineOptions& options : kBothExecutors) {
        CAPTURE(options.workers);
        INFO(nameOf(options));
        Playing live(session, options, 333, 60000);
        live.engine.setMetronome(false, 0.0);
        live.engine.seek(1.3);
        live.engine.playCountIn(20000, 24000, 4);
        live.run(40000);
        const std::int64_t at = live.began();
        CHECK(at >= 20000);
        // (The clicks are the device's, on both sides; the instrument holds what it holds.)
        live.heard(at + 4000, want, 14000, 4000);
        live.engine.stop();
    }
}

TEST_CASE("an edit during a count-in leaves the song to begin after it" *
          doctest::description("rt")) {
    // The song is rendered ahead while the count is heard, and what an edit makes of it takes over
    // some way in. It is not taken before the song has come there.
    for (const double rate : {1.0, 1.25})
        for (const bool played : {false, true}) {
            Song song = longSong();
            song.rate = rate;
            const auto session = withChannel(songSession(song), played);
            const auto want = rendered(session, 1.3, 2.3);
            for (const EngineOptions& options : kBothExecutors) {
                CAPTURE(rate);
                CAPTURE(played);
                CAPTURE(options.workers);
                INFO(nameOf(options));
                Playing live(session, options, 333, 60000);
                live.engine.setMetronome(false, 0.0);
                live.engine.seek(1.3);
                live.engine.playCountIn(20000, 24000, 4);
                live.run(8000);
                if (options.anticipative) engine_fixture::settle(live.engine);
                REQUIRE(live.engine.load(withChannel(session, false)));
                // (Under a playrate the plan has its place, which the renderer may not reach yet.)
                if (rate == 1.0) REQUIRE(live.engine.awaitPlan());
                if (options.anticipative)
                    CHECK(EngineTestAccess::latestPlan(live.engine).split == played);
                live.run(32000);
                const std::int64_t at = live.began();
                CHECK(at >= 20000);
                live.heard(at + 4000, want, 10000, 4000);
                CHECK(live.engine.processErrors() == 0);
                live.engine.stop();
            }
        }
}

TEST_CASE("a track that comes in while playing starts there, and one that plays on starts nothing" *
          doctest::description("rt")) {
    const auto empty = model::Session::create(model::Project::linear());
    for (const Where where : {Where::Track, Where::Take}) {
        Song song = longSong();
        song.where = where;
        const auto session = songSession(song);
        const auto want = rendered(session, 0, 3);
        for (const EngineOptions& options : kBothExecutors) {
            CAPTURE(int(where));
            CAPTURE(options.workers);
            INFO(nameOf(options));
            Playing live(empty, options, 256, 144000);
            live.engine.play();
            live.run(50000);
            live.load(session);
            live.run(30000);
            // The same song in a new plan.
            live.load(engine_fixture::recompiled(session));
            live.run(20000);
            live.engine.stop();
            const auto& got = live.backend.capture().channels[0];
            std::int64_t in = 0;
            while (in < live.asked && got[std::size_t(in)] == 0.f) ++in;
            CHECK(in >= 49000);
            REQUIRE(in < 79000);
            // The step that its coming in makes is taken off over 3 ms; what it plays is the
            // song's.
            const std::int64_t clear = in + 144;
            live.heard(clear, want, live.asked - 1000 - clear, clear);
        }
    }
}

TEST_CASE("a bridged instrument hears a start in the middle as one in the process does" *
          doctest::description("rt")) {
    host::setBridgeExecutable(BRIDGE_PATH);
    Song song = longSong();
    const auto want = rendered(songSession(song), 1.3, 2.3);
    song.isolation = model::Isolation::Dedicated;
    const auto session = songSession(song);
    const auto bridged = rendered(session, 1.3, 2.3);
    for (std::size_t side = 0; side < 2; ++side)
        CHECK((bridged.audio.channels[side] == want.audio.channels[side]));
}
