// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// project.save as a job: a worker copies the media, and the project goes on meanwhile. Whatever
// comes in between, no recording and no save that was accepted is lost.
#include <doctest/doctest.h>
#include <supple/audio/audio_file.h>
#include <supple/base/files.h>
#include <supple/engine/dummy_backend.h>
#include <supple/test/result.h>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "app_test_support.h"
#include "job_gate.h"
#include "supple/model/project_file.h"
#include "supple/model/schemas.h"

using namespace app_test;
using engine_fixture::JobGate;

namespace {

struct Rig {
    Rig() : app(makeUnsaved("run-1")), d(std::make_unique<cmd::Dispatcher>(registry, *app)) {
        app->setCopyImportedMedia(true);
        run("track.add", R"({"name": "Keys"})");
        import("first.wav");
    }
    ~Rig() { gate.open(); }  // the app waits for its workers
    std::unique_ptr<EngineApp> makeUnsaved(const std::string& name) {
        AppOptions o;
        o.workdir = root.path / "work";
        o.scratchDir = root.path / "unsaved" / name;
        o.jobStartedHook = gate.hook();
        o.jobFinishedHook = [this] {
            finished.fetch_add(1);
            finished.notify_all();
        };
        auto made = engine_fixture::createApp(o);
        made->setFixedClock(now);
        REQUIRE(made->newProject({}));  // its autosave interval starts on that clock
        return made;
    }
    json::Value run(const std::string& command, json::Value args) {
        return requireValue(d->execute({command, std::move(args), kTest}));
    }
    json::Value run(const std::string& command, const char* args = "{}") {
        return run(command, j(args));
    }
    void rename(const std::string& name) {
        run("project.set", json::Value::object({{"name", name}}));
    }
    // A file that the project uses, in its media folder.
    void import(const std::string& name) {
        audio::AudioData sound;
        sound.sampleRate = 48000;
        sound.channels.assign(1, std::vector<float>(480 + 10 * name.size(), .25f));
        REQUIRE(audio::writeWav(root.path / name, sound));
        run("item.add",
            json::Value::object(
                {{"track", "tr_1"}, {"position", 0}, {"audio_file", (root.path / name).string()}}));
    }
    // A save as a job whose worker is held before it copies.
    std::string beginSave(const fs::path& file) {
        gate.close();
        auto started =
            run("project.save", json::Value::object({{"path", file.string()}, {"job", true}}));
        gate.awaitHeld();
        return started["job"].asString();
    }
    std::string status(const std::string& job) {
        return requireValue(d->jobs().status(job))["status"].asString();
    }
    json::Value wait(const std::string& job) {
        return run("job.wait", json::Value::object({{"job", job}, {"timeout_s", 60}}));
    }
    // The workers that were there are done; what they posted has not run.
    void awaitFinished(int workers) {
        for (int n = finished; n < workers; n = finished) finished.wait(n);
    }
    // The project in `file`, opened by a program of its own: its name, or what is wrong with it.
    std::string opened(const fs::path& file, std::size_t media) {
        const auto text = readTextFile(file);
        if (!text) return "(" + text.error().code + ")";
        const auto project = requireValue(model::parseProjectFile(*text)).store.head("main");
        if (project->media.size() != media)
            return std::to_string(project->media.size()) + " sources";
        for (const auto& source : project->media)
            if (!audio::readAudio(file.parent_path() / project->project->mediaDir /
                                  source.value->path))
                return source.value->path + " is missing";
        return project->project->name;
    }
    std::vector<std::string> filesIn(const fs::path& folder) const {
        std::vector<std::string> out;
        std::error_code ec;
        for (fs::recursive_directory_iterator it(folder, ec), end; !ec && it != end;
             it.increment(ec))
            if (it->is_regular_file())
                out.push_back(it->path().lexically_relative(folder).generic_string());
        std::sort(out.begin(), out.end());
        return out;
    }

    Root root;
    JobGate gate;
    std::atomic<int> finished{0};
    std::uint64_t now = 1'000'000;
    const fs::path song = root.path / "song/song.json", other = root.path / "other/other.json";
    engine_fixture::EngineRegistry registry;
    std::unique_ptr<EngineApp> app;
    std::unique_ptr<cmd::Dispatcher> d;
};

// Copies its media, as from one disk to another.
struct SlowDisk {
    SlowDisk() { setPlainRenamesForTesting(true); }
    ~SlowDisk() { setPlainRenamesForTesting(false); }
};

// A microphone, and a track armed for it.
struct Microphone {
    explicit Microphone(Rig& r)
        : backend({.mode = DummyBackend::Mode::Manual,
                   .input = [](float* const* in, std::uint32_t, std::uint32_t n, std::int64_t) {
                       std::fill_n(in[0], n, 0.5f);
                   }}) {
        r.run("track.add", R"({"name": "Voice"})");
        r.run("track.set", R"({"track": "tr_2", "armed": true, "record_input": [1]})");
        REQUIRE(r.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 64, .inputs = 1},
                                   {.anticipative = false, .workers = 0}));
    }
    DummyBackend backend;
};

using Names = std::vector<std::string>;

}  // namespace

TEST_CASE("the project goes on while its first save copies, and the file has it as it is then") {
    Rig r;
    const fs::path scratch = r.app->mediaDir();
    const std::string job = r.beginSave(r.song);
    REQUIRE(r.app->saving());
    CHECK(r.app->saving()->path == r.song);
    CHECK(r.app->saving()->job == job);
    r.rename("Edited meanwhile");
    r.import("second.wav");
    r.app->setFixedClock(r.now += 60'000);
    r.app->tick();
    CHECK(r.app->projectPath().empty());
    CHECK(r.app->projectUnsaved());
    CHECK(r.status(job) == "running");
    CHECK(r.filesIn(scratch) == Names{"first.wav", "second.wav"});
    r.gate.open();
    r.app->finishAutosave();  // it was not held up by the copying
    CHECK(fs::exists(scratch.parent_path() / "autosave-1.json"));
    auto done = r.wait(job);
    REQUIRE(done["status"] == "done");
    CHECK(done["result"]["path"] == r.song.string());
    CHECK_FALSE(r.app->saving());
    CHECK(r.app->projectPath() == r.song);
    CHECK_FALSE(r.app->projectUnsaved());
    CHECK(r.opened(r.song, 2) == "Edited meanwhile");
    CHECK(r.filesIn(r.song.parent_path()) ==
          Names{"media/first.wav", "media/second.wav", "song.json"});
    CHECK_FALSE(fs::exists(scratch.parent_path()));  // moved, with its autosave
    CHECK(r.app->newerAutosave(r.song).empty());
}

TEST_CASE("the project goes on while a caller waits for a first save") {
    Rig r;
    r.gate.close();
    std::optional<Result<json::Value>> answer;
    const cmd::Invocation save{"project.save", json::Value::object({{"path", r.song.string()}}),
                               kTest};
    r.d->execute(save, [&](Result<json::Value> v) { answer = std::move(v); });
    r.gate.awaitHeld();
    r.rename("Edited meanwhile");
    CHECK_FALSE(answer);
    CHECK(r.app->projectPath().empty());
    r.gate.open();
    while (r.d->nextAnswerDue()) {
        r.d->jobs().waitForChange(0.01);
        r.d->flushJobEvents();
    }
    // As the command that does the work itself answers.
    REQUIRE(answer);
    CHECK(requireValue(*answer) == json::Value::object({{"path", r.song.string()}}));
    CHECK(r.opened(r.song, 1) == "Edited meanwhile");
    // In place there is nothing to wait for.
    answer.reset();
    r.d->execute(save, [&](Result<json::Value> v) { answer = std::move(v); });
    REQUIRE(answer);
    CHECK(requireValue(*answer) == json::Value::object({{"path", r.song.string()}}));
}

TEST_CASE("until the project is written, nothing has its place and nothing is gone") {
    // What a crash finds then: the unsaved project whole, for the next run to recover.
    Rig r;
    const SlowDisk slow;
    const auto before = r.filesIn(r.app->mediaDir());
    const std::string job = r.beginSave(r.song);
    const int workers = r.finished + 1;
    r.gate.open();
    r.awaitFinished(workers);
    CHECK(r.status(job) == "running");
    CHECK(r.filesIn(r.app->mediaDir()) == before);
    const auto there = r.filesIn(r.song.parent_path());
    CHECK_FALSE(there.empty());
    for (const auto& file : there) CHECK_MESSAGE(file.starts_with("media/.pending/"), file);
    r.app->tick();
    CHECK(r.status(job) == "done");
    CHECK(r.opened(r.song, 1) == "");
}

TEST_CASE("what came while the worker copied is copied by a worker as well") {
    Rig r;
    const std::string job = r.beginSave(r.song);
    const int workers = r.finished + 1;
    r.gate.open();
    r.awaitFinished(workers);
    r.gate.close();
    r.import("late.wav");  // a command takes up what the workers posted, as tick() does
    r.gate.awaitHeld();    // the second worker
    CHECK(r.app->projectPath().empty());
    r.gate.open();
    CHECK(r.wait(job)["status"] == "done");
    CHECK(r.opened(r.song, 2) == "");
}

TEST_CASE("a cancelled save leaves the project unsaved and nothing behind") {
    Rig r;
    const SlowDisk slow;
    const auto before = r.filesIn(r.app->mediaDir());
    const std::string job = r.beginSave(r.song);
    SUBCASE("while the worker copies") {
        r.run("job.cancel", json::Value::object({{"job", job}}));
        CHECK_FALSE(r.app->saving());
        r.gate.open();
    }
    SUBCASE("when it has copied everything") {
        const int workers = r.finished + 1;
        r.gate.open();
        r.awaitFinished(workers);
        r.run("job.cancel", json::Value::object({{"job", job}}));
    }
    REQUIRE(r.app->finishSave());  // there is none
    CHECK(r.status(job) == "cancelled");
    CHECK(r.app->projectPath().empty());
    CHECK(r.app->projectUnsaved());
    CHECK_FALSE(fs::exists(r.song.parent_path()));
    CHECK(r.filesIn(r.app->mediaDir()) == before);
    // It can be saved at once, there or elsewhere.
    CHECK(r.wait(r.run("project.save",
                       json::Value::object({{"path", r.song.string()}, {"job", true}}))["job"]
                     .asString())["status"] == "done");
    CHECK(r.opened(r.song, 1) == "");
}

TEST_CASE("a save that fails says so in its job and changes nothing") {
    Rig r;
    const auto before = r.filesIn(r.app->mediaDir());
    const std::string job = r.beginSave(r.song);
    // Another project's file takes the place meanwhile.
    REQUIRE(writeFileAtomic(r.song.parent_path() / "media/first.wav", "theirs"));
    r.gate.open();
    auto done = r.wait(job);
    CHECK(done["status"] == "failed");
    CHECK(json::write(done["error"]).value().find("first.wav") != std::string::npos);
    CHECK(r.app->projectPath().empty());
    CHECK(r.filesIn(r.app->mediaDir()) == before);
    CHECK(r.filesIn(r.song.parent_path()) == Names{"media/first.wav"});
    CHECK_FALSE(r.app->saving());
    REQUIRE(r.app->save(r.other));
    CHECK(r.opened(r.other, 1) == "");
}

TEST_CASE("another project does not take the place of one whose save is under way") {
    Rig r;
    const fs::path elsewhere = r.root.path / "elsewhere.json";
    REQUIRE(writeFileAtomic(elsewhere, model::serializeProject(model::Session::create({}))));
    const std::string job = r.beginSave(r.song);
    r.rename("Kept");
    SUBCASE("a new one waits for it") {
        r.gate.openDuring([&] { r.run("project.new"); });
        CHECK(r.app->projectPath().empty());
    }
    SUBCASE("an opened one waits for it") {
        r.gate.openDuring([&] { REQUIRE(r.app->open(elsewhere)); });
        CHECK(r.app->projectPath() == elsewhere);
    }
    SUBCASE("the file that is being saved is opened as the save leaves it") {
        r.gate.openDuring([&] { REQUIRE(r.app->open(r.song)); });
        CHECK(r.app->head().project->name == "Kept");
    }
    CHECK(r.status(job) == "done");
    CHECK(r.opened(r.song, 1) == "Kept");
}

TEST_CASE("a project whose save fails stays open instead of the one that waited for it") {
    Rig r;
    const std::string job = r.beginSave(r.song);
    REQUIRE(writeFileAtomic(r.song.parent_path() / "media/first.wav", "theirs"));
    r.rename("Still here");
    r.gate.openDuring(
        [&] { CHECK_FALSE(r.d->execute({"project.new", json::Value::object(), kTest})); });
    CHECK(r.status(job) == "failed");
    CHECK(r.app->head().project->name == "Still here");
    CHECK(r.filesIn(r.app->mediaDir()) == Names{"first.wav"});
    r.run("project.new");  // asked again, it is given up as any unsaved project
    CHECK(r.app->head().project->name.empty());
}

TEST_CASE("the end of the program ends the save, whichever part goes first") {
    Rig r;
    const fs::path scratch = r.app->autosaveDir();
    (void)r.beginSave(r.song);
    r.rename("Kept");
    r.gate.openDuring([&] {
        SUBCASE("the unsaved project is given up") { r.app->clearScratch(); }
        SUBCASE("the bus goes, and stops the workers") {
            r.d.reset();
            r.app->clearScratch();
        }
        SUBCASE("nobody gives anything up") {
            r.d.reset();
            r.app.reset();
        }
    });
    CHECK(r.opened(r.song, 1) == "Kept");
    CHECK(r.filesIn(r.song.parent_path()) == Names{"media/first.wav", "song.json"});
    CHECK_FALSE(fs::exists(scratch / "media"));
}

TEST_CASE("an unsaved project whose save fails at the end of the program can be recovered") {
    Rig r;
    r.rename("Sketch");
    r.app->setFixedClock(r.now += 60'000);
    engine_fixture::tickAndAutosave(*r.app);
    (void)r.beginSave(r.song);
    REQUIRE(writeFileAtomic(r.song.parent_path() / "media/first.wav", "theirs"));
    r.gate.openDuring([&] { r.app->clearScratch(); });
    r.d.reset();
    r.app.reset();
    auto next = r.makeUnsaved("run-2");
    const auto sessions = next->recoverableSessions();
    REQUIRE(sessions.size() == 1);
    REQUIRE(next->recoverSession(sessions[0].session));
    CHECK(next->head().project->name == "Sketch");
    CHECK(r.filesIn(next->mediaDir()) == Names{"first.wav"});
}

TEST_CASE("the save asked for last says where the project is") {
    Rig r;
    SUBCASE("a first save under way, then one elsewhere") {
        const std::string job = r.beginSave(r.song);
        r.gate.openDuring([&] { REQUIRE(r.app->save(r.other)); });
        CHECK(r.status(job) == "done");
        CHECK(r.app->projectPath() == r.other);
        CHECK(r.opened(r.song, 1) == "");
        CHECK(r.opened(r.other, 1) == "");
    }
    SUBCASE("a save in place has nothing to wait for") {
        REQUIRE(r.app->save(r.song));
        const std::string job = r.beginSave(r.other);
        r.rename("In place");
        REQUIRE(r.app->save(r.song));  // its worker is still held
        CHECK(r.opened(r.song, 1) == "In place");
        CHECK(r.app->projectPath() == r.song);
        r.rename("Elsewhere");
        r.gate.open();
        CHECK(r.wait(job)["status"] == "done");
        CHECK(r.app->projectPath() == r.other);
        CHECK(r.opened(r.song, 1) == "In place");
        CHECK(r.opened(r.other, 1) == "Elsewhere");
    }
    SUBCASE("a second job waits until it is asked again") {
        const std::string job = r.beginSave(r.song);
        const auto refused = requireError(r.d->execute(
            {"project.save", json::Value::object({{"path", r.other.string()}, {"job", true}}),
             kTest}));
        CHECK(refused.code == "project.saving");
        r.gate.open();
        CHECK(r.wait(job)["status"] == "done");
        CHECK_FALSE(fs::exists(r.other.parent_path()));
    }
}

TEST_CASE("recovering an autosave waits for a save that moves the project") {
    Rig r;
    REQUIRE(r.app->save(r.song));
    r.rename("Autosaved");
    r.app->setFixedClock(r.now += 60'000);
    engine_fixture::tickAndAutosave(*r.app);
    (void)r.beginSave(r.other);
    r.gate.openDuring([&] {  // the new file holds it, so there is none to recover
        CHECK(requireError(r.app->recoverAutosave()).code == "recover.no_autosave");
    });
    CHECK(r.app->projectPath() == r.other);
    CHECK(r.opened(r.other, 1) == "Autosaved");
}

TEST_CASE("a recording begun while a save copies is in the file") {
    Rig r;
    Microphone microphone(r);
    auto& backend = microphone.backend;
    const std::string job = r.beginSave(r.song);
    const int workers = r.finished + 1;
    r.run("transport.record");
    backend.run(8);
    r.gate.open();
    r.awaitFinished(workers);
    r.app->tick();
    r.app->tick();
    // Its file is still written to: the save waits, and the recording goes on.
    CHECK(r.status(job) == "running");
    CHECK(r.app->engine()->recording());
    CHECK(r.app->projectPath().empty());
    backend.run(8);
    std::size_t media = 2;
    SUBCASE("the save goes on when it ends") {
        r.run("transport.stop");
        r.app->tick();
        const json::Value ended = r.wait(job);
        INFO(requireValue(json::write(ended)));
        CHECK(ended.find("status")->asString() == "done");
    }
    SUBCASE("quitting ends both") { r.app->clearScratch(); }
    SUBCASE("another project ends both") { REQUIRE(r.app->newProject({})); }
    SUBCASE("cancelled, the recording is all there is") {
        r.run("job.cancel", json::Value::object({{"job", job}}));
        r.app->tick();
        CHECK(r.app->engine()->recording());
        r.run("transport.stop");
        CHECK(r.app->projectPath().empty());
        CHECK_FALSE(fs::exists(r.song));
        REQUIRE(r.app->save(r.song));
    }
    r.app->stopEngine();
    CHECK(r.opened(r.song, media) == "");
    const auto take = audio::readAudio(r.song.parent_path() / "media/rec/Voice-1.wav");
    REQUIRE(take);
    CHECK(take->frames() == 16 * 64);
}

TEST_CASE("a save that fails does not end the recording begun meanwhile") {
    Rig r;
    Microphone microphone(r);
    const std::string job = r.beginSave(r.song);
    const int workers = r.finished + 1;
    r.run("transport.record");
    microphone.backend.run(8);
    REQUIRE(writeFileAtomic(r.song.parent_path() / "media/first.wav", "theirs"));
    r.gate.open();
    r.awaitFinished(workers);
    r.app->tick();
    CHECK(r.status(job) == "failed");
    CHECK(r.app->engine()->recording());
    microphone.backend.run(8);
    r.run("transport.stop");
    r.app->stopEngine();
    const auto take = audio::readAudio(r.app->mediaDir() / "rec/Voice-1.wav");
    REQUIRE(take);
    CHECK(take->frames() == 16 * 64);
}

TEST_CASE("a take's journal that goes while a save copies is not missed") {
    Rig r;
    Microphone microphone(r);
    REQUIRE(r.app->save(r.song));
    r.run("transport.record");
    microphone.backend.run(8);
    r.run("transport.stop");
    r.app->stopEngine();
    const auto journal = [&] {
        const auto files = r.filesIn(r.app->mediaDir());
        return std::any_of(files.begin(), files.end(),
                           [](const std::string& f) { return f.ends_with(".audio.jsonl"); });
    };
    REQUIRE(journal());
    const std::string job = r.beginSave(r.other);
    REQUIRE(r.app->save(r.song));  // the file has the take from now on
    CHECK_FALSE(journal());
    r.gate.open();
    CHECK(r.wait(job)["status"] == "done");
    CHECK(r.app->projectPath() == r.other);
    CHECK(r.opened(r.other, 2) == "");
}

TEST_CASE("a save that copies the media itself has a file as it was written meanwhile") {
    // As the sidecar of a take, which a worker finishes when it has the recording's hash.
    Rig r;
    REQUIRE(r.app->save(r.song));
    const fs::path sidecar = r.app->mediaDir() / "a.rec.json";
    REQUIRE(writeFileAtomic(sidecar, "begun"));
    bool copied = false;
    struct Hook {
        ~Hook() { setDurabilityHookForTesting({}); }
    } const hook;
    setDurabilityHookForTesting([&](const fs::path& path, bool folder) {
        if (!folder && path.extension() == ".wav" && !std::exchange(copied, true))
            REQUIRE(writeFileAtomic(sidecar, "whole"));
        return true;
    });
    REQUIRE(r.app->save(r.other));
    REQUIRE(copied);
    CHECK(*readTextFile(r.app->mediaDir() / "a.rec.json") == "whole");
    CHECK(r.opened(r.other, 1) == "");
}
