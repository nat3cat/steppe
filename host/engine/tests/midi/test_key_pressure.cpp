// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A key's pressure belongs to a note (docs/specs/midi.md, "A key's pressure"): it reaches the note
// that begins with it, not one that begins when its own ends. The fixture's state instrument sounds
// each note by its key, velocity and pressure.
#include <span>

#include "playback/chase_fixture.h"

namespace {

using namespace chase_fixture;
using Kind = midi::ControlKind;

// What the state instrument sounds for one note on the first channel.
float level(int key, int velocity, int pressure) {
    return static_cast<float>(std::ldexp((key + 1) * (velocity + 2 * pressure) + 1000, -26));
}

Song touchedSong() {
    Song song;
    // Three notes of one key without a gap, pressed as each begins but the last, and a longer note
    // pressed as the second of them begins.
    song.notes = {{960, 960, 0, 60, 100, 0},
                  {1920, 960, 0, 60, 90, 0},
                  {2880, 960, 0, 60, 80, 0},
                  {0, 3840, 0, 67, 10, 0}};
    song.controls = {{960, Kind::PolyPressure, 0, 60, 70},
                     {1500, Kind::PolyPressure, 0, 60, 30},
                     {1920, Kind::PolyPressure, 0, 60, 50},
                     {1920, Kind::PolyPressure, 0, 67, 5}};
    return song;
}

float touchedLevel(std::int64_t frame) {
    const auto beat = frame / 24000;
    const float above = level(67, 10, beat < 2 ? 0 : 5);
    if (beat < 1) return above;
    if (beat < 2) return above + level(60, 100, frame < 37500 ? 70 : 30);
    if (beat < 3) return above + level(60, 90, 50);
    return beat < 4 ? above + level(60, 80, 0) : 0;
}

}  // namespace

TEST_CASE("a key's pressure at its note's start reaches the note") {
    for (const Where where :
         {Where::Track, Where::Take, Where::LateTake, Where::Sent, Where::Waiting}) {
        CAPTURE(int(where));
        Song song = touchedSong();
        song.where = where;
        const auto session = songSession(song);
        const auto offline = rendered(session, 0, 2.5);
        const auto& left = offline.audio.channels[0];
        // A take's effects run ahead of their track, so what they delay is missing where the song
        // starts.
        const std::int64_t late = where == Where::LateTake ? 64 : 0;
        std::int64_t first = -1;
        for (std::int64_t t = late; first < 0 && t < 5 * 24000; ++t)
            if (left[std::size_t(t)] != touchedLevel(t)) first = t;
        CHECK(first == -1);
        for (const auto& options : {kInCallback, EngineOptions{.renderBlock = 64, .workers = 0}}) {
            CAPTURE(nameOf(options));
            Playing live(session, options, 64, 130000);
            live.engine.play();
            live.run(120000 + 4096);
            live.heard(live.engine.outputLatency(), offline, 5 * 24000 - 4096);
        }
        // At another playrate the frames differ, not what sounds there.
        song.rate = 1.25;
        const auto fast = rendered(songSession(song), 0, 2.5).audio.channels[0];
        std::vector<float> kinds;
        for (const float x : std::span(fast).subspan(std::size_t(late)))
            if (kinds.empty() || kinds.back() != x) kinds.push_back(x);
        std::vector<float> expected;
        for (std::int64_t t = 0; t < 5 * 24000; ++t)
            if (expected.empty() || expected.back() != touchedLevel(t))
                expected.push_back(touchedLevel(t));
        CHECK(kinds == expected);
    }
}

TEST_CASE("a played key's pressure stays with its note within a frame") {
    model::EditTxn t(songSession({.length = 0.5}), 2);
    Id track;
    for (const auto& e : t.preview().tracks)
        if (e.id != model::kMaster) track = e.id;
    model::Route in;
    in.from.midiDevice = "key";
    in.to.track = track;
    in.midi = model::MidiRouting{};
    const Id route = t.create(in);
    t.modify<model::Track>(track, [&](model::Track& x) {
        x.record.input = route;
        x.record.armed = true;
        x.record.monitor = model::Monitor::On;
    });
    const auto session = requireValue(t.commit());
    // Struck and pressed at once; pressed, let go and struck again at once.
    const std::vector<std::array<int, 4>> keys{{1000, 0x90, 60, 100}, {1000, 0xa0, 60, 70},
                                               {5000, 0xa0, 60, 99},  {5000, 0x80, 60, 0},
                                               {5000, 0x90, 60, 90},  {9000, 0x80, 60, 0}};
    for (const auto& options : {kInCallback, EngineOptions{.renderBlock = 64, .workers = 0}}) {
        CAPTURE(nameOf(options));
        InstancePool pool = makePool();
        MediaCache media;
        DummyBackend backend(keyboard(keys, 12000));
        Engine engine(pool, media, withoutDeviceFades(options));
        REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 64, .midiInputs = true}));
        REQUIRE(engine.load(session));
        REQUIRE(engine.awaitPlan());
        runCycles(engine, backend, options, 12000 / 64, 64);
        std::vector<float> heard;
        for (const float x : backend.capture().channels[0])
            if (heard.empty() || heard.back() != x) heard.push_back(x);
        CHECK(heard == std::vector<float>{0, level(60, 100, 70), level(60, 90, 0), 0});
    }
}
