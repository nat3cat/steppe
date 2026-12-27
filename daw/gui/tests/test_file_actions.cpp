// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// New, Open, Save, templates and recovery, and what each asks first.
#include <SDL3/SDL.h>
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <chrono>
#include <ctime>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "app_rig.h"
#include "arrange/audio_edit.h"
#include "arrange/launch_capture.h"
#include "shell/file_actions.h"
#include "supple/audio/audio_file.h"
#include "supple/base/files.h"
#include "supple/base/paths.h"
#include "supple/engine/app.h"
#include "supple/engine/importable.h"
#include "supple/json/parse.h"
#include "supple/json/write.h"
#include "supple/model/project_file.h"
#include "supple/ui/controls.h"
#include "supple/ui/list.h"
#include "supple/ui/root.h"
#include "supple/ui/widgets.h"
#include "supple/views/launcher.h"

using namespace supple;
using gui::test::App;
using gui::test::AppShell;
using gui::test::ids;
using gui::test::Paths;

// A first save and a save elsewhere copy on a worker: this ends the one under way.
static void endSave(App& a, gui::FileActions& files) {
    a.releaseJobs();
    REQUIRE(a.app->finishSave());
    files.poll();
}

static void saveAs(App& a, gui::FileActions& files, const std::filesystem::path& path) {
    files.saveAs(path);
    endSave(a, files);
}

TEST_CASE("file dialogs: completions belong to their project and discard revision") {
    App a;
    if (!a.ok) return;
    std::vector<std::function<void()>> posted;
    std::string notice;
    a.notices.onError = [&](const std::string& text) { notice = text; };
    a.post = [&](auto work) { posted.push_back(std::move(work)); };
    gui::FileActions files(*a.root, *a.actions, a.dialogs, a.post);
    int delivered = 0;
    gui::NativeDialogs::Answer result;
    a.dialogs.onShow = [&](const auto&, auto answer) { result = std::move(answer); };
    files.chooseProject([&](const auto&) { ++delivered; });
    auto deliver = [&] {
        result(Paths{a.dir / "chosen.json"});
        REQUIRE(posted.size() == 1);
        posted.front()();
        posted.clear();
    };
    auto replace = [&] {
        REQUIRE(a.dispatcher->execute(
            {"project.new", json::Value::object(), {cmd::Origin::Type::Ui, "gui", {}}}));
    };
    SUBCASE("unchanged revision delivers without a second prompt") {
        deliver();
        CHECK(delivered == 1);
        CHECK_FALSE(a.root->popupOpen());
    }
    SUBCASE("replacement before the posted completion drops any dialog result") {
        files.ask({}, [&](auto) { ++delivered; });  // Save, import and folders too
        result(Paths{a.dir / "chosen.json"});
        replace();
        REQUIRE(posted.size() == 1);
        posted.front()();
        CHECK(delivered == 0);
        CHECK(notice.find("project changed") != std::string::npos);
    }
    SUBCASE("Open asks again for edits after the first discard decision") {
        a.key("Ctrl+T");
        deliver();
        CHECK(delivered == 0);
        a.root->frame(false);
        REQUIRE(a.root->click("file.confirm.cancel"));
        CHECK(delivered == 0);
    }
    SUBCASE("a fresh discard decision permits Open") {
        a.key("Ctrl+T");
        deliver();
        a.root->frame(false);
        REQUIRE(a.root->click("file.confirm.discard"));
        CHECK(delivered == 1);
    }
    SUBCASE("replacement during the renewed prompt still drops Open") {
        a.key("Ctrl+T");
        deliver();
        replace();
        a.root->frame(false);
        REQUIRE(a.root->click("file.confirm.discard"));
        CHECK(delivered == 0);
        CHECK(notice.find("project changed") != std::string::npos);
    }
}

TEST_CASE("file actions: instrument saves keep the suffix and guard the native answer") {
    App a;
    REQUIRE(a.ok);
    std::vector<std::function<void()>> posted;
    gui::NativeDialogs::Answer answer;
    std::filesystem::path suggestion;
    std::string path;
    a.post = [&](auto work) { posted.push_back(std::move(work)); };
    a.dialogs.onShow = [&](const auto& request, auto done) {
        suggestion = request.start;
        answer = std::move(done);
    };
    gui::FileActions files(*a.root, *a.actions, a.dialogs, a.post);
    files.chooseInstrument("Beat / Reed:2", [&](auto chosen) { path = std::move(chosen); });
    CHECK(suggestion.filename() == "Beat - Reed-2.instrument");
    REQUIRE(answer);
    auto picked = a.dir / "Stage 1.4";
    bool stale = false;
    SUBCASE("add extension") {}
    SUBCASE("already named") { picked += ".instrument"; }
    SUBCASE("the project changes before delivery") { stale = true; }
    answer(Paths{picked});
    REQUIRE(posted.size() == 1);
    CHECK(path.empty());
    if (stale) a.exec("project.new");
    posted.front()();
    if (stale)
        CHECK(path.empty());
    else
        CHECK(std::filesystem::path(path) == a.dir / "Stage 1.4.instrument");
}

TEST_CASE("file actions: stale discard buttons cannot affect a replacement project") {
    engine::DummyBackend backend({.mode = engine::DummyBackend::Mode::Manual});
    App a;
    REQUIRE(a.ok);
    const char* button = "file.confirm.discard";
    bool saveAsCompletion = false, recording = false;
    SUBCASE("Save") { button = "file.confirm.save"; }
    SUBCASE("Don't save") {}
    SUBCASE("Cancel") { button = "file.confirm.cancel"; }
    SUBCASE("Save As completion") { saveAsCompletion = true; }
    SUBCASE("a stale decision must not stop the replacement's recording") { recording = true; }
    std::vector<std::function<void()>> posted;
    gui::NativeDialogs::Answer saveAnswer;
    a.post = [&](auto work) { posted.push_back(std::move(work)); };
    a.dialogs.onShow = [&](const auto&, auto done) { saveAnswer = std::move(done); };
    gui::FileActions files(*a.root, *a.actions, a.dialogs, a.post);
    a.key("Ctrl+T");
    const auto version = a.app->head().version;
    REQUIRE(a.actions->run("ui.file.new"));
    if (saveAsCompletion) {
        a.root->frame(false);
        REQUIRE(a.root->click("file.confirm.save"));
        REQUIRE(saveAnswer);
    }
    a.exec("project.new");
    a.exec("track.add", R"({"name":"Replacement"})");
    // Reused version/branch values must not disguise the new project.
    REQUIRE(a.app->head().version == version);
    const auto generation = a.app->projectGeneration();
    saveAs(a, files, a.dir / "replacement");
    const auto path = a.app->projectPath();
    REQUIRE_FALSE(path.empty());
    REQUIRE(writeFileAtomic(path, "external contents"));
    if (recording) {
        REQUIRE(a.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256, .inputs = 2},
                                   {.anticipative = false}));
        a.exec("track.set", R"({"track":"tr_1","armed":true,"record_input":[1,2]})");
        a.exec("transport.record");
        backend.run(2);
    }
    std::string notice;
    a.notices.onError = [&](const auto& message) { notice = message; };
    a.root->frame(false);
    if (saveAsCompletion) {
        saveAnswer(Paths{a.dir / "stale-save"});
        REQUIRE(posted.size() == 1);
        posted.front()();
        CHECK_FALSE(std::filesystem::exists(a.dir / "stale-save"));
    } else {
        REQUIRE(a.root->click(button));
    }
    CHECK(a.app->projectGeneration() == generation);
    CHECK(a.tracks() == 2);
    REQUIRE(readTextFile(path));
    CHECK(*readTextFile(path) == "external contents");
    CHECK(notice == "The project changed while the dialog was open. Please try again.");
    CHECK_FALSE(a.root->popupOpen());
    if (recording) {
        CHECK(a.app->engine()->recording());
        a.exec("transport.stop");
        a.app->stopEngine();
    }
}

TEST_CASE("file actions: a late recording renews the discard decision before saving or leaving") {
    engine::DummyBackend backend({.mode = engine::DummyBackend::Mode::Manual});
    App a;
    REQUIRE(a.ok);
    const cmd::Origin origin{cmd::Origin::Type::Ui, "gui", {}};
    const char* button = "file.confirm.save";
    bool stopFails = false, saveAsCompletion = false;
    SUBCASE("Save") {}
    SUBCASE("Don't save") { button = "file.confirm.discard"; }
    SUBCASE("a Stop error aborts") { stopFails = true; }
    SUBCASE("Save As completion") { saveAsCompletion = true; }
    REQUIRE(a.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256, .inputs = 2},
                               {.anticipative = false}));
    a.exec("track.add", R"({"name":"Recorded"})", origin);
    a.exec("track.set", R"({"track":"tr_1","armed":true,"record_input":[1,2]})", origin);
    gui::NativeDialogs::Answer saveAnswer;
    std::vector<std::function<void()>> posted;
    a.post = [&](auto work) { posted.push_back(std::move(work)); };
    a.dialogs.onShow = [&](const auto&, auto done) { saveAnswer = std::move(done); };
    gui::FileActions files(*a.root, *a.actions, a.dialogs, a.post);
    auto answerSave = [&] {
        saveAnswer(Paths{a.dir / "recorded"});
        REQUIRE(posted.size() == 1);
        auto task = std::move(posted.back());
        posted.clear();
        task();
        endSave(a, files);
        for (const auto& next : std::exchange(posted, {})) next();  // what waited for the save
    };
    if (!saveAsCompletion) saveAs(a, files, a.dir / "recorded");
    a.exec("track.set", R"({"track":"tr_1","name":"Changed"})", origin);
    bool quit = false;
    files.registerQuit([&] { quit = true; });
    REQUIRE(a.actions->run("ui.quit"));
    REQUIRE(a.root->popupOpen());
    if (saveAsCompletion) {
        a.root->frame(false);
        REQUIRE(a.root->click("file.confirm.save"));
        REQUIRE(saveAnswer);
    }
    a.exec("transport.record", "{}", origin);
    backend.run(2);
    a.root->frame(false);
    std::string error;
    a.notices.onError = [&](const auto& text) { error = text; };
    REQUIRE(a.dispatcher->guarded(
        [&](const cmd::Invocation& call) -> Status {
            if (stopFails && call.command == "transport.stop")
                return Error("test.stop", "cannot stop recording");
            return {};
        },
        [&]() -> Result<json::Value> {
            if (saveAsCompletion)
                answerSave();
            else
                REQUIRE(a.root->click(button));
            return json::Value::object();
        }));
    CHECK_FALSE(quit);
    if (stopFails) {
        CHECK(a.app->engine()->recording());
        CHECK(error.find("cannot stop recording") != std::string::npos);
        a.exec("transport.stop", "{}", origin);
    } else {
        CHECK_FALSE(a.app->engine()->recording());
        CHECK(a.app->head().items.size() == 1);
        REQUIRE(a.root->find("file.confirm"));
        if (saveAsCompletion) {
            CHECK(a.app->projectPath().empty());
            CHECK_FALSE(std::filesystem::exists(a.dir / "recorded" / "recorded.json"));
        }
        a.root->frame(false);
        REQUIRE(a.root->click(button));
        if (saveAsCompletion) answerSave();
        CHECK(quit);
        if (std::string_view(button) == "file.confirm.save") {
            const auto saved = requireValue(readTextFile(a.app->projectPath()));
            CHECK(json::parse(saved).value()["items"].size() == 1);
        }
    }
    a.app->stopEngine();
}

TEST_CASE("file actions: changed versions and branches renew the discard decision") {
    App a;
    REQUIRE(a.ok);
    gui::FileActions files(*a.root, *a.actions, a.dialogs, a.post);
    a.key("Ctrl+T");
    bool continued = false;
    files.confirmDiscard("Quit?", [&] { continued = true; });
    SUBCASE("an edit followed by a save still changes the decision") {
        REQUIRE(a.dispatcher->execute(
            {"track.add", json::parse(R"({"name":"Late edit"})").value(), {}}));
        saveAs(a, files, a.dir / "saved");
        REQUIRE_FALSE(files.unsaved.dirty());
    }
    SUBCASE("a branch switch can leave the head version unchanged") {
        const auto version = a.app->head().version;
        REQUIRE(a.dispatcher->execute(
            {"branch.create", json::parse(R"({"name":"same-head"})").value(), {}}));
        CHECK(a.app->head().version == version);
    }
    a.root->frame(false);
    REQUIRE(a.root->click("file.confirm.discard"));
    CHECK_FALSE(continued);
    REQUIRE(a.root->find("file.confirm"));
    a.root->frame(false);
    REQUIRE(a.root->click("file.confirm.discard"));
    CHECK(continued);
}

void addCaptureClip(App& a) {
    a.exec("track.add", R"({"type":"channel","name":"Drums"})");
    a.exec("scene.add", R"({"name":"Intro"})");
    a.exec("clip.add",
           R"({"track":"tr_1","scene":"sc_1","notation":"voice d; 1: C2:q D2:q C2:q D2:q"})");
}

void hearCapture(App& a, gui::CaptureControl& capture) {
    a.exec("launch.clip", R"({"clip":"cl_1"})");
    // Two bars cover the launch quantization and a second of captured sound.
    for (int i = 0; i < 100; ++i) {
        a.advancePlayback();
        a.app->tick();
        capture.service();
        const auto c = a.app->captures().current();
        if (c && !c->capture.launches.empty() && c->capture.frames > 48000) return;
    }
    FAIL("the launched clip did not reach the capture");
}

TEST_CASE(
    "file actions: Quit commits the launcher's take; a refused one is named, Cancel keeps it") {
    // The unsaved-work question finalizes a launcher capture as Stop does a
    // recording: committed, one undo step, then the usual question. Only a
    // take whose commit is refused is named (what is lost), even on a clean
    // project; a take whose commit the user undid is declined, not counted.
    App a;
    REQUIRE(a.ok);
    gui::FileActions files(*a.root, *a.actions, a.dialogs, a.post);
    gui::CaptureControl capture(*a.app, *a.dispatcher);
    files.unsaved.setCapture(&capture);
    bool quit = false;
    files.registerQuit([&] { quit = true; });
    addCaptureClip(a);
    a.exec("item.add",
           R"({"track":"tr_1","bar":1,"notation":"voice d; 1: C2:w | C2:w | C2:w | C2:w"})");
    const std::string item = a.app->head().items.begin()->id.str();
    const bool locked = [&] {
        bool lock = false;
        SUBCASE("committed") {}
        SUBCASE("refused") { lock = true; }
        return lock;
    }();
    if (locked) a.exec("item.set", R"({"item":")" + item + R"(","locked":true})");
    saveAs(a, files, a.dir / "capture");
    REQUIRE_FALSE(files.unsaved.dirty());
    a.startManualPlayback();
    REQUIRE(capture.set(true));
    hearCapture(a, capture);
    const std::uint64_t before = a.app->head().version;
    REQUIRE(a.actions->run("ui.quit"));
    CHECK_FALSE(quit);
    CHECK_FALSE(capture.lit());
    a.root->frame(false);
    REQUIRE(a.root->find("file.confirm"));
    const std::string text = a.root->find("file.confirm.text")->valueText();
    INFO(text);
    if (!locked) {
        // Committed before the question, which is the usual one.
        CHECK(a.app->head().version == before + 1);
        CHECK_FALSE(a.app->captures().uncommitted());
        CHECK(text == "The project has unsaved changes.");
        REQUIRE(a.root->click("file.confirm.discard"));
        CHECK(quit);
    } else {
        // Refused: nothing written, the project still clean, the take named
        // in the dialog's words (the code and the model, not the message).
        // Nothing to save: Quit or Cancel, Cancel focused.
        CHECK(a.app->head().version == before);
        CHECK_FALSE(files.unsaved.dirty());
        CHECK(text.rfind("The launcher take (bar", 0) == 0);
        CHECK(text.find("could not be committed: the item at bar 1 on Drums is locked. It will "
                        "be lost.") != std::string::npos);
        CHECK(text.find("Save") == std::string::npos);
        CHECK(text.find("unsaved changes") == std::string::npos);
        CHECK(text.find(item) == std::string::npos);        // names, never ids
        CHECK(text.find("item.set") == std::string::npos);  // never the hint
        CHECK(a.root->find("file.confirm.save") == nullptr);
        REQUIRE(a.root->find("file.confirm.discard"));
        CHECK(a.root->find("file.confirm.discard")->valueText() == "Quit");
        CHECK(a.root->focused() == a.root->find("file.confirm.cancel"));
        REQUIRE(a.root->click("file.confirm.cancel"));
        CHECK_FALSE(quit);
        CHECK(a.app->captures().uncommitted());
        // With unsaved changes too, Save / Don't save / Cancel, and the
        // take's line says Save keeps the project without it.
        a.exec("track.add", R"({"type":"channel","name":"Bass"})");
        REQUIRE(a.actions->run("ui.quit"));
        a.root->frame(false);
        const std::string both = a.root->find("file.confirm.text")->valueText();
        INFO(both);
        CHECK(both.rfind("The project has unsaved changes. The launcher take (", 0) == 0);
        CHECK(both.find("It will be lost; Save saves the project without it.") !=
              std::string::npos);
        REQUIRE(a.root->find("file.confirm.save"));
        CHECK(a.root->find("file.confirm.discard")->valueText() == "Don't save");
        REQUIRE(a.root->click("file.confirm.cancel"));
        CHECK_FALSE(quit);
        // Unlocked meanwhile: the next Quit commits it, and asks as usual.
        a.exec("item.set", R"({"item":")" + item + R"(","locked":false})");
        REQUIRE(a.actions->run("ui.quit"));
        a.root->frame(false);
        CHECK_FALSE(a.app->captures().uncommitted());
        CHECK(a.root->find("file.confirm.text")->valueText() == "The project has unsaved changes.");
        REQUIRE(a.root->click("file.confirm.discard"));
        CHECK(quit);
    }
    a.exec("engine.stop", "{}");
    a.root->setContent(std::make_unique<ui::Node>("detached"));
}

TEST_CASE("file actions: a take whose commit was undone is not counted by Quit") {
    App a;
    REQUIRE(a.ok);
    gui::FileActions files(*a.root, *a.actions, a.dialogs, a.post);
    gui::CaptureControl capture(*a.app, *a.dispatcher);
    files.unsaved.setCapture(&capture);
    bool quit = false;
    files.registerQuit([&] { quit = true; });
    addCaptureClip(a);
    saveAs(a, files, a.dir / "declined");
    a.startManualPlayback();
    REQUIRE(capture.set(true));
    hearCapture(a, capture);
    REQUIRE(capture.set(false));
    for (int i = 0; i < 100 && capture.lit(); ++i) {
        a.advancePlayback();
        a.app->tick();
        capture.service();
    }
    REQUIRE_FALSE(capture.lit());  // quantized end, then commit
    a.exec("transport.stop", "{}");
    REQUIRE_FALSE(a.app->captures().uncommitted());  // committed by the toggle's end
    a.exec("history.undo", "{}");
    REQUIRE(a.app->captures().current()->commit == engine::CaptureCommit::Undone);
    // Saved as undone: only the declined take could make Quit ask.
    saveAs(a, files, a.dir / "declined");
    REQUIRE(a.app->captures().current()->commit == engine::CaptureCommit::Undone);
    REQUIRE_FALSE(files.unsaved.dirty());
    const std::uint64_t undone = a.app->head().version;
    REQUIRE(a.actions->run("ui.quit"));
    CHECK(quit);  // no question: the project is clean and the take declined
    CHECK(a.app->head().version == undone);
    a.exec("engine.stop", "{}");
    a.root->setContent(std::make_unique<ui::Node>("detached"));
}

TEST_CASE("file dialogs: Open asks again for a capture begun or refused while the dialog is open") {
    // The question before the dialog finalized the capture; one that starts
    // while the native dialog is open (an agent's) is finalized and asked about
    // again before project.open, and a take refused meanwhile is named.
    App a;
    REQUIRE(a.ok);
    std::vector<std::function<void()>> posted;
    a.post = [&](auto work) { posted.push_back(std::move(work)); };
    gui::FileActions files(*a.root, *a.actions, a.dialogs, a.post);
    gui::CaptureControl capture(*a.app, *a.dispatcher);
    files.unsaved.setCapture(&capture);
    addCaptureClip(a);
    a.exec("item.add",
           R"({"track":"tr_1","bar":1,"notation":"voice d; 1: C2:w | C2:w | C2:w | C2:w"})");
    const std::string item = a.app->head().items.begin()->id.str();
    const bool refusedMeanwhile = [&] {
        bool refuse = false;
        SUBCASE("an agent's capture runs while the dialog is open") {}
        SUBCASE("the pane's take is refused while the dialog is open") { refuse = true; }
        return refuse;
    }();
    if (refusedMeanwhile) a.exec("item.set", R"({"item":")" + item + R"(","locked":true})");
    saveAs(a, files, a.dir / "open-capture");
    REQUIRE_FALSE(files.unsaved.dirty());
    a.startManualPlayback();
    // Open's question found nothing to ask: the native dialog opens.
    int delivered = 0;
    gui::NativeDialogs::Answer result;
    a.dialogs.onShow = [&](const auto&, auto answer) { result = std::move(answer); };
    files.chooseProject([&](const auto&) { ++delivered; });
    // Meanwhile a capture runs: an agent's, or the pane's own, which a stop
    // ends and whose commit the lock refuses.
    if (refusedMeanwhile)
        REQUIRE(capture.set(true));
    else
        a.exec("launch.capture", R"({"on":true})");
    hearCapture(a, capture);
    const std::uint64_t before = a.app->head().version;
    if (refusedMeanwhile) {
        a.exec("transport.stop", "{}");
        a.app->tick();
        capture.service();
        REQUIRE(capture.kept());
        REQUIRE(a.app->head().version == before);
    }
    // The file is chosen: not opened unasked.
    result(Paths{a.dir / "other.json"});
    REQUIRE(posted.size() == 1);
    posted.front()();
    posted.clear();
    CHECK(delivered == 0);
    a.root->frame(false);
    REQUIRE(a.root->find("file.confirm"));
    const std::string text = a.root->find("file.confirm.text")->valueText();
    INFO(text);
    if (!refusedMeanwhile) {
        // Finalized: the agent's take committed, then the usual question.
        CHECK_FALSE(capture.lit());
        CHECK(a.app->head().version == before + 1);
        CHECK(text == "The project has unsaved changes.");
    } else {
        CHECK(text.rfind("The launcher take (", 0) == 0);
        CHECK(text.find("the item at bar 1 on Drums is locked") != std::string::npos);
        CHECK(a.root->find("file.confirm.discard")->valueText() == "Open");
    }
    REQUIRE(a.root->click("file.confirm.discard"));
    CHECK(delivered == 1);
    a.exec("engine.stop", "{}");
    a.root->setContent(std::make_unique<ui::Node>("detached"));
}

TEST_CASE("file actions: an unwritten music draft is asked about, also in a clean project") {
    App a;
    REQUIRE(a.ok);
    gui::FileActions files(*a.root, *a.actions, a.dialogs, a.post);
    std::string draft = "draft:1";
    files.unsaved.setMusicDraft([&] { return draft; });
    bool quit = false;
    files.registerQuit([&] { quit = true; });
    const auto text = [&] {
        a.root->frame(false);
        REQUIRE(a.root->find("file.confirm"));
        return a.root->find("file.confirm.text")->valueText();
    };
    REQUIRE_FALSE(files.unsaved.dirty());
    SUBCASE("without a draft a clean project quits unasked") {
        draft.clear();
        REQUIRE(a.actions->run("ui.quit"));
        CHECK(quit);
    }
    SUBCASE("without a draft the usual question is unchanged") {
        draft.clear();
        a.key("Ctrl+T");
        REQUIRE(a.actions->run("ui.quit"));
        CHECK(text() == "The project has unsaved changes.");
        CHECK(a.root->find("file.confirm.save")->valueText() == "Save");
    }
    SUBCASE("a publication that is still running warns before quitting") {
        draft = "writing:jb_1:2";
        REQUIRE(a.actions->run("ui.quit"));
        CHECK(text().find("still being written") != std::string::npos);
        CHECK(a.root->focused() == a.root->find("file.confirm.cancel"));
        REQUIRE(a.root->click("file.confirm.cancel"));
        CHECK_FALSE(quit);
    }
    SUBCASE("clean project: nothing to save, Cancel returns to the code") {
        REQUIRE(a.actions->run("ui.quit"));
        CHECK_FALSE(quit);
        const std::string asked = text();
        CHECK(asked.find("music code has not been written as a take") != std::string::npos);
        CHECK(asked.find("Cancel to go back and write a take") != std::string::npos);
        CHECK(asked.find("unsaved changes") == std::string::npos);
        CHECK(a.root->find("file.confirm.save") == nullptr);
        CHECK(a.root->find("file.confirm.discard")->valueText() == "Quit");
        CHECK(a.root->focused() == a.root->find("file.confirm.cancel"));
        CHECK_FALSE(files.unsaved.dirty());  // the draft is no project change
        REQUIRE(a.root->click("file.confirm.cancel"));
        CHECK_FALSE(quit);
        REQUIRE(a.actions->run("ui.quit"));
        (void)text();
        REQUIRE(a.root->click("file.confirm.discard"));
        CHECK(quit);
    }
    SUBCASE("New asks too") {
        const auto generation = a.app->projectGeneration();
        REQUIRE(a.actions->run("ui.file.new"));
        CHECK(text().find("music code") != std::string::npos);
        CHECK(a.app->projectGeneration() == generation);
        REQUIRE(a.root->click("file.confirm.discard"));
        CHECK(a.app->projectGeneration() != generation);
    }
    SUBCASE("with project changes, Save says it saves only those") {
        saveAs(a, files, a.dir / "drafted");
        a.key("Ctrl+T");
        REQUIRE(files.unsaved.dirty());
        REQUIRE(a.actions->run("ui.quit"));
        const std::string asked = text();
        CHECK(asked.rfind("The project has unsaved changes. Your music code", 0) == 0);
        CHECK(asked.find("includes only completed takes") != std::string::npos);
        CHECK(a.root->find("file.confirm.save")->valueText() == "Save project");
        CHECK(a.root->find("file.confirm.discard")->valueText() == "Don't save");
        REQUIRE(a.root->click("file.confirm.save"));
        CHECK(quit);
        CHECK_FALSE(files.unsaved.dirty());
        CHECK(draft == "draft:1");
    }
    SUBCASE("an open popup holds Quit") {
        a.root->openPopup(std::make_unique<ui::Node>("other.popup"), {});
        REQUIRE(a.actions->run("ui.quit"));
        CHECK_FALSE(quit);
        CHECK(a.root->find("other.popup"));
    }
    SUBCASE("a suppressed prompt goes ahead") {
        files.confirmDiscard("Quit?", [&] { quit = true; }, false);
        CHECK(quit);
    }
}

TEST_CASE("file actions: a music draft revised while a question is open is asked about again") {
    App a;
    REQUIRE(a.ok);
    gui::NativeDialogs::Answer dialogAnswer;
    a.dialogs.onShow = [&](const auto&, auto done) { dialogAnswer = std::move(done); };
    gui::FileActions files(*a.root, *a.actions, a.dialogs, a.post);
    std::string draft = "draft:1";
    files.unsaved.setMusicDraft([&] { return draft; });
    int continued = 0;
    const auto ask = [&] { files.confirmDiscard("Quit?", [&] { ++continued; }); };
    const auto click = [&](const char* button) {
        a.root->frame(false);
        REQUIRE(a.root->click(button));
    };
    SUBCASE("the discard button") {
        ask();
        draft = "draft:2";
        click("file.confirm.discard");
        CHECK(continued == 0);
        REQUIRE(a.root->find("file.confirm"));
        click("file.confirm.discard");
        CHECK(continued == 1);
    }
    SUBCASE("a draft begun during the usual question") {
        draft.clear();
        a.key("Ctrl+T");
        ask();
        draft = "draft:1";
        click("file.confirm.discard");
        CHECK(continued == 0);
        REQUIRE(a.root->find("file.confirm.text"));
        CHECK(a.root->find("file.confirm.text")->valueText().find("music code") !=
              std::string::npos);
    }
    SUBCASE("a draft cleared meanwhile needs no second question") {
        ask();
        draft.clear();
        click("file.confirm.discard");
        CHECK(continued == 1);
        CHECK_FALSE(a.root->popupOpen());
    }
    SUBCASE("Save As: nothing is saved or left until the new revision is decided") {
        a.key("Ctrl+T");
        ask();
        click("file.confirm.save");
        REQUIRE(dialogAnswer);
        draft = "draft:2";
        dialogAnswer(Paths{a.dir / "drafted"});
        CHECK(continued == 0);
        CHECK(a.app->projectPath().empty());
        click("file.confirm.save");
        dialogAnswer(Paths{a.dir / "drafted"});
        endSave(a, files);
        CHECK(continued == 1);
        CHECK_FALSE(a.app->projectPath().empty());
    }
    SUBCASE("Open's native dialog") {
        files.chooseProject([&](const auto&) { ++continued; });
        SUBCASE("an unchanged draft was already decided") {
            dialogAnswer(Paths{a.dir / "other.json"});
            CHECK(continued == 1);
        }
        SUBCASE("a revised one is asked about") {
            draft = "draft:2";
            dialogAnswer(Paths{a.dir / "other.json"});
            CHECK(continued == 0);
            click("file.confirm.cancel");
            CHECK(continued == 0);
        }
    }
    SUBCASE("other dialogs do not ask") {
        files.ask({}, [&](auto) { ++continued; });
        draft = "draft:2";
        dialogAnswer(Paths{a.dir / "other.json"});
        CHECK(continued == 1);
    }
}

TEST_CASE("file actions: leaving while the project is still being saved waits, or gives it up") {
    App a;
    REQUIRE(a.ok);
    std::string said, error;
    a.notices.onSay = [&](const auto& text) { said = text; };
    a.notices.onError = [&](const auto& text) { error = text; };
    gui::FileActions files(*a.root, *a.actions, a.dialogs, a.post);
    bool quit = false;
    files.registerQuit([&] { quit = true; });
    const auto file = a.dir / "song" / "song.json";
    const auto answer = [&](const char* button) {
        a.root->frame(false);
        REQUIRE(a.root->click(button));
    };
    a.key("Ctrl+T");
    const std::size_t tracks = a.tracks();
    CHECK(files.progress().empty());
    a.holdJobs = true;
    files.saveAs(a.dir / "song");
    CHECK(files.progress() == "Saving song.json… 0%");
    files.poll();
    CHECK(files.unsaved.dirty());
    REQUIRE(a.actions->run("ui.quit"));
    CHECK_FALSE(quit);
    a.root->frame(false);
    REQUIRE(a.root->find("file.confirm.text"));
    CHECK(a.root->find("file.confirm.text")->valueText() ==
          "The project is still being saved as song.json.");
    SUBCASE("Save waits for it") {
        answer("file.confirm.save");
        files.poll();
        CHECK_FALSE(quit);
        endSave(a, files);
        CHECK(quit);
        CHECK(a.app->projectPath() == file);
        CHECK_FALSE(files.unsaved.dirty());
        CHECK(said == "Saved song.json");
        CHECK(files.progress().empty());
    }
    SUBCASE("Don't save cancels it") {
        answer("file.confirm.discard");
        CHECK(quit);
        endSave(a, files);
        CHECK_FALSE(std::filesystem::exists(file));
        CHECK(a.app->projectPath().empty());
        CHECK(files.unsaved.dirty());
        CHECK(said == "Save cancelled");
    }
    SUBCASE("Cancel stays, and the save goes on") {
        answer("file.confirm.cancel");
        endSave(a, files);
        CHECK_FALSE(quit);
        CHECK(a.app->projectPath() == file);
    }
    SUBCASE("Cancel takes an earlier Save back") {
        answer("file.confirm.save");
        REQUIRE(a.actions->run("ui.quit"));
        answer("file.confirm.cancel");
        endSave(a, files);
        CHECK_FALSE(quit);
        CHECK(a.app->projectPath() == file);
    }
    SUBCASE("a save that fails keeps the project open") {
        REQUIRE(writeFileAtomic(a.dir / "song", "a file where the folder is to be"));
        answer("file.confirm.save");
        a.releaseJobs();
        CHECK_FALSE(a.app->finishSave());
        files.poll();
        CHECK_FALSE(quit);
        CHECK(error.starts_with("Save: "));
        CHECK(files.unsaved.dirty());
        CHECK(a.tracks() == tracks);
    }
    SUBCASE("what was done meanwhile is saved, and whether to leave it is asked again") {
        answer("file.confirm.save");
        a.key("Ctrl+T");
        endSave(a, files);
        CHECK_FALSE(quit);
        CHECK_FALSE(files.unsaved.dirty());
        CHECK(json::parse(requireValue(readTextFile(file))).value()["tracks"].size() ==
              a.app->head().tracks.size());
        answer("file.confirm.discard");
        CHECK(quit);
    }
    SUBCASE("a new project gives way to the save") {
        answer("file.confirm.cancel");
        REQUIRE(a.actions->run("ui.file.new"));
        answer("file.confirm.save");
        const auto generation = a.app->projectGeneration();
        endSave(a, files);
        CHECK(a.app->projectGeneration() != generation);
        CHECK(a.app->projectPath().empty());
        CHECK(std::filesystem::exists(file));
    }
}

TEST_CASE("file actions: Save As in the background leaves the project's own file in use") {
    App a;
    REQUIRE(a.ok);
    std::string error;
    a.notices.onError = [&](const auto& text) { error = text; };
    int dialogs = 0;
    a.dialogs.onShow = [&](const auto&, auto) { ++dialogs; };
    gui::FileActions files(*a.root, *a.actions, a.dialogs, a.post);
    bool quit = false;
    files.registerQuit([&] { quit = true; });
    const auto cancelGreyed = [&] {
        const auto* action = a.actions->registry().find("ui.file.save_cancel");
        REQUIRE(action);
        return !action->enabled(a.actions->context());
    };
    saveAs(a, files, a.dir / "first");
    const auto first = a.dir / "first" / "first.json", second = a.dir / "second" / "second.json";
    CHECK(cancelGreyed());
    a.holdJobs = true;
    files.saveAs(a.dir / "second");
    CHECK_FALSE(cancelGreyed());
    SUBCASE("Save writes it meanwhile") {
        a.key("Ctrl+T");
        REQUIRE(a.actions->run("ui.file.save"));
        CHECK(json::parse(requireValue(readTextFile(first))).value()["tracks"].size() ==
              a.app->head().tracks.size());
        CHECK(a.app->projectPath() == first);
        endSave(a, files);
        CHECK(a.app->projectPath() == second);
    }
    SUBCASE("a second one is refused before it asks where") {
        REQUIRE(a.actions->run("ui.file.save_as"));
        CHECK(dialogs == 0);
        CHECK(error.find("still being saved as second.json") != std::string::npos);
        endSave(a, files);
    }
    SUBCASE("it can be cancelled") {
        REQUIRE(a.actions->run("ui.file.save_cancel"));
        CHECK(cancelGreyed());
        endSave(a, files);
        CHECK(a.app->projectPath() == first);
        CHECK_FALSE(std::filesystem::exists(second.parent_path()));
    }
    SUBCASE("Quit asks about it, though nothing else is unsaved") {
        CHECK_FALSE(files.unsaved.dirty());
        REQUIRE(a.actions->run("ui.quit"));
        CHECK_FALSE(quit);
        a.root->frame(false);
        REQUIRE(a.root->click("file.confirm.save"));
        SUBCASE("done") {
            endSave(a, files);
            CHECK(quit);
            CHECK(std::filesystem::exists(second));
        }
        SUBCASE("failed: it stays") {
            REQUIRE(writeFileAtomic(second.parent_path(), "a file where the folder is to be"));
            a.releaseJobs();
            CHECK_FALSE(a.app->finishSave());
            files.poll();
            CHECK_FALSE(quit);
            CHECK(a.app->projectPath() == first);
        }
    }
}

TEST_CASE("file actions: a save by somebody else leaves nothing unsaved, until it is undone") {
    App a;
    REQUIRE(a.ok);
    gui::FileActions files(*a.root, *a.actions, a.dialogs, a.post);
    a.key("Ctrl+T");
    REQUIRE(files.unsaved.dirty());
    const auto path = json::Value::object({{"path", (a.dir / "agent.json").string()}});
    a.exec("project.save", json::writeCompact(path));
    CHECK_FALSE(files.unsaved.dirty());
    // Back to the version that was nobody's work: the file has the other one.
    a.key("Ctrl+Z");
    CHECK(files.unsaved.dirty());
}

TEST_CASE("file actions: registered Quit shares the popup and prompt policy") {
    App a;
    REQUIRE(a.ok);
    gui::FileActions files(*a.root, *a.actions, a.dialogs, a.post);
    bool quit = false;
    files.registerQuit([&] { quit = true; });
    SUBCASE("a clean project quits with an open popup") {
        a.root->openPopup(std::make_unique<ui::Node>("other.popup"), {});
        REQUIRE(a.actions->run("ui.quit"));
        CHECK(quit);
    }
    SUBCASE("unsaved work waits for an open popup and then asks") {
        a.key("Ctrl+T");
        a.root->openPopup(std::make_unique<ui::Node>("other.popup"), {});
        REQUIRE(a.actions->run("ui.quit"));
        CHECK_FALSE(quit);
        CHECK(a.root->find("other.popup"));
        a.root->closePopup();
        REQUIRE(a.actions->run("ui.quit"));
        CHECK_FALSE(quit);
        a.root->frame(false);
        REQUIRE(a.root->click("file.confirm.cancel"));
        CHECK_FALSE(quit);
    }
}

TEST_CASE("file actions: automation that is written is finished before a project is left") {
    engine::DummyBackend backend({.mode = engine::DummyBackend::Mode::Manual});
    App a;
    if (!a.ok) return;
    REQUIRE(a.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256},
                               {.anticipative = false}));
    const cmd::Origin origin{cmd::Origin::Type::Ui, "gui", {}};
    a.exec("track.add", R"({"name":"Written"})", origin);
    a.exec("env.add", R"({"track":"tr_1","param":"volume",
                          "points":[{"beat":0,"value":-6},{"beat":8,"value":-6}]})",
           origin);
    a.exec("env.set", R"({"env":"en_1","mode":"write"})", origin);
    gui::FileActions files(*a.root, *a.actions, a.dialogs, a.post);
    saveAs(a, files, a.dir / "written");
    const auto points = [&] {
        return a.app->head().envelopes.find({model::Kind::Envelope, 1})->points.size();
    };
    a.exec("transport.play", "{}", origin);
    backend.run(20);
    REQUIRE_FALSE(files.unsaved.dirty());
    CHECK_FALSE(files.unsaved.idle());
    bool quit = false;
    SUBCASE("Quit asks") {
        files.registerQuit([&] { quit = true; });
        REQUIRE(a.actions->run("ui.quit"));
        CHECK_FALSE(quit);
        CHECK(files.unsaved.dirty());
        CHECK(points() > 2);
        a.root->frame(false);
        REQUIRE(a.root->click("file.confirm.cancel"));
        CHECK_FALSE(quit);
    }
    SUBCASE("a run that asks nothing ends it") {
        files.registerQuit([&] { quit = true; }, false);
        REQUIRE(a.actions->run("ui.quit"));
        CHECK(quit);
        CHECK(points() > 2);
    }
    CHECK_FALSE(a.app->automation().passRuns());
    a.app->stopEngine();
}

TEST_CASE("file actions: recording is finalized before discard decisions") {
    engine::DummyBackend backend({.mode = engine::DummyBackend::Mode::Manual});
    App a;
    if (!a.ok) return;
    REQUIRE(a.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256, .inputs = 2},
                               {.anticipative = false}));
    const cmd::Origin origin{cmd::Origin::Type::Ui, "gui", {}};
    a.exec("track.add", R"({"name":"Recorded"})", origin);
    a.exec("track.set", R"({"track":"tr_1","armed":true,"record_input":[1,2]})", origin);
    gui::FileActions files(*a.root, *a.actions, a.dialogs, a.post);
    saveAs(a, files, a.dir / "recorded");
    REQUIRE_FALSE(files.unsaved.dirty());
    a.exec("transport.record", "{}", origin);
    backend.run(2);  // deterministic input, no device or wall-clock deadline
    REQUIRE(a.app->engine()->recording());
    REQUIRE_FALSE(files.unsaved.dirty());
    bool continued = false;
    SUBCASE("Stop errors prevent the continuation and are shown") {
        std::string error;
        a.notices.onError = [&](const std::string& text) { error = text; };
        REQUIRE(a.dispatcher->guarded(
            [](const cmd::Invocation& invocation) -> Status {
                if (invocation.command == "transport.stop")
                    return Error("test.stop", "cannot stop the recording");
                return {};
            },
            [&]() -> Result<json::Value> {
                files.confirmDiscard("Quit?", [&] { continued = true; });
                return json::Value::object();
            }));
        CHECK_FALSE(continued);
        CHECK_FALSE(a.root->popupOpen());
        CHECK(error.find("cannot stop the recording") != std::string::npos);
        CHECK(a.app->engine()->recording());
        a.exec("transport.stop", "{}", origin);
    }
    SUBCASE("registered Quit commits one undoable take and Cancel retains it") {
        files.registerQuit([&] { continued = true; });
        REQUIRE(a.actions->run("ui.quit"));
        CHECK_FALSE(continued);
        CHECK_FALSE(a.app->engine()->recording());
        CHECK(files.unsaved.dirty());
        CHECK(a.app->head().items.size() == 1);
        a.root->frame(false);
        REQUIRE(a.root->click("file.confirm.cancel"));
        CHECK_FALSE(continued);
        a.exec("history.undo", "{}", origin);
        CHECK(a.app->head().items.empty());
        CHECK_FALSE(files.unsaved.dirty());
    }
    SUBCASE("hidden Quit still finalizes recording with an open popup") {
        files.registerQuit([&] { continued = true; }, false);
        a.root->openPopup(std::make_unique<ui::Node>("other.popup"), {});
        REQUIRE(a.actions->run("ui.quit"));
        CHECK(continued);
        CHECK_FALSE(a.app->engine()->recording());
        CHECK(a.app->head().items.size() == 1);
        CHECK_FALSE(a.root->find("file.confirm"));
    }
    SUBCASE("New stops and prompts before replacing the project") {
        const auto generation = a.app->projectGeneration();
        REQUIRE(a.actions->run("ui.file.new"));
        CHECK_FALSE(a.app->engine()->recording());
        CHECK(a.app->head().items.size() == 1);
        CHECK(a.app->projectGeneration() == generation);
        a.root->frame(false);
        REQUIRE(a.root->click("file.confirm.discard"));
        CHECK(a.app->projectGeneration() != generation);
        CHECK(a.app->head().items.empty());
    }
    a.app->stopEngine();  // the borrowed backend outlives the running engine
}

TEST_CASE(
    "file actions: dirty tracking, save as, import (one undo step), confirm before discarding, "
    "open") {
    App a;
    if (!a.ok) return;
    std::vector<std::function<void()>> posted;
    a.post = [&](auto work) { posted.push_back(std::move(work)); };
    gui::FileActions files(*a.root, *a.actions, a.dialogs, a.post);
    CHECK_FALSE(files.unsaved.dirty());
    a.key("Ctrl+T");
    CHECK(files.unsaved.dirty());
    saveAs(a, files, a.dir / "song");  // the extension is added, in a folder of its own
    CHECK(std::filesystem::exists(a.dir / "song" / "song.json"));
    CHECK_FALSE(files.unsaved.dirty());
    // An edit on another branch is unsaved too, though main is as saved: the
    // file keeps every branch.
    a.exec("branch.create", R"({"name": "agent/claude/idea"})");
    a.exec("track.add", R"({"name": "Idea"})");
    a.exec("branch.switch", R"({"name": "main"})");
    CHECK(files.unsaved.dirty());
    saveAs(a, files, a.dir / "song");
    CHECK_FALSE(files.unsaved.dirty());

    // Import: one file onto the selected track; several onto new tracks, one undo step.
    audio::AudioData tone;
    tone.channels.assign(2, std::vector<float>(48000, 0.25f));
    for (const char* name : {"a.wav", "b.wav", "c.wav"})
        REQUIRE(
            writeFileAtomic(a.dir / name, std::span<const std::uint8_t>(*audio::encodeWav(tone))));
    const std::string track = a.app->head().tracks.begin()[1].id.str();  // the channel Ctrl+T added
    a.selection.selectTracks(ids({track}));
    gui::AudioEdit edits(a.actions->commands());
    files.startImport = [&](const auto& paths, auto onto, double beat, auto ended) {
        edits.import(paths, onto, beat, std::move(ended));
    };
    const auto import = [&](const std::vector<std::filesystem::path>& paths) {
        files.import(paths);
        while (!edits.underway().empty()) a.dispatcher->flushJobEvents();
        edits.poll();
    };
    import({a.dir / "a.wav"});
    std::size_t onTrack = 0;
    for (const auto& e : a.app->head().items) onTrack += e.value->track.str() == track;
    CHECK(onTrack == 1);
    const std::size_t tracks = a.tracks();
    import({a.dir / "b.wav", a.dir / "c.wav"});
    CHECK(a.tracks() == tracks + 2);
    a.key("Ctrl+Z");
    CHECK(a.tracks() == tracks);  // both imports undone together

    // Unsaved changes ask first; Cancel keeps them, Don't save goes ahead.
    CHECK(files.unsaved.dirty());
    bool went = false;
    files.confirmDiscard("Open another project?", [&] { went = true; });
    a.root->frame(false);
    REQUIRE(a.root->popupOpen());
    REQUIRE(a.root->click("file.confirm.cancel"));
    CHECK_FALSE(went);
    files.confirmDiscard("Open another project?", [&] { went = true; });
    a.root->frame(false);
    REQUIRE(a.root->click("file.confirm.discard"));
    CHECK(went);

    // A save whose plug-in state could not be read says so in a popup.
    json::Value saved =
        json::parse(
            R"({"path":"x","warnings":[{"code":"fx.state","path":"/fx/fx_1","message":)"
            R"("sfizz on Track 1: its current state could not be read (VST3 controller could not )"
            R"(save state); the state saved before is kept"}]})")
            .value();
    files.showSaveWarnings("project.save", saved);
    a.root->frame(false);
    REQUIRE(a.root->popupOpen());
    REQUIRE(a.root->find("file.warning.text"));
    REQUIRE(a.root->click("file.warning.ok"));
    CHECK_FALSE(a.root->popupOpen());
    files.showSaveWarnings("project.save", json::parse(R"({"path":"x"})").value());
    CHECK_FALSE(a.root->popupOpen());  // none: nothing to say

    files.openPath(a.dir / "song" / "song.json");
    CHECK_FALSE(files.unsaved.dirty());
    CHECK(a.app->projectPath() == a.dir / "song" / "song.json");
    CHECK(a.app->head().items.size() == 0);  // saved before the imports
}

TEST_CASE("save as gives each project a folder of its own") {
    namespace fs = std::filesystem;
    const fs::path home = fs::temp_directory_path() / "user" / "Documents" / "media";
    CHECK(gui::projectFolderPath(home / "Song", {}) == home / "Song" / "Song.json");
    CHECK(gui::projectFolderPath(home / "Song.json", {}) == home / "Song" / "Song.json");
    // A dot in the name is part of it; only .json is an extension.
    CHECK(gui::projectFolderPath(home / "Song v1.2", {}) == home / "Song v1.2" / "Song v1.2.json");
    CHECK(gui::projectFolderPath(home / "Song.JSON", {}) == home / "Song" / "Song.JSON");
    // Inside the project's own folder already: as chosen.
    CHECK(gui::projectFolderPath(home / "Song" / "Song.json", {}) == home / "Song" / "Song.json");
    App a;
    if (!a.ok) return;
    gui::FileActions files(*a.root, *a.actions, a.dialogs, a.post);
    saveAs(a, files, a.dir / "Song");
    REQUIRE(a.app->projectPath() == a.dir / "Song" / "Song.json");
    // A new name chosen from inside it goes beside it, not inside.
    CHECK(gui::projectFolderPath(a.dir / "Song" / "Mix", a.app->projectPath()) ==
          a.dir / "Mix" / "Mix.json");
    saveAs(a, files, a.dir / "Song" / "Mix.json");
    CHECK(a.app->projectPath() == a.dir / "Mix" / "Mix.json");
    // Saving as onto another existing project is refused.
    std::string error;
    a.notices.onError = [&](const std::string& message) { error = message; };
    saveAs(a, files, a.dir / "Song");
    CHECK(error.find("already exists") != std::string::npos);
    CHECK(a.app->projectPath() == a.dir / "Mix" / "Mix.json");
}

TEST_CASE("file actions: Save with undo history keeps main's undo steps in the file") {
    App a;
    if (!a.ok) return;
    gui::FileActions files(*a.root, *a.actions, a.dialogs, a.post);
    std::string error;
    a.notices.onError = [&](const std::string& message) { error = message; };
    // A project with a file: an edit, then File > Save with undo history.
    saveAs(a, files, a.dir / "Kept" / "Kept.json");
    const auto path = a.app->projectPath();
    REQUIRE_FALSE(path.empty());
    const std::size_t tracks = a.tracks();
    a.key("Ctrl+T");
    REQUIRE(a.tracks() == tracks + 1);
    REQUIRE(a.actions->run("ui.file.save_history"));
    CHECK(error.empty());
    CHECK(a.app->projectPath() == path);  // in place
    // Reopened, undo on main takes the edit back: its step was kept.
    auto open = json::Value::object({{"path", path.string()}});
    REQUIRE(a.dispatcher->execute({"project.open", open, {}}));
    REQUIRE(a.tracks() == tracks + 1);
    REQUIRE(a.dispatcher->execute({"history.undo", json::Value::object(), {}}));
    CHECK(a.tracks() == tracks);
    // A plain save keeps no undo history: after reopening there is nothing
    // to undo on main (the menu's entries differ).
    a.key("Ctrl+T");
    REQUIRE(a.actions->run("ui.file.save"));
    REQUIRE(a.dispatcher->execute({"project.open", open, {}}));
    CHECK_FALSE(a.dispatcher->execute({"history.undo", json::Value::object(), {}}));
    // The File menu lists it after Save as….
    const gui::ChromeLayout defaults = gui::ChromeLayout::defaults();
    const auto& file = defaults.menus.front();
    const auto at = std::find(file.items.begin(), file.items.end(), "ui.file.save_as");
    REQUIRE(at != file.items.end());
    REQUIRE(file.items.end() - at > 5);
    CHECK(*(at + 1) == "ui.file.save_history");
    CHECK(*(at + 2) == "ui.file.save_cancel");
    CHECK(*(at + 3) == "ui.music.instruments");
    CHECK(*(at + 4) == "ui.music.open_instrument");
    CHECK(*(at + 5) == "ui.file.collect_media");
}

TEST_CASE("file actions: the import dialog offers every type that can be imported") {
    App a;
    if (!a.ok) return;
    gui::FileActions files(*a.root, *a.actions, a.dialogs, a.post);
    std::vector<gui::NativeDialogs::Filter> filters;
    a.dialogs.onShow = [&](const auto& request, auto) { filters = request.filters; };
    REQUIRE(a.actions->run("ui.file.import"));
    REQUIRE(filters.size() == 3);  // all of them, audio, MIDI
    const auto offers = [](const gui::NativeDialogs::Filter& filter, std::string_view extension) {
        return (";" + std::string(filter.extensions) + ";")
                   .find(";" + std::string(extension) + ";") != std::string::npos;
    };
    for (const engine::ImportType& type : engine::importTypes()) {
        CAPTURE(type.extension);
        CHECK(offers(filters[0], type.extension));
        CHECK(offers(filters[1], type.extension) == !type.midi);
        CHECK(offers(filters[2], type.extension) == type.midi);
    }
    for (const char* extension : {"aiff", "aif", "ogg", "flac"})
        CHECK(offers(filters[1], extension));
}

TEST_CASE("file actions: project templates save, start a new project and delete") {
    App a;
    if (!a.ok) return;
    gui::FileActions files(*a.root, *a.actions, a.dialogs, a.post);
    const auto dir = a.app->options().projectTemplateDir;
    a.key("Ctrl+T");
    const std::size_t tracks = a.tracks();
    // File > Save template…: a name, then Save. A taken name asks once more.
    REQUIRE(a.actions->run("ui.file.template.save"));
    a.root->frame(false);
    CHECK(a.root->focused()->id() == "file.template.name");
    a.root->text("Band");
    REQUIRE(a.root->click("file.template.commit"));
    CHECK(std::filesystem::exists(dir / "Band" / "project.json"));
    CHECK_FALSE(a.root->popupOpen());
    CHECK(a.app->projectPath().empty());
    REQUIRE(a.actions->run("ui.file.template.save"));
    a.root->frame(false);
    a.root->text("Band");
    REQUIRE(a.root->click("file.template.commit"));
    REQUIRE(a.root->popupOpen());
    auto* status = dynamic_cast<ui::Label*>(a.root->find("file.template.status"));
    REQUIRE(status);
    CHECK(status->text() == "\"Band\" exists. Save again to replace it.");
    REQUIRE(a.root->click("file.template.commit"));
    CHECK_FALSE(a.root->popupOpen());
    saveAs(a, files, a.dir / "other");  // keeps the template untouched
    REQUIRE(a.actions->run("ui.file.template.save"));
    a.root->frame(false);
    a.root->text("Spare");
    a.root->key(SDLK_RETURN);

    // File > Load template…: a click starts a new, unsaved project from it.
    a.key("Ctrl+T");
    CHECK(a.tracks() == tracks + 1);
    REQUIRE(a.actions->run("ui.file.template.load"));
    a.root->frame(false);
    auto* list = dynamic_cast<ui::List*>(a.root->find("file.template.list"));
    REQUIRE(list);
    CHECK(list->count() == 2);
    a.root->frame(false);
    const ui::Rect r = list->bounds();
    const ui::Point first{r.x + 10, r.y + 8};
    a.root->pointer({ui::PointerEvent::Type::Down, first, 1});
    a.root->pointer({ui::PointerEvent::Type::Up, first, 1});
    a.root->frame(false);
    REQUIRE(a.root->click("file.confirm.discard"));  // the unsaved Ctrl+T
    CHECK(a.tracks() == tracks);
    CHECK(a.app->projectPath().empty());
    CHECK_FALSE(files.unsaved.dirty());

    // A right click deletes one (here "Band", the first).
    REQUIRE(a.actions->run("ui.file.template.load"));
    a.root->frame(false);
    a.root->pointer({ui::PointerEvent::Type::Down, first, 3});
    a.root->pointer({ui::PointerEvent::Type::Up, first, 3});
    a.root->frame(false);
    REQUIRE(a.root->click("file.template.context"));  // its one item, Delete
    a.root->frame(false);
    CHECK_FALSE(std::filesystem::exists(dir / "Band" / "project.json"));
    CHECK(std::filesystem::exists(dir / "Spare" / "project.json"));
    list = dynamic_cast<ui::List*>(a.root->find("file.template.list"));
    REQUIRE(list);
    CHECK(list->count() == 1);
}

TEST_CASE("file actions: track templates save the selected track, add it back and delete") {
    App a;
    if (!a.ok) return;
    gui::FileActions files(*a.root, *a.actions, a.dialogs, a.post);
    const auto dir = a.app->options().templateDir;
    std::string error;
    a.notices.onError = [&](const std::string& message) { error = message; };
    // Nothing selected: nothing to save.
    a.selection.selectTracks({});
    REQUIRE(a.actions->run("ui.track.template.save"));
    CHECK_FALSE(a.root->popupOpen());
    CHECK(error.find("select a channel or buss") != std::string::npos);
    auto added = requireValue(a.dispatcher->execute({"track.add",
                                                     json::parse(R"({"name":"Bass"})").value(),
                                                     {cmd::Origin::Type::Ui, "test", {}}}));
    const std::string track = added["track"].asString();
    a.selection.selectTracks(ids({track}));
    REQUIRE(a.actions->run("ui.track.template.save"));
    a.root->frame(false);
    CHECK(a.root->focused()->id() == "track.template.name");
    a.root->text("Low end");
    REQUIRE(a.root->click("track.template.commit"));
    CHECK(std::filesystem::exists(dir / "Low end.json"));
    CHECK_FALSE(a.root->popupOpen());
    // Track > Add from template…: a click adds its strip, selected.
    const std::size_t tracks = a.tracks();
    REQUIRE(a.actions->run("ui.track.template.load"));
    a.root->frame(false);
    auto* list = dynamic_cast<ui::List*>(a.root->find("track.template.list"));
    REQUIRE(list);
    CHECK(list->count() == 1);
    const ui::Point first{list->bounds().x + 10, list->bounds().y + 8};
    a.root->pointer({ui::PointerEvent::Type::Down, first, 1});
    a.root->pointer({ui::PointerEvent::Type::Up, first, 1});
    a.root->frame(false);
    CHECK(a.tracks() == tracks + 1);
    REQUIRE(a.selection.tracks().size() == 1);
    CHECK(a.selection.tracks()[0].str() != track);
    CHECK(a.app->head().tracks.find(a.selection.tracks()[0])->name == "Bass");
    // A right click deletes it; the empty list closes.
    REQUIRE(a.actions->run("ui.track.template.load"));
    a.root->frame(false);
    a.root->pointer({ui::PointerEvent::Type::Down, first, 3});
    a.root->pointer({ui::PointerEvent::Type::Up, first, 3});
    a.root->frame(false);
    REQUIRE(a.root->click("file.template.context"));
    a.root->frame(false);
    CHECK_FALSE(std::filesystem::exists(dir / "Low end.json"));
    CHECK_FALSE(a.root->popupOpen());
}

TEST_CASE("project replacement clears the item clipboard") {
    App a;
    REQUIRE(a.ok);
    auto run = [&](const char* command, json::Value args) {
        return requireValue(a.dispatcher->execute({command, std::move(args), {}}));
    };
    auto make = [&](const char* name) {
        auto t = run("track.add", json::Value::object());
        auto item = json::Value::object(
            {{"track", t["track"]}, {"notation", "voice lead\n1: C4:q r:*\n"}, {"name", name}});
        auto i = run("item.add", std::move(item));
        return std::pair{*model::Id::parse(t["track"].asString()),
                         *model::Id::parse(i["item"].asString())};
    };
    const auto [track, item] = make("OLD CLIPBOARD");
    AppShell rig(a, {}, false);
    gui::Shell& shell = rig.shell;
    a.root->setContent(shell.build(*a.root, *a.actions));
    shell.sync();
    auto& gestures = shell.arrange()->gestures();
    gestures.pinVersion = [&](auto version) { return a.app->versions().pin(version); };
    gestures.run = [&](const auto&, const auto& steps) {
        return a.dispatcher->execute({steps.back().command, steps.back().args, {}});
    };
    gestures.select({item});
    REQUIRE(gestures.copySelection());
    REQUIRE(a.app->newProject({}));
    CHECK_FALSE(gestures.canPaste());
    CHECK(requireError(gestures.paste(8, track)).code == "gui.clipboard.empty");
    CHECK(a.app->head().items.empty());
    CHECK(make("NEW PROJECT ITEM") == std::pair{track, item});
    auto edit = json::Value::object({{"track", track.str()}, {"mute", true}});
    run("track.set", edit);  // advance the replacement so view refreshes
    shell.sync();
    CHECK_FALSE(gestures.canPaste());
    const auto version = a.app->head().version;
    CHECK(requireError(gestures.paste(8, track)).code == "gui.clipboard.empty");
    CHECK(a.app->head().version == version);
}

TEST_CASE("file actions: unsaved work a run left behind is offered, never opened unasked") {
    // File > Recover unsaved work… (and at start) lists what earlier runs
    // left; nothing loads until the user picks Recover. Session folders are
    // named by local start time, as the GUI names them: the earlier run
    // started a few minutes ago, so its row reads in order with its autosave's
    // (real) time.
    auto stamp = [](std::time_t when) {
        const std::tm local = gui::localTime(when);
        char text[32] = {};
        std::strftime(text, sizeof text, "%Y%m%d-%H%M%S", &local);
        return std::string(text);
    };
    const std::time_t now = std::time(nullptr);
    App a(1000, 640, gui::Platform::Driver::Offscreen, "unsaved/" + stamp(now) + "-1");
    REQUIRE(a.ok);
    const std::string left = stamp(now - 300) + "-4242";
    {
        engine::AppOptions o;
        o.workdir = a.dir / "earlier";
        o.scratchDir = a.dir / "unsaved" / left;
        auto earlier = requireValue(engine::EngineApp::create(o));
        earlier->setFixedClock(1'000'000);
        REQUIRE(earlier->newProject({}));
        cmd::Dispatcher d(a.registry, *earlier);
        REQUIRE(d.execute({"project.set", json::parse(R"({"name":"Sketch"})").value(), {}}));
        REQUIRE(d.execute({"track.add", json::parse(R"({"name":"Vocal"})").value(), {}}));
        earlier->setFixedClock(1'060'000);
        earlier->tick();
        earlier->finishAutosave();
        REQUIRE(std::filesystem::exists(o.scratchDir / "autosave-1.json"));
    }  // gone without discarding its project, as after a crash
    REQUIRE(a.app->recoverableSessionCount() == 1);
    gui::FileActions files(*a.root, *a.actions, a.dialogs, a.post);
    const std::size_t tracksBefore = a.app->head().tracks.size();

    REQUIRE(a.actions->run("ui.file.recover"));
    a.root->frame(false);
    REQUIRE(a.root->find("file.recover"));
    REQUIRE(a.root->find("file.recover.session.0"));
    CHECK_FALSE(a.root->find("file.recover.session.1"));
    a.snapshot("file-recover.png");

    SUBCASE("Later closes it and loads nothing") {
        REQUIRE(a.root->click("file.recover.later"));
        a.root->frame(false);
        CHECK_FALSE(a.root->find("file.recover"));
        CHECK(a.app->head().tracks.size() == tracksBefore);
        CHECK(a.app->recoverableSessionCount() == 1);
    }
    SUBCASE("Delete asks once more; Cancel keeps it") {
        REQUIRE(a.root->click("file.recover.delete.0"));
        a.root->frame(false);
        REQUIRE(a.root->find("file.recover.confirm"));
        REQUIRE(a.root->click("file.recover.confirm.cancel"));
        a.root->frame(false);
        CHECK(a.root->find("file.recover.session.0"));
        CHECK(std::filesystem::exists(a.dir / "unsaved" / left));
        REQUIRE(a.root->click("file.recover.delete.0"));
        a.root->frame(false);
        REQUIRE(a.root->click("file.recover.confirm.delete"));
        a.root->frame(false);
        CHECK_FALSE(std::filesystem::exists(a.dir / "unsaved" / left));
        CHECK_FALSE(a.root->find("file.recover.session.0"));  // "nothing to recover"
        CHECK(a.root->find("file.recover"));
        CHECK(a.app->head().tracks.size() == tracksBefore);
    }
    SUBCASE("Recover opens it, unsaved") {
        REQUIRE(a.root->click("file.recover.open.0"));
        a.root->frame(false);
        if (a.root->find("file.confirm")) REQUIRE(a.root->click("file.confirm.discard"));
        a.root->frame(false);
        REQUIRE(a.root->find("file.recovered"));
        CHECK(a.app->head().project->name == "Sketch");
        CHECK(a.app->head().tracks.size() == tracksBefore + 1);
        CHECK(a.app->projectPath().empty());
        CHECK(a.app->recoverableSessionCount() == 0);
        a.snapshot("file-recovered.png");
    }
}

TEST_CASE("file actions: opening a saved project offers its newer autosave, never loads it") {
    // An autosave newer than the file is offered on open; Open autosave brings
    // it back unsaved, under the file's path.
    App a;
    REQUIRE(a.ok);
    const auto file = a.dir / "song" / "song.json";
    a.app->setFixedClock(1'000'000);
    a.exec("project.set", R"({"name":"Saved"})");
    REQUIRE(a.app->save(file));
    a.exec("project.set", R"({"name":"After the save"})");
    a.exec("track.add", R"({"name":"Late idea"})");
    a.app->setFixedClock(1'061'000);
    a.app->tick();
    a.app->finishAutosave();
    REQUIRE(!a.app->newerAutosave(file).empty());
    gui::FileActions files(*a.root, *a.actions, a.dialogs, a.post);
    files.openPath(file);  // as after a crash: the file as saved
    a.root->frame(false);
    CHECK(a.app->head().project->name == "Saved");
    REQUIRE(a.root->find("file.recover"));
    REQUIRE(a.root->find("file.recover.autosave"));
    CHECK_FALSE(a.root->find("file.recover.recordings"));
    a.snapshot("file-recover-autosave.png");
    const std::string onDisk = *readTextFile(file);

    SUBCASE("Later loads nothing") {
        REQUIRE(a.root->click("file.recover.later"));
        a.root->frame(false);
        CHECK_FALSE(a.root->find("file.recover"));
        CHECK(a.app->head().project->name == "Saved");
    }
    SUBCASE("Open autosave brings the later changes back, unsaved") {
        REQUIRE(a.root->click("file.recover.autosave.open"));
        a.root->frame(false);
        if (a.root->find("file.confirm")) REQUIRE(a.root->click("file.confirm.discard"));
        a.root->frame(false);
        REQUIRE(a.root->find("file.recovered"));
        CHECK(a.app->head().project->name == "After the save");
        CHECK(a.app->projectPath() == file);
        CHECK(files.unsaved.dirty());
        CHECK(*readTextFile(file) == onDisk);
    }
}

TEST_CASE("file actions: saving first still opens the autosave that was offered") {
    // Save, in the question Open autosave asks, makes the file newer than the
    // offered autosave: the popup's autosave is opened by name all the same.
    App a;
    REQUIRE(a.ok);
    const auto file = a.dir / "song" / "song.json";
    a.app->setFixedClock(1'000'000);
    a.exec("project.set", R"({"name":"Saved"})");
    REQUIRE(a.app->save(file));
    // Coarse file clocks: the save, the autosave and the next save must
    // order the same way on every file system.
    std::filesystem::last_write_time(
        file, std::filesystem::file_time_type::clock::now() - std::chrono::hours(2));
    a.exec("project.set", R"({"name":"Autosaved work"})");
    a.app->setFixedClock(1'061'000);
    a.app->tick();
    a.app->finishAutosave();
    const auto autosave = a.app->newerAutosave(file);
    REQUIRE_FALSE(autosave.empty());
    std::filesystem::last_write_time(
        autosave, std::filesystem::file_time_type::clock::now() - std::chrono::hours(1));
    std::vector<std::string> errors;
    a.notices.onError = [&](const std::string& e) { errors.push_back(e); };
    gui::FileActions files(*a.root, *a.actions, a.dialogs, a.post);
    files.openPath(file);
    a.root->frame(false);
    REQUIRE(a.root->find("file.recover.autosave"));
    a.exec("project.set", R"({"name":"Current work to keep"})");
    REQUIRE(files.unsaved.dirty());
    REQUIRE(a.root->click("file.recover.autosave.open"));
    a.root->frame(false);
    REQUIRE(a.root->find("file.confirm"));
    REQUIRE(a.root->click("file.confirm.save"));
    a.root->frame(false);
    CHECK(errors.empty());
    CHECK(a.app->head().project->name == "Autosaved work");
    CHECK(a.root->find("file.recovered"));
    CHECK(model::parseProjectFile(*readTextFile(file))->store.head()->project->name ==
          "Current work to keep");
}

TEST_CASE("file actions: an offered autosave is never applied to another project") {
    // Project A's popup offers autosave-1.json. Once B is open (from here or by
    // an agent), its button must not open B's own autosave-1.json.
    bool agent = false;
    SUBCASE("opened from the GUI") {}
    SUBCASE("opened by an agent") { agent = true; }
    App a;
    REQUIRE(a.ok);
    const auto first = a.dir / "A" / "song.json";
    const auto second = a.dir / "B" / "song.json";
    auto document = [](const char* name) {
        model::Project p;
        p.name = name;
        return model::serializeProjectFile(model::VersionStore(model::Session::create(p)));
    };
    REQUIRE(writeFileAtomic(first, document("A saved")));
    REQUIRE(writeFileAtomic(first.string() + "-data/autosave-1.json", document("A autosave")));
    REQUIRE(writeFileAtomic(second.string() + "-data/autosave-1.json", document("B older")));
    REQUIRE(writeFileAtomic(second, document("B saved")));
    const auto now = std::filesystem::file_time_type::clock::now();
    std::filesystem::last_write_time(first, now - std::chrono::hours(2));
    std::filesystem::last_write_time(second.string() + "-data/autosave-1.json",
                                     now - std::chrono::hours(2));
    std::vector<std::string> errors;
    a.notices.onError = [&](const std::string& e) { errors.push_back(e); };
    gui::FileActions files(*a.root, *a.actions, a.dialogs, a.post);
    files.openPath(first);
    a.root->frame(false);
    REQUIRE(a.root->find("file.recover.autosave"));
    if (agent) {
        auto args = json::Value::object({{"path", second.string()}});
        REQUIRE(a.dispatcher->execute({"project.open", args, {}}));
    } else {
        files.openPath(second);
    }
    a.root->frame(false);
    REQUIRE(a.app->head().project->name == "B saved");
    CHECK(bool(a.root->find("file.recover.autosave")) == agent);  // the GUI closes it
    if (a.root->find("file.recover.autosave.open")) {
        REQUIRE(a.root->click("file.recover.autosave.open"));
        a.root->frame(false);
        if (a.root->find("file.confirm.discard")) {
            REQUIRE(a.root->click("file.confirm.discard"));
            a.root->frame(false);
        }
        CHECK(errors.size() == 1);
    }
    CHECK(a.app->head().project->name == "B saved");
    CHECK_FALSE(a.root->find("file.recovered"));
}

TEST_CASE("file actions: Save before Open autosave works after a first save") {
    // A project first saved this run (no reopen), its newer autosave offered,
    // then Open autosave > Save.
    App a;
    REQUIRE(a.ok);
    a.app->setFixedClock(1'000'000);
    const auto file = a.dir / "A" / "song.json";
    const auto old = std::filesystem::file_time_type::clock::now() - std::chrono::hours(2);
    a.exec("project.set", R"({"name":"Saved"})");
    setFileSyncHookForTesting([&](const std::filesystem::path& f) {
        for (const auto& e : std::filesystem::directory_iterator(f.parent_path()))
            if (e.path().filename().string().starts_with(f.filename().string() + "."))
                std::filesystem::last_write_time(e.path(), old);
        return true;
    });
    auto saved = a.app->save(file);
    setFileSyncHookForTesting({});
    REQUIRE(saved);
    std::vector<std::string> errors;
    a.notices.onError = [&](const std::string& e) { errors.push_back(e); };
    gui::FileActions files(*a.root, *a.actions, a.dialogs, a.post);
    a.exec("project.set", R"({"name":"Autosaved"})");
    a.app->setFixedClock(1'061'000);
    a.app->tick();
    a.app->finishAutosave();
    const auto offered = a.app->newerAutosave(file);
    REQUIRE_FALSE(offered.empty());
    std::filesystem::last_write_time(offered, old + std::chrono::hours(1));
    files.recovery.open();
    a.root->frame(false);
    a.exec("project.set", R"({"name":"Current"})");
    REQUIRE(a.root->click("file.recover.autosave.open"));
    a.root->frame(false);
    REQUIRE(a.root->click("file.confirm.save"));
    a.root->frame(false);
    CHECK(errors.empty());
    CHECK(a.app->head().project->name == "Autosaved");
    CHECK(a.root->find("file.recovered"));
    CHECK(model::parseProjectFile(*readTextFile(file))->store.head()->project->name == "Current");
}
