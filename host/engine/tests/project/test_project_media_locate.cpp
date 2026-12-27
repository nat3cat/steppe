// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Audio files that moved or were left behind: opening a project names them, and
// project.media.locate finds them again without touching what was edited.
#include <doctest/doctest.h>
#include <supple/audio/audio_file.h>
#include <supple/base/files.h>
#include <supple/base/sha256.h>
#include <supple/test/result.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "app_test_support.h"
#include "job_gate.h"

using namespace app_test;
using namespace engine_fixture;

namespace {

// A saved song with one file in its media folder and one that is used where it lies.
struct Song {
    Root root;
    JobGate gate;
    EngineRegistry registry;
    std::unique_ptr<EngineApp> app;
    std::unique_ptr<cmd::Dispatcher> bus;
    const fs::path file = root.path / "song" / "song.json", media = root.path / "song" / "media",
                   outside = root.path / "library", away = root.path / "disk 2";

    Song() {
        AppOptions o;
        o.workdir = root.path / "work";
        o.jobStartedHook = gate.hook();
        app = engine_fixture::createApp(o, model::Project::linear());
        bus = std::make_unique<cmd::Dispatcher>(registry, *app);
        run("track.add", R"({"name": "Beat"})");
        run("project.save", json::Value::object({{"path", file.string()}}));
        app->setCopyImportedMedia(true);
        addItem(sound(outside / "kick.wav", 0.5f), 0);
        app->setCopyImportedMedia(false);
        addItem(sound(outside / "snare.wav", 0.25f, 9600), 4);
        run("item.set", R"({"item": "it_1", "fade_in": 0.01, "gain_db": -3})");
        run("project.save");
    }
    ~Song() { gate.open(); }  // the app waits for its workers
    json::Value run(const std::string& command, json::Value args) {
        return requireValue(bus->execute({command, std::move(args), kTest}));
    }
    json::Value run(const std::string& command, const char* args = "{}") {
        return run(command, j(args));
    }
    Error refusal(const std::string& command, json::Value args) {
        auto r = bus->execute({command, std::move(args), kTest});
        REQUIRE_FALSE(r);
        return r.error();
    }
    static std::string sound(const fs::path& to, float level, std::size_t frames = 4800) {
        audio::AudioData audio;
        audio.sampleRate = 48000;
        audio.channels.assign(1, std::vector<float>(frames, level));
        fs::create_directories(to.parent_path());
        REQUIRE(audio::writeWav(to, audio));
        return to.string();
    }
    void addItem(const std::string& audio, double beat) {
        run("item.add",
            json::Value::object({{"track", "tr_1"}, {"audio_file", audio}, {"position", beat}}));
    }
    static json::Value in(const fs::path& path, const char* others = "{}") {
        auto args = j(others);
        args["path"] = path.string();
        return args;
    }
    // Both files are somewhere else, and the project is opened without them.
    json::Value moveAway() {
        fs::create_directories(away / "drums");
        fs::rename(media / "kick.wav", away / "drums" / "kick.wav");
        fs::rename(outside / "snare.wav", away / "snare.wav");
        fs::remove_all(outside);
        return run("project.open", json::Value::object({{"path", file.string()}}));
    }
    const model::MediaSource& source(std::uint32_t n) const {
        const auto* found = app->head().media.find(model::Id{model::Kind::Media, n});
        REQUIRE(found);
        return *found;
    }
    // The loudest sample of a render of the beats [from, to).
    float peak(double from, double to) {
        const auto mix = requireValue(
            app->renderMix({.startSeconds = from / 2, .endSeconds = to / 2}));  // 120 BPM
        float most = 0;
        for (const float x : mix.audio.channels[0]) most = std::max(most, std::fabs(x));
        return most;
    }
};

std::string statuses(const json::Value& report) {
    std::string out;
    for (const json::Value& row : report.find("rows")->asArray())
        out += (out.empty() ? "" : ", ") +
               fs::path(row.find("path")->asString()).filename().string() + ": " +
               row.find("status")->asString();
    return out;
}

}  // namespace

TEST_CASE("opening a project names the audio files that are missing") {
    Song s;
    CHECK_FALSE(
        s.run("project.open", json::Value::object({{"path", s.file.string()}})).find("warnings"));
    const auto opened = s.moveAway();
    REQUIRE(opened.find("warnings"));
    REQUIRE(opened.find("warnings")->size() == 1);
    const auto& warning = opened.find("warnings")->at(0);
    CHECK(*warning.find("code") == "project.media_missing");
    CHECK(warning.find("message")->asString().starts_with(
        "2 audio files are missing: kick.wav, snare.wav."));
    CHECK(s.app->head().items.size() == 2);
    const auto listed = s.run("project.media.locate");
    CHECK(statuses(listed) == "kick.wav: missing, snare.wav: missing");
    CHECK(*listed.find("missing") == 2);
}

TEST_CASE("project.media.locate finds missing files in a folder and keeps every edit") {
    Song s;
    s.moveAway();
    const auto before = s.app->head();
    CHECK(s.peak(0, 8) == 0);

    SUBCASE("a dry run changes nothing") {
        const auto looked = s.run("project.media.locate", Song::in(s.away, R"({"dry_run": true})"));
        CHECK(statuses(looked) == "kick.wav: found, snare.wav: found");
        CHECK(*looked.find("missing") == 2);
        CHECK_FALSE(fs::exists(s.media / "kick.wav"));
        CHECK(s.app->head().version == before.version);
    }
    SUBCASE("both, one of them with undo") {
        const auto found = s.run("project.media.locate", Song::in(s.away));
        CHECK(statuses(found) == "kick.wav: found, snare.wav: found");
        CHECK(*found.find("missing") == 0);
        CHECK(*found.find("written")->find("restored") == 1);
        CHECK(*found.find("written")->find("relinked") == 1);
        // The project's own file is back under its name; nothing about it was edited.
        CHECK(s.source(1).path == "kick.wav");
        CHECK(fs::exists(s.media / "kick.wav"));
        CHECK(s.source(2).path == "snare.wav");
        CHECK(fs::exists(s.media / "snare.wav"));
        CHECK(s.source(2).hash == before.media.find(model::Id{model::Kind::Media, 2})->hash);
        CHECK(fs::exists(s.away / "snare.wav"));  // the found one stays
        CHECK(s.app->head().version == before.version + 1);
        CHECK(s.app->head().items.sameStorage(before.items));
        CHECK(s.app->head().takes.sameStorage(before.takes));
        CHECK(s.peak(0, 1) > 0.2);
        CHECK(s.peak(4, 5) > 0.1);
        s.run("history.undo");
        CHECK(s.source(2).path == (s.outside / "snare.wav").string());
        CHECK(s.peak(0, 1) > 0.2);  // the other needs no edit
        CHECK(*s.run("project.media.locate").find("missing") == 1);
        s.run("history.redo");
        CHECK(s.peak(4, 5) > 0.1);
        CHECK(*s.run("project.media.locate").find("missing") == 0);
    }
    SUBCASE("beside a folder that the system lets nobody open") {
        fs::create_directories(s.away / ".Trashes");
        setFolderHookForTesting([](const fs::path& folder) {
            return folder.filename() == ".Trashes"
                       ? std::make_error_code(std::errc::operation_not_permitted)
                       : std::error_code{};
        });
        const auto found = s.bus->execute({"project.media.locate", Song::in(s.away), kTest});
        setFolderHookForTesting({});
        CHECK(statuses(requireValue(found)) == "kick.wav: found, snare.wav: found");
    }
    SUBCASE("one source, given its file under another name") {
        fs::rename(s.away / "snare.wav", s.away / "sn 01.wav");
        CHECK(statuses(s.run("project.media.locate", Song::in(s.away, R"({"dry_run": true})"))) ==
              "kick.wav: found, snare.wav: missing");
        s.run("project.media.locate", Song::in(s.away / "sn 01.wav", R"({"source": "md_2"})"));
        CHECK(s.source(2).path == "sn 01.wav");
        CHECK(s.peak(4, 5) > 0.1);
        CHECK(s.refusal("project.media.locate", Song::in(s.away, R"({"source": "md_2"})")).code ==
              "project.media");
    }
    SUBCASE("in a job, also after another project was opened") {
        s.gate.close();
        const auto job = s.run("project.media.locate", Song::in(s.away, R"({"job": true})"))["job"];
        s.gate.awaitHeld();
        s.gate.openDuring([&] { s.run("project.new"); });
        s.run("job.wait", json::Value::object({{"job", job}, {"timeout_s", 30}}));
        s.bus->flushJobEvents();
        const auto status = requireValue(s.bus->jobs().status(job.asString()));
        CHECK(*status.find("status") == "cancelled");
        CHECK_FALSE(fs::exists(s.media / "kick.wav"));
        CHECK_FALSE(fs::exists(s.media / "snare.wav"));
    }
}

TEST_CASE("a file with the name and other audio is used only when that is asked for") {
    Song s;
    s.run("branch.create", R"({"name": "other"})");
    s.moveAway();
    const auto hash = s.source(1).hash;
    Song::sound(s.away / "drums" / "kick.wav", 0.75f, 2400);
    fs::remove(s.away / "snare.wav");
    const auto refused = s.run("project.media.locate", Song::in(s.away));
    CHECK(statuses(refused) == "kick.wav: other_content, snare.wav: missing");
    CHECK(*refused.find("missing") == 2);
    CHECK_FALSE(refused.find("written"));
    CHECK(s.source(1).hash == hash);
    CHECK(s.peak(0, 1) == 0);

    const auto used = s.run("project.media.locate", Song::in(s.away, R"({"other_content": true})"));
    CHECK(*used.find("missing") == 1);
    // Not under the old name, which another branch or an older version still means.
    CHECK(s.source(1).path == "kick-2.wav");
    CHECK_FALSE(fs::exists(s.media / "kick.wav"));
    CHECK(s.source(1).hash == requireValue(sha256File(s.media / "kick-2.wav")));
    CHECK(s.source(1).frames == 2400);
    CHECK(s.peak(0, 1) > 0.3);
    s.run("history.undo");
    CHECK(s.source(1).hash == hash);
    CHECK(s.source(1).frames == 4800);
}

TEST_CASE("a source without a recorded hash is known by its rate, channels and length") {
    Song s;
    auto text = requireValue(readTextFile(s.file));
    for (const int n : {1, 2}) {
        const std::string hash = "\"hash\": \"" + s.source(n).hash + "\"";
        const auto at = text.find(hash);
        REQUIRE(at != std::string::npos);
        text.replace(at, hash.size(), "\"hash\": \"\"");
    }
    REQUIRE(writeFileAtomic(s.file, text));
    s.moveAway();
    Song::sound(s.away / "drums" / "kick.wav", 0.75f);        // as long as it was
    Song::sound(s.away / "drums" / "snare.wav", 0.75f, 100);  // not
    const auto found = s.run("project.media.locate", Song::in(s.away / "drums"));
    CHECK(statuses(found) == "kick.wav: found, snare.wav: other_content");
    CHECK(s.peak(0, 1) > 0.3);
    CHECK(s.source(2).path == (s.outside / "snare.wav").string());
}

TEST_CASE("what plays has the found files at once") {
    Song s;
    s.moveAway();
    DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = 48000});
    REQUIRE(s.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256},
                               {.anticipative = false}));
    const auto settle = [&] {
        for (int i = 0; i < 20000 && s.app->preparingAudio(); ++i) {
            s.app->tick();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        REQUIRE_FALSE(s.app->preparingAudio());
    };
    const auto loudest = [&] {
        const auto& out = backend.capture().channels[0];
        float most = 0;
        for (const float x : out) most = std::max(most, std::fabs(x));
        return most;
    };
    settle();
    s.run("transport.play");
    backend.run(20);
    CHECK(loudest() == 0);
    fs::remove(s.away / "snare.wav");  // so that no edit reloads the plan
    s.run("project.media.locate", Song::in(s.away));
    settle();
    s.run("transport.seek", R"({"seconds": 0})");
    backend.run(20);
    CHECK(loudest() > 0.2);
    const auto events = s.app->takeEvents();
    CHECK(std::any_of(events.begin(), events.end(),
                      [](const auto& e) { return e.first == "media.located"; }));
    s.app->stopEngine();
}

TEST_CASE("project.media.locate says what it cannot do") {
    Song s;
    CHECK(s.refusal("project.media.locate", j(R"({"source": "md_1"})")).code == "project.media");
    CHECK(s.refusal("project.media.locate", j(R"({"source": "md_9"})")).code == "media.unknown");
    s.moveAway();
    CHECK(s.refusal("project.media.locate", Song::in(s.root.path / "nothing")).code ==
          "project.media");
}
