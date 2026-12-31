// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// project.recover: recordings a crash left out of the session.
#include <doctest/doctest.h>
#include <supple/audio/audio_file.h>
#include <supple/base/files.h>
#include <supple/engine/app.h>
#include <supple/test/result.h>

#include <filesystem>
#include <fstream>

#include "app_rig.h"

using namespace supple;
using namespace supple::engine;
using namespace engine_fixture;
namespace fs = std::filesystem;
using namespace app_test;

TEST_CASE_FIXTURE(AppRig, "recordings a crash left out are listed and recovered in place, whole") {
    // Record a take for real (the Recorder writes the sidecar), then lose it
    // the way a crash before saving would: undo, save, reopen.
    run("batch", R"({"steps": [
        {"command": "track.add", "args": {"name": "Vocal"}, "as": "v"},
        {"command": "track.set", "args": {"track": "${v.track}", "armed": true, "record_input": [1]}}]})");
    run("project.save", R"({"path": "song.json"})");
    DummyBackend backend(
        {.mode = DummyBackend::Mode::Manual,
         .input = [](float* const* in, std::uint32_t channels, std::uint32_t n, std::int64_t) {
             for (std::uint32_t c = 0; c < channels; ++c)
                 for (std::uint32_t i = 0; i < n; ++i) in[c][i] = 0.5f;
         }});
    REQUIRE(app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256, .inputs = 2},
                             {.anticipative = false})
                .ok());
    run("transport.seek", R"({"seconds": 0.5})");
    run("transport.record");
    // While it records, its file is not offered.
    backend.run(19);
    CHECK(run("project.recoverable")["recordings"].size() == 0);
    backend.run(38);
    auto stopped = run("transport.stop");
    app->stopEngine();
    REQUIRE(stopped["recorded"].size() == 1);
    const json::Value take = stopped["recorded"].at(0);
    const model::Session recorded = app->head();
    REQUIRE(recorded.items.size() == 1);
    const model::Item original = *recorded.items.begin()->value;
    CHECK(run("project.get")["recoverable"].asInt() == 0);
    run("history.undo");
    CHECK(run("project.get")["recoverable"].asInt() == 0);  // redo still has it
    run("project.save");
    auto opened = run("project.open", R"({"path": "song.json"})");
    CHECK(opened["recoverable"].asInt() == 1);

    auto list = run("project.recoverable");
    REQUIRE(list["recordings"].size() == 1);
    const json::Value& rec = list["recordings"].at(0);
    CHECK(rec.find("file")->asString() == "rec/Vocal-1.wav");
    CHECK(rec.find("track")->asString() == "tr_1");
    CHECK(rec.find("channels")->asInt() == 1);
    CHECK(rec.find("seconds")->asDouble() == doctest::Approx(take.find("seconds")->asDouble()));

    const auto bad = refusal("project.recover", R"({"files": ["rec/Other-1.wav"]})");
    CHECK(bad.code == "recover.unknown_file");
    CHECK(bad.path == "/args/files/0");

    auto recovered = run("project.recover", R"({"files": ["rec/Vocal-1.wav"]})");
    REQUIRE(recovered["recovered"].size() == 1);
    const model::Session s = app->head();
    REQUIRE(s.items.size() == 1);
    const model::Item& back = *s.items.begin()->value;
    CHECK(back.track == original.track);
    CHECK(back.position == doctest::Approx(original.position));
    CHECK(back.length == doctest::Approx(original.length));
    CHECK(run("project.recoverable")["recordings"].size() == 0);
    auto nothing = requireError(d.execute({"project.recover", j("{}"), kTest}));
    CHECK(nothing.code == "recover.nothing");
    // One undo step.
    run("history.undo");
    CHECK(app->head().items.size() == 0);
}

TEST_CASE_FIXTURE(AppRig, "recovering a crashed recording repairs its header and plays all of it") {
    setupFixture(*app, d, "recording_interrupted");  // tr_1 + rec/Vocal-1.wav: 1 s at 1 s
    const fs::path file = app->recordDir() / "Vocal-1.wav";
    // As the crash left it, a reader sees only up to the last header rewrite.
    auto before = requireValue(audio::readAudio(file));
    CHECK(before.frames() == 24000);

    // The track it was recorded on is gone: it must be told where to go.
    run("track.remove", R"({"track": "tr_1"})");
    run("track.add", R"({"name": "Vocal 2"})");
    const auto gone = refusal("project.recover", "{}");
    CHECK(gone.code == "recover.no_track");
    auto r = run("project.recover", R"({"track": "tr_2"})");
    CHECK(r["recovered"].at(0).find("seconds")->asDouble() == doctest::Approx(1.0));
    auto after = requireValue(audio::readAudio(file));
    CHECK(after.frames() == 48000);

    // It plays from 1 s to 2 s (120 BPM: beats 2 to 4), at 0.25 panned centre.
    auto mix = requireValue(
        d.execute({"render.mix", j(R"({"name": "recovered", "end_beat": 5})"), kTest}));
    auto audio = requireValue(audio::readAudio(mix["path"].asString()));
    const auto& left = audio.channels[0];
    REQUIRE(left.size() >= 110000);
    CHECK(double(left[47000]) == 0.0);
    CHECK(double(left[49000]) == doctest::Approx(0.25).epsilon(0.01));
    CHECK(double(left[95000]) == doctest::Approx(0.25).epsilon(0.01));
    CHECK(double(left[97000]) == 0.0);
}

TEST_CASE_FIXTURE(AppRig, "recovery touches only files in rec/, once each") {
    setupFixture(*app, d, "recording_interrupted");  // rec/Vocal-1.wav, recoverable
    const fs::path rec = app->recordDir();
    // An eligible WAV outside the project, linked into rec/ with a sidecar.
    const fs::path outside = root.path / "elsewhere.wav";
    fs::copy_file(rec / "Vocal-1.wav", outside);
    fs::copy_file(rec / "Vocal-1.rec.json", rec / "Link-1.rec.json");
    fs::create_symlink(outside, rec / "Link-1.wav");
    auto bytes = [](const fs::path& p) {
        std::ifstream f(p, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(f), {});
    };
    const std::string before = bytes(outside);

    auto list = requireValue(d.execute({"project.recoverable", j("{}"), kTest}));
    REQUIRE(list["recordings"].size() == 1);
    CHECK(list["recordings"].at(0).find("file")->asString() == "rec/Vocal-1.wav");
    auto link =
        requireError(d.execute({"project.recover", j(R"({"files": ["rec/Link-1.wav"]})"), kTest}));
    CHECK(link.code == "recover.unknown_file");
    const auto twice =
        refusal("project.recover", R"({"files": ["rec/Vocal-1.wav", "rec/Vocal-1.wav"]})");
    CHECK(twice.code == "recover.duplicate_file");
    CHECK(app->head().items.size() == 0);
    auto all = requireValue(d.execute({"project.recover", j("{}"), kTest}));
    CHECK(all["recovered"].size() == 1);
    CHECK(bytes(outside) == before);  // never rewritten through the link
}

TEST_CASE_FIXTURE(AppRig, "recovery reports corrupt sidecars and recovers the valid selection") {
    setupFixture(*app, d, "recording_interrupted");
    const auto corrupt = app->recordDir() / "Broken-1.wav";
    fs::copy_file(app->recordDir() / "Vocal-1.wav", corrupt);
    auto sidecar = corrupt;
    sidecar.replace_extension(".rec.json");
    REQUIRE(writeFileAtomic(sidecar, "{broken"));
    auto listed = requireValue(d.execute({"project.recoverable", j("{}"), kTest}));
    REQUIRE(listed["recordings"].size() == 1);
    REQUIRE(listed["warnings"].size() == 1);
    CHECK(listed["warnings"].at(0).find("code")->asString() == "record.sidecar");
    CHECK(listed["warnings"].at(0).find("file")->asString() == "rec/Broken-1.wav");
    auto recovered = requireValue(d.execute(
        {"project.recover", j(R"({"files":["rec/Broken-1.wav","rec/Vocal-1.wav"]})"), kTest}));
    REQUIRE(recovered["recovered"].size() == 1);
    REQUIRE(recovered["warnings"].size() == 1);
    CHECK(recovered["warnings"].at(0).find("code")->asString() == "record.sidecar");
    CHECK_FALSE(recovered["warnings"].at(0).find("hint")->asString().empty());
    CHECK(app->head().items.size() == 1);
}

TEST_CASE_FIXTURE(AppRig, "recovery skips an overflowing recording start beside a valid file") {
    setupFixture(*app, d, "recording_interrupted");
    const auto invalid = app->recordDir() / "Overflow-1.wav";
    fs::copy_file(app->recordDir() / "Vocal-1.wav", invalid);
    auto sidecar = invalid;
    sidecar.replace_extension(".rec.json");
    REQUIRE(writeFileAtomic(
        sidecar,
        R"({"schema":"supple.recording/2.0","punch":{"enabled":false,"start":0,"end":0},"track":"tr_1","sample_rate":48000,"start_sample":9223372036854775807})"));
    auto r = requireValue(d.execute({"project.recover", j("{}"), kTest}));
    REQUIRE(r["warnings"].size() == 1);
    CHECK(r["warnings"].at(0).find("code")->asString() == "record.sidecar");
    CHECK(r["warnings"].at(0).find("path")->asString() == "/start_sample");
    REQUIRE(r["recovered"].size() == 1);
    CHECK(app->head().items.size() == 1);
}
