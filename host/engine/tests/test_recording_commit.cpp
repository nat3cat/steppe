// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Where a stopped recording goes: into the project, or kept for recovery.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include "app_rig.h"

using namespace app_test;

TEST_CASE_FIXTURE(AppRig, "a MIDI recording whose track was removed is kept and can be recovered") {
    run("track.add", R"({"name":"Keys"})");
    run("track.add", R"({"name":"Other"})");
    run("track.set", R"({"track":"tr_1","armed":true,"record_midi":"*"})");
    REQUIRE(app->save("song/song.json"));
    DummyBackend backend(
        {.mode = DummyBackend::Mode::Manual,
         .midiPorts = {"Keys"},
         .midi = [](std::vector<MidiInputEvent>& out, std::uint32_t, std::int64_t frame) {
             if (frame != 4800 && frame != 9600) return;
             out.push_back(
                 {.size = 3, .bytes = {std::uint8_t(frame == 4800 ? 0x90 : 0x80), 60, 100}});
         }});
    REQUIRE(app->startEngine(backend, {.sampleRate = 48000, .blockSize = 480, .midiInputs = true},
                             {.anticipative = false}));
    run("transport.record");
    backend.run(50);
    app->tick();
    run("track.remove", R"({"track":"tr_1"})");
    backend.run(10);
    app->tick();
    const auto stopped = run("transport.stop");
    app->stopEngine();
    const auto& recorded = stopped.find("recorded")->asArray();
    REQUIRE(recorded.size() == 1);
    const auto& warning = recorded[0].find("warnings")->asArray()[0];
    CHECK(warning.find("code")->asString() == "record.track_removed");
    CHECK(app->head().midi.empty());

    const fs::path journal = app->recordDir() / "Keys-1.midi.jsonl";
    REQUIRE(app->save("song/song.json"));
    REQUIRE(fs::exists(journal));  // the only copy of the performance
    run("project.recover", R"({"files":["rec/Keys-1.midi.jsonl"],"track":"tr_2"})");
    REQUIRE(app->head().midi.size() == 1);
    CHECK(app->head().midi.begin()->value->sequence.notes.size() == 1);
    REQUIRE(app->save("song/song.json"));
    CHECK_FALSE(fs::exists(journal));  // the project holds it now
}
