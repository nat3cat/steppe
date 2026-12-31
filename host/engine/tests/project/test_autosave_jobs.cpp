// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Autosaves are written on a worker: what the app may do meanwhile, and what waits for them.
#include <doctest/doctest.h>
#include <supple/base/files.h>
#include <supple/test/result.h>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "app_test_support.h"
#include "job_gate.h"
#include "supple/model/project_file.h"
#include "supple/model/schemas.h"

using namespace app_test;
using engine_fixture::JobGate;

namespace {

struct Rig {
    explicit Rig(bool saved = false)
        : app(makeUnsaved("run-1")), d(std::make_unique<cmd::Dispatcher>(registry, *app)) {
        if (saved) REQUIRE(app->save(file));
        REQUIRE(d->execute({"track.add", j(R"({"name": "Keys"})"), kTest}));
    }
    ~Rig() { gate.open(); }  // the app waits for its workers
    std::unique_ptr<EngineApp> makeUnsaved(const std::string& run) {
        AppOptions o;
        o.workdir = root.path / "work";
        o.scratchDir = root.path / "unsaved" / run;
        o.jobStartedHook = gate.hook();
        auto made = engine_fixture::createApp(o);
        made->setFixedClock(now);
        REQUIRE(made->newProject({}));  // its autosave interval starts on that clock
        return made;
    }
    void rename(const std::string& name) {
        auto args = json::Value::object({{"name", name}});
        REQUIRE(d->execute({"project.set", std::move(args), kTest}));
    }
    // An autosave is due and has begun, but its worker is held.
    void beginAutosave() {
        gate.close();
        app->setFixedClock(now += 60'000);
        app->tick();
        gate.awaitHeld();
    }
    fs::path autosave(int n) const {
        return app->autosaveDir() / ("autosave-" + std::to_string(n) + ".json");
    }
    static std::string nameIn(const fs::path& file) {
        const auto text = readTextFile(file);
        if (!text) return "(" + text.error().code + ")";
        return requireValue(model::parseProjectFile(*text)).store.head("main")->project->name;
    }
    // A MIDI take a crash left in the media folder, put back: the project keeps its journal
    // until a file holds the take.
    fs::path takeWithJournal(const std::string& name) {
        const fs::path journal = app->recordDir() / (name + ".midi.jsonl");
        REQUIRE(writeFileAtomic(
            journal,
            R"({"schema":"supple.midi-recording/2.0","punch":{"enabled":false,"start":0,"end":0},"stood":false,"track":"tr_1","sample_rate":48000,)"
            R"("start_sample":48000,"latency":0,"device":true,"routed":false,"shift":0,)"
            R"("loop":[0,0]})"
            "\n[0,144,60,100]\n[24000,128,60,0]\n{\"captured\":48000}\n"));
        REQUIRE(app->recover({}, {}));
        return journal;
    }
    std::vector<std::string> errors() const {
        std::vector<std::string> out;
        for (const auto& [topic, value] : app->takeEvents())
            if (topic == "engine.error") out.push_back(value.asString());
        return out;
    }

    Root root;
    JobGate gate;
    std::uint64_t now = 1'000'000;
    const fs::path file = root.path / "song" / "song.json";
    engine_fixture::EngineRegistry registry;
    std::unique_ptr<EngineApp> app;
    std::unique_ptr<cmd::Dispatcher> d;
};

}  // namespace

TEST_CASE("editing goes on while an autosave is written, and is saved by the next") {
    Rig r;
    r.rename("First");
    r.beginAutosave();
    CHECK_FALSE(fs::exists(r.autosave(1)));
    // Nothing is due until it is done, or the main loop would spin.
    CHECK_FALSE(r.app->nextServiceDelayMs());
    r.rename("Second");
    r.app->setFixedClock(r.now += 120'000);
    r.app->tick();  // starts no other
    r.gate.open();
    r.app->finishAutosave();
    CHECK(Rig::nameIn(r.autosave(1)) == "First");
    CHECK_FALSE(fs::exists(r.autosave(2)));
    CHECK(r.app->nextServiceDelayMs() == 60'000);
    r.app->setFixedClock(r.now += 60'000);
    engine_fixture::tickAndAutosave(*r.app);
    CHECK(Rig::nameIn(r.autosave(2)) == "Second");
    CHECK_FALSE(r.app->nextServiceDelayMs());
}

TEST_CASE("a take committed while an autosave is written keeps its journal") {
    Rig r;
    const fs::path before = r.takeWithJournal("Keys-1");
    r.beginAutosave();
    const fs::path during = r.takeWithJournal("Keys-2");
    r.gate.open();
    r.app->finishAutosave();
    CHECK_FALSE(fs::exists(before));  // the autosave has that take
    CHECK(fs::exists(during));
    CHECK(r.app->recoverable().empty());  // it is the project's, not a leftover
    r.app->setFixedClock(r.now += 60'000);
    engine_fixture::tickAndAutosave(*r.app);
    CHECK_FALSE(fs::exists(during));
}

TEST_CASE("an autosave that fails is reported once an interval and gives up nothing") {
    Rig r(true);
    const fs::path journal = r.takeWithJournal("Keys-1");
    // A file where the folder of the autosaves goes.
    REQUIRE(writeFileAtomic(r.app->autosaveDir(), "in the way"));
    (void)r.errors();
    for (int i = 0; i < 2; ++i) {
        r.app->setFixedClock(r.now += 60'000);
        engine_fixture::tickAndAutosave(*r.app);
        engine_fixture::tickAndAutosave(*r.app);
        CHECK(r.errors().size() == 1);
        CHECK(r.app->nextServiceDelayMs() == 60'000);
        CHECK(fs::exists(journal));
    }
    fs::remove(r.app->autosaveDir());
    r.app->setFixedClock(r.now += 60'000);
    engine_fixture::tickAndAutosave(*r.app);
    CHECK(r.errors().empty());
    CHECK(fs::exists(r.autosave(1)));
    CHECK_FALSE(fs::exists(journal));
}

TEST_CASE("a save waits for the autosave being written and is newer than it") {
    // An autosave that came after the file with a higher number would be offered over it.
    std::mutex mutex;
    std::vector<std::string> order;
    bool saved = false;
    SUBCASE("a saved project's") { saved = true; }
    SUBCASE("an unsaved project's, which goes with its folder") {}
    Rig r(saved);
    r.rename("Autosaved");
    struct Hook {
        ~Hook() { setFileSyncHookForTesting({}); }
    } reset;
    setFileSyncHookForTesting([&](const fs::path& f) {
        std::lock_guard lock(mutex);
        order.push_back(f.filename().string());
        return true;
    });
    const fs::path folder = r.app->autosaveDir();
    r.beginAutosave();
    r.rename("Saved");
    r.gate.openDuring([&] { REQUIRE(r.app->save(r.file)); });
    CHECK(order == std::vector<std::string>{"autosave-1.json", "song.json"});
    CHECK(Rig::nameIn(r.file) == "Saved");
    CHECK(r.app->newerAutosave(r.file).empty());
    CHECK(fs::exists(folder) == saved);
    CHECK_FALSE(r.app->projectUnsaved());
    CHECK_FALSE(r.app->nextServiceDelayMs());
    // The next one is newer than the file again.
    r.rename("Later");
    r.app->setFixedClock(r.now += 60'000);
    engine_fixture::tickAndAutosave(*r.app);
    CHECK(Rig::nameIn(r.app->newerAutosave(r.file)) == "Later");
}

TEST_CASE("giving up an unsaved project leaves nothing of the autosave being written") {
    Rig r;
    r.beginAutosave();
    const fs::path folder = r.app->autosaveDir();
    bool replaced = true;
    SUBCASE("quit without saving") {
        replaced = false;
        r.gate.openDuring([&] { r.app->clearScratch(); });
    }
    SUBCASE("a new project in its place") {
        r.gate.openDuring([&] { REQUIRE(r.app->newProject({})); });
    }
    SUBCASE("another project opened") {
        const fs::path other = r.root.path / "other.json";
        REQUIRE(writeFileAtomic(other, model::serializeProject(model::Session::create({}))));
        r.gate.openDuring([&] { REQUIRE(r.app->open(other)); });
        CHECK(r.app->newerAutosave(other).empty());
    }
    r.app->finishAutosave();  // there is none, so none that comes back or counts for the next
    CHECK_FALSE(fs::exists(folder / "autosave-1.json"));
    if (replaced) CHECK_FALSE(r.app->nextServiceDelayMs());
}

TEST_CASE("the autosave being written when the app ends is there for the next run") {
    Rig r;
    const fs::path journal = r.takeWithJournal("Keys-1");
    r.rename("Sketch");
    r.beginAutosave();
    r.gate.openDuring([&] {  // no question, no save: as a signal ends it
        r.d.reset();
        r.app.reset();
    });
    CHECK_FALSE(fs::exists(journal));
    auto next = r.makeUnsaved("run-2");
    const auto sessions = next->recoverableSessions();
    REQUIRE(sessions.size() == 1);
    CHECK(sessions[0].name == "Sketch");
    REQUIRE(next->recoverSession(sessions[0].session));
    CHECK(next->head().project->name == "Sketch");
    CHECK(next->head().midi.size() == 1);
}

TEST_CASE("recovering an autosave waits for the one being written") {
    // It is the newest, and writing it removes the oldest.
    Rig r(true);
    for (int i = 1; i <= 5; ++i) {
        r.rename("Autosaved " + std::to_string(i));
        r.app->setFixedClock(r.now += 60'000);
        engine_fixture::tickAndAutosave(*r.app);
    }
    r.rename("Autosaved 6");
    r.beginAutosave();
    r.rename("Never kept");
    SUBCASE("the newest") {
        r.gate.openDuring([&] { REQUIRE(r.app->recoverAutosave()); });
        CHECK(r.app->head().project->name == "Autosaved 6");
    }
    SUBCASE("one that goes meanwhile") {
        r.gate.openDuring([&] {
            CHECK(requireError(r.app->recoverAutosave("autosave-1.json")).code ==
                  "recover.no_autosave");
        });
        CHECK(r.app->head().project->name == "Never kept");
    }
    SUBCASE("the plug-ins it names") {
        r.gate.openDuring([&] {
            CHECK(requireValue(r.app->recoverPlugins({}, {})).autosave == "autosave-6.json");
        });
    }
    CHECK_FALSE(fs::exists(r.autosave(1)));
}
