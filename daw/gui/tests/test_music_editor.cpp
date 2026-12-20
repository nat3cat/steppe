// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Music code through the floating window, its own input path and the real
// dispatcher. A manual device and job.wait keep timing out of the tests.
#include <SDL3/SDL_keycode.h>
#include <doctest/doctest.h>
#include <supple/base/files.h>
#include <supple/base/sha256.h>
#include <supple/engine/music.h>
#include <supple/test/result.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <thread>

#include "gui_fixture.h"
#include "image_checks.h"
#include "midi_editor.h"
#include "music_editor.h"
#include "music_inside.h"
#include "product_fixture.h"
#include "supple/ui/controls.h"
#include "supple/ui/list.h"
#include "supple/ui/popup.h"
#include "supple/ui/text_area.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"

namespace {
using namespace supple;
using Value = json::Value;
const cmd::Origin kTest{cmd::Origin::Type::Ui, "test", {}};

struct Studio : gui::test::OffscreenWindow, gui::test::TestEngine {
    using Clock = std::chrono::steady_clock;
    gui::UiState state;
    std::filesystem::path dir = gui::test::freshConfigDir("music-editor");
    std::unique_ptr<ui::Root> root;
    std::unique_ptr<gui::AppActions> actions;
    std::unique_ptr<gui::FloatingPanel> panel;
    std::unique_ptr<gui::MusicEditor> music;
    // The dispatcher can drain a fast worker's publication before the click
    // returns. Hold jobs until settle() to exercise edits or cancellation first.
    std::atomic<bool> holdJobs{false};
    void releaseJobs() {
        holdJobs.store(false);
        holdJobs.notify_all();
    }
    explicit Studio(bool device = false, bool small = false, bool player = false) {
        if (!openWindow("score", 1280, 860)) return;
        engine::AppOptions options;
        options.workdir = dir;
        options.jobStartedHook = [this] { holdJobs.wait(true); };
        options.pluginPath = {FIXTURE_CLAP_PATH};
        if (player)
            options.pluginPath.push_back(std::filesystem::path(SUPPLE_CLAP_DIR) /
                                         "Script Player.clap");
        startEngine(std::move(options), gui::test::Attach::Yes);
        if (device) {
            manualBackend = std::make_unique<engine::DummyBackend>(engine::DummyBackend::Options{
                .mode = engine::DummyBackend::Mode::Manual, .captureFrames = 65536});
            REQUIRE(app->startEngine(*manualBackend, {.sampleRate = 48000, .blockSize = 256},
                                     {.anticipative = false}));
        }
        root = std::make_unique<ui::Root>(*window, fonts,
                                          small ? ui::Theme::light() : ui::Theme::dark());
        root->setContent(std::make_unique<ui::Node>("window"));
        actions = std::make_unique<gui::AppActions>(
            registry, *dispatcher, *app, state, actions::Keymap::defaultFile(gui::test::slug()));
        panel = std::make_unique<gui::FloatingPanel>(
            *platform, *window, *root, SUPPLE_GUI_FONTS_DIR, "Music code", small ? 820 : 1040,
            small ? 480 : 680, 820, 480);
        music = std::make_unique<gui::MusicEditor>(*panel, *actions, *dispatcher, *app, state);
        music->range = [] { return std::pair{8., 4.}; };
    }
    ~Studio() {
        releaseJobs();  // A failed assertion may have skipped settle().
        music.reset();
        panel.reset();
        actions.reset();
        root.reset();
        if (app) app->stopEngine();
        dispatcher.reset();
        app.reset();
        std::filesystem::remove_all(dir);
    }
    ui::Root& r() { return panel->root(); }
    Value exec(const std::string& name, Value args = Value::object()) {
        auto v = dispatcher->execute({name, std::move(args), kTest});
        INFO(name << ' ' << (v ? "" : v.error().toString()));
        REQUIRE(v);
        return *v;
    }
    ui::Node& node(std::string_view id) {
        auto* n = r().find(id);
        INFO(id);
        REQUIRE(n);
        return *n;
    }
    std::string text(std::string_view id) { return node(id).valueText(); }
    // doctest formats INFO while reporting a failure. Calling REQUIRE
    // again from node() would deadlock the test's reporter.
    std::string diagnostic(std::string_view id) {
        auto* n = r().find(id);
        return n ? n->valueText() : std::string(id) + " is missing";
    }
    ui::TextArea& code() { return dynamic_cast<ui::TextArea&>(node("music.code")); }
    void frame() {
        music->sync(Clock::now() + std::chrono::seconds(1));
        if (panel->isOpen()) r().frame(false);
    }
    void settle() {
        releaseJobs();
        frame();
        for (int i = 0; i < 6 && !music->jobId().empty(); ++i) {
            exec("job.wait", Value::object({{"job", music->jobId()}}));
            frame();
        }
        REQUIRE(music->jobId().empty());
    }
    void create() {
        actions->invoke("ui.music.new");
        REQUIRE(panel->isOpen());
        settle();
    }
    void type(const std::string& source) {
        r().focus(&code());
        r().key(SDLK_A, ui::kCtrl);
        r().text(source);
        REQUIRE(code().text() == source);
    }
    void click(const char* id) {
        INFO(id);
        REQUIRE(r().click(id));
    }
    void fill(const char* id, const std::string& text) {
        r().focus(&node(id));
        r().key(SDLK_A, ui::kCtrl);
        r().text(text);
    }
    ui::Point digit(int line, int column) {
        const auto& theme = r().theme();
        ui::Canvas c(window->vg(), fonts, theme);
        const float cell = c.textWidth("M", ui::Font::Mono, theme.type("mono"));
        const auto b = code().bounds();
        return {b.x + 24 + (static_cast<float>(column) + 2.5f) * cell,
                b.y + 6 + (static_cast<float>(line) + .5f) * std::round(theme.type("mono") * 1.5f)};
    }
    void dragDigit(int line, int column, int steps, bool fine = false, bool release = true) {
        using Type = ui::PointerEvent::Type;
        auto pos = digit(line, column);
        const unsigned mods = ui::kCtrl | (fine ? ui::kShift : 0u);
        r().pointer({Type::Down, pos, 1, 1, mods});
        REQUIRE(code().adjusting());
        pos.x += static_cast<float>(steps) * 6;
        r().pointer({Type::Move, pos, 0, 1, mods});
        if (release) r().pointer({Type::Up, pos, 1, 1, mods});
        frame();
    }
    void beginSave() {
        click("music.library");
        frame();
        click("music.shelf.save");
        frame();
    }
    void choose(const char* label) {
        frame();
        auto list = ui::menuItems(node("music.menu"));
        for (const auto& entry : list) {
            if (entry.label != label) continue;
            REQUIRE(entry.enabled);
            auto run = entry.run;
            r().closePopup();
            run();
            frame();
            return;
        }
        FAIL("missing music menu entry " << label);
    }
    auto item() { return exec("music.get", Value::object({{"item", "it_1"}})); }
};

TEST_CASE("music editor: choose a phrase, write a track and keep both takes") {
    Studio f;
    if (!f.music) return;
    const auto start = f.app->head().version;
    f.create();
    CHECK(f.text("music.place").starts_with("Bar 3"));
    CHECK(f.code().lua);
    CHECK(f.text("music.phrase") == "6");
    CHECK(f.text("music.ctrl.1.label") == "Ring");
    gui::test::snapshot(f.r(), "music-score.png");
    CHECK(f.node("music.live").enabled);
    CHECK(f.music->draftKey().empty());
    CHECK(f.app->head().version == start);
    f.click("music.write");
    CHECK_FALSE(f.music->draftKey().empty());
    f.settle();
    INFO(f.diagnostic("music.status"));
    REQUIRE(f.app->head().items.size() == 1);
    auto first = f.item();
    CHECK(first["position"].asDouble() == 8);
    CHECK(first["recipe"]["source"].asString() == f.code().text());
    CHECK_FALSE(f.node("music.length").enabled);
    CHECK(f.text("music.write") == "New take");
    const std::string next = "local amp=knob('Amp',.3,0,1)\nplay(amp*sine(pitch),0,'D4',.5)";
    f.type(next);
    f.settle();
    CHECK(f.text("music.ctrl.1.label") == "Amp");
    CHECK(f.text("music.phrase") == "1");
    CHECK_FALSE(f.music->draftKey().empty());
    f.click("music.write");
    f.settle();
    CHECK(f.item()["recipe"]["source"].asString() == next);
    CHECK(f.app->head().takes.size() == 2);
    CHECK(f.music->draftKey().empty());
    f.exec("history.undo");
    f.frame();
    CHECK(f.item()["take"] == first["take"]);
    CHECK_FALSE(f.node("music.write").enabled);
    CHECK(f.code().text() == next);
    f.click("music.draft");
    f.choose("Reload active take");
    f.settle();
    CHECK(f.code().text() == first["recipe"]["source"].asString());
    CHECK(f.node("music.write").enabled);
    f.exec("history.undo");
    CHECK(f.app->head().items.empty());
    CHECK(f.app->head().version == start);
}

TEST_CASE("music editor: a broken draft outlives its window and cannot write across projects") {
    Studio f(false, true);
    if (!f.music) return;
    f.create();
    f.type("\n\nwhile true do end");
    f.settle();
    REQUIRE(!f.code().marks().empty());
    CHECK(f.code().marks().front().line == 3);
    CHECK(f.text("music.status").find("limit") != std::string::npos);
    const auto draft = f.music->draftKey();
    REQUIRE_FALSE(draft.empty());
    f.panel->close();
    CHECK(f.music->draftKey() == draft);
    f.create();
    CHECK(f.code().text() == "\n\nwhile true do end");
    f.click("music.examples");
    f.choose("Countersteps");
    f.click("music.keep");
    CHECK(f.music->draftKey() == draft);
    f.click("music.examples");
    f.choose("Countersteps");
    f.click("music.discard");
    f.settle();
    CHECK(f.code().marks().empty());
    CHECK(f.text("music.summary").starts_with("MIDI"));
    CHECK_FALSE(f.node("music.live").enabled);
    f.exec("project.new");
    f.frame();
    CHECK_FALSE(f.node("music.write").enabled);
    CHECK(f.text("music.status").find("changed") != std::string::npos);
    CHECK(f.app->head().items.empty());
    f.click("music.draft");
    f.choose("Keep code on a new track");
    f.settle();
    f.click("music.write");
    f.settle();
    CHECK(f.item()["kind"].asString() == "midi");
}

TEST_CASE("music editor: a note leads to its source and plays through the shared audition") {
    Studio f(true);
    if (!f.music) return;
    f.create();
    f.type("local f=sine(pitch)\nplay(f,0,48,1)\nplay(f,2,72,1)");
    f.settle();
    const auto b = f.node("music.phrase").bounds();
    const ui::Point point{b.x + b.w * .6f, b.y + 28};
    CHECK(f.node("music.phrase").hintAt(point).name.find("Line 3") != std::string::npos);
    f.r().pointer({.type = ui::PointerEvent::Type::Down, .pos = point, .button = 1});
    f.r().pointer({.type = ui::PointerEvent::Type::Up, .pos = point, .button = 1});
    f.settle();
    INFO(f.diagnostic("music.status"));
    CHECK(f.code().caretLineColumn().first == 3);
    REQUIRE(f.app->auditionStatus().playing);
    CHECK(f.app->auditionStatus().seconds == doctest::Approx(.5));
    CHECK(f.text("music.preview") == "Stop");
    f.manualBackend->run(4);
    f.app->tick();
    f.frame();
    CHECK(f.app->auditionStatus().position > 0);
    CHECK(f.music->nextDeadline().has_value());
    f.click("music.preview");
    f.frame();
    CHECK_FALSE(f.app->auditionStatus().playing);
    f.r().focus(&f.code());
    f.r().key(SDLK_RETURN, ui::kCtrl);
    f.settle();
    CHECK(f.app->auditionStatus().seconds == doctest::Approx(2));
    CHECK(f.app->head().items.empty());
    CHECK_FALSE(std::filesystem::exists(f.app->rendersDir() / "auditions"));
    // The editor must never stop another owner's audition.
    f.exec("music.preview", Value::object({{"source", "note(0,60,1)"}, {"play", true}}));
    const auto other = f.app->auditionStatus().path;
    f.panel->close();
    CHECK(f.app->auditionStatus().path == other);
}

TEST_CASE("music editor: numeric controls survive a rename and superseded jobs") {
    Studio f;
    if (!f.music) return;
    f.create();
    f.r().focus(&f.node("music.ctrl.1.value"));
    f.r().key(SDLK_A, ui::kCtrl);
    f.r().text("0.7");
    f.r().key(SDLK_RETURN);
    f.settle();
    CHECK(f.text("music.ctrl.1.value") == "0.7");
    f.click("music.preview");
    f.settle();
    CHECK(f.text("music.status").find("engine") != std::string::npos);
    f.type("note(0,60,1)");
    f.frame();
    auto oldJob = f.music->jobId();
    REQUIRE_FALSE(oldJob.empty());
    f.type("local x=knob('New',.4,0,1)\nemit(x*sine(440),0,1)");
    f.settle();
    CHECK(f.text("music.ctrl.1.label") == "New");
    CHECK(f.text("music.ctrl.1.value") == "0.4");
    CHECK_FALSE(f.r().find("music.ctrl.2"));
    CHECK(f.text("music.summary").starts_with("Audio"));
    CHECK(f.app->head().items.empty());
}

TEST_CASE("music editor: changing selection leaves the pinned track alone") {
    Studio f;
    if (!f.music) return;
    auto tr = f.exec("track.add")["track"].asString();
    f.state.selectedTracks = {tr};
    f.create();
    f.state.selectedTracks = {f.exec("track.add")["track"].asString()};
    f.click("music.write");
    f.settle();
    CHECK(f.item()["track"].asString() == tr);
    f.panel->close();
    f.state.selectedItems = {"it_1"};
    f.actions->invoke("ui.music.edit");
    f.settle();
    REQUIRE(f.panel->isOpen());
    f.type("note(0,62,1)");
    f.settle();
    f.exec("music.detach", Value::object({{"item", "it_1"}}));
    f.frame();
    CHECK_FALSE(f.node("music.write").enabled);
    f.exec("history.undo");
    f.settle();
    CHECK(f.node("music.write").enabled);
    CHECK(f.code().text() == "note(0,62,1)");
}

TEST_CASE("music editor: Vary changes the seed, not the saved source") {
    Studio f(true);
    if (!f.music) return;
    f.create();
    f.click("music.vary");
    f.settle();
    REQUIRE(f.app->auditionStatus().playing);
    CHECK(f.text("music.seed") == "2");
    CHECK_FALSE(f.music->draftKey().empty());
    f.click("music.write");
    f.settle();
    CHECK(f.item()["recipe"]["seed"].asInt() == 2);
    CHECK_FALSE(f.app->auditionStatus().playing);
    f.click("music.vary");
    f.settle();
    CHECK(f.text("music.seed") == "3");
    CHECK(f.item()["recipe"]["seed"].asInt() == 2);
    CHECK(f.item()["recipe"]["source"].asString() == f.code().text());
}

TEST_CASE("music editor: a write owns the clicked revision even if typing continues") {
    Studio f;
    if (!f.music) return;
    f.create();
    f.type("note(0,60,1)");
    f.frame();  // the check has not returned
    REQUIRE_FALSE(f.music->jobId().empty());
    f.click("music.write");
    REQUIRE_FALSE(f.node("music.write").enabled);
    f.type("note(0,62,1)");
    f.settle();
    REQUIRE(f.app->head().items.size() == 1);
    CHECK(f.item()["recipe"]["source"].asString() == "note(0,60,1)");
    CHECK(f.code().text() == "note(0,62,1)");
    CHECK(f.node("music.write").enabled);
    CHECK(f.text("music.write") == "New take");
    f.click("music.write");
    f.type("note(0,64,1)");
    f.settle();
    CHECK(f.app->head().items.size() == 1);
    CHECK(f.app->head().takes.size() == 2);
    CHECK(f.item()["recipe"]["source"].asString() == "note(0,62,1)");
    CHECK(f.node("music.write").enabled);
    CHECK(f.code().text() == "note(0,64,1)");
    f.exec("history.undo");
    f.frame();
    f.click("music.draft");
    f.choose("Use this code on the active take");
    f.settle();
    CHECK(f.code().text() == "note(0,64,1)");
    f.click("music.write");
    f.settle();
    CHECK(f.item()["recipe"]["source"].asString() == "note(0,64,1)");
    CHECK(f.music->draftKey().empty());
}

TEST_CASE("music editor: a closed window completes a write and reports a stale one") {
    Studio f;
    if (!f.music) return;
    std::string error;
    f.actions->onError = [&](const std::string& e) { error = e; };
    f.create();
    f.type("note(0,62,1)");
    f.holdJobs = true;
    f.click("music.write");
    REQUIRE_FALSE(f.music->jobId().empty());
    f.panel->close();
    REQUIRE(f.app->head().items.empty());
    const auto tempo = requireValue(json::parse(R"({"points":[{"beat":0,"bpm":95}]})"));
    SUBCASE("tempo changes before publication") {
        f.exec("tempo.set", tempo);
        f.settle();
        CHECK_FALSE(error.empty());
        CHECK(f.app->head().items.empty());
        f.actions->invoke("ui.music.resume");
        f.settle();
        CHECK(f.text("music.status").find("changed") != std::string::npos);
        CHECK(f.code().text() == "note(0,62,1)");
    }
    SUBCASE("write completes") {
        SUBCASE("unchanged destination") {}
        SUBCASE("tempo changes after publication but before the editor polls") {
            f.releaseJobs();
            f.exec("job.wait", Value::object({{"job", f.music->jobId()}}));
            REQUIRE(f.app->head().items.size() == 1);
            f.exec("tempo.set", tempo);
        }
        f.settle();
        CHECK(error.empty());
        CHECK(f.app->head().items.size() == 1);
        CHECK(f.music->draftKey().empty());
    }
}

TEST_CASE("music editor: draft history owns the shortcut throughout the panel") {
    Studio f(true);
    if (!f.music) return;
    f.create();
    f.click("music.write");
    f.settle();
    const auto written = f.app->head().version;
    bool reachedProject = false;
    f.panel->onUnhandledKey = [&](const auto&, auto&) {
        reachedProject = true;
        return true;
    };
    f.r().focus(&f.node("music.ctrl.1"));
    f.r().key(SDLK_RIGHT);
    f.settle();
    const auto tuned = f.text("music.ctrl.1.value");
    CHECK(tuned != "0.38");
    f.r().key(SDLK_Z, ui::kCtrl);
    f.settle();
    CHECK(f.text("music.ctrl.1.value") == "0.38");
    CHECK(f.music->draftKey().empty());
    f.r().key(SDLK_Z, ui::kCtrl | ui::kShift);
    f.settle();
    CHECK(f.text("music.ctrl.1.value") == tuned);
    const auto source = f.code().text();
    f.type("note(1,63,2)");
    f.settle();
    CHECK_FALSE(f.r().find("music.ctrl.1"));
    f.r().key(SDLK_Z, ui::kCtrl);
    f.settle();
    CHECK(f.code().text() == source);
    CHECK(f.text("music.ctrl.1.value") == tuned);
    f.r().focus(&f.node("music.write"));
    f.r().key(SDLK_RETURN, ui::kCtrl);
    f.settle();
    CHECK(f.app->auditionStatus().playing);
    CHECK(f.app->head().version == written);
    CHECK_FALSE(reachedProject);
}

TEST_CASE("music editor: changing a control name temporarily preserves its override") {
    Studio f;
    if (!f.music) return;
    f.create();
    auto source = f.code().text();
    f.r().focus(&f.node("music.ctrl.1.value"));
    f.r().key(SDLK_A, ui::kCtrl);
    f.r().text("0.72");
    f.r().key(SDLK_RETURN);
    f.settle();
    auto rename = source;
    rename.replace(rename.find("Ring"), 4, "Tin");
    f.type(rename);
    f.settle();
    CHECK(f.text("music.ctrl.1.label") == "Tin");
    f.type(source);
    f.settle();
    CHECK(f.text("music.ctrl.1.value") == "0.72");
    f.click("music.write");
    f.settle();
    CHECK(f.item()["recipe"]["controls"].at(0).find("value")->asDouble() == doctest::Approx(.72));
}

TEST_CASE("music editor: new at another destination offers to move an unwritten draft") {
    Studio f;
    if (!f.music) return;
    f.create();
    f.type("note(0,42,1)");
    f.settle();
    const auto other = f.exec("track.add")["track"].asString();
    REQUIRE(f.music->create(model::Id::parse(other), 16.25, 4));
    f.choose("Move draft here");
    f.settle();
    CHECK(f.text("music.place").find("0.25") != std::string::npos);
    CHECK(f.code().text() == "note(0,42,1)");
    f.click("music.write");
    f.settle();
    CHECK(f.item()["position"].asDouble() == 16.25);
    CHECK(f.item()["track"].asString() == other);
}
TEST_CASE("music editor: a report survives varying and submitting before its first check") {
    Studio f;
    if (!f.music) return;
    f.create();
    f.type("report('R',rand())");
    SUBCASE("Ctrl+Enter before check") { f.r().key(SDLK_RETURN, ui::kCtrl); }
    SUBCASE("Write before check") { f.click("music.write"); }
    SUBCASE("Vary after check") {
        f.settle();
        auto old = f.text("music.readings");
        f.click("music.vary");
        CHECK(f.node("music.readings").visible);
        CHECK(f.text("music.readings") == old);
        f.settle();
        CHECK(f.text("music.readings") != old);
    }
    f.settle();
    CHECK(f.node("music.readings").visible);
    CHECK(f.text("music.preview") == "Report…");
    CHECK(f.code().marks().empty());
    CHECK(f.text("music.status").find("the engine") == std::string::npos);
    CHECK(f.text("music.status").find("no events") == std::string::npos);
    CHECK(f.app->head().items.empty());
}

TEST_CASE("music editor: inspect a recording without a score and keep the report with a phrase") {
    Studio f(false, true);
    if (!f.music) return;
    auto made =
        f.exec("music.write",
               Value::object({{"new_track", true}, {"source", "play(sine(pitch),0,'A4',2,.3)"}}));
    f.state.selectedItems = {made["item"].asString()};
    f.actions->invoke("ui.music.sample");
    f.settle();
    const auto version = f.app->head().version;
    const std::string analysis = "report('Chord', pitches(.02))";
    f.type(analysis);
    f.settle();
    INFO(f.diagnostic("music.status"));
    CHECK(f.text("music.preview") == "Report…");
    CHECK_FALSE(f.node("music.write").enabled);
    CHECK(f.node("music.readings").visible);
    CHECK(f.text("music.readings").find("A4") != std::string::npos);
    CHECK(f.text("music.readings").find("440.00 Hz") != std::string::npos);
    f.click("music.preview");
    f.frame();
    auto& text = dynamic_cast<ui::TextArea&>(f.node("music.report.text"));
    gui::test::snapshot(f.r(), "music-report.png");
    CHECK(text.bounds().h > 200);
    CHECK(text.bounds().w > 400);
    CHECK(text.bounds().y >= f.node("music.report.header").bounds().bottom());
    CHECK(text.bounds().bottom() <= f.node("music.report.window").bounds().bottom());
    CHECK(text.readOnly);
    CHECK(text.text().find("Chord") != std::string::npos);
    f.r().key(SDLK_A, ui::kCtrl);
    f.r().text("accidental edit");
    f.r().key(SDLK_Z, ui::kCtrl);
    CHECK(text.text().find("440.00 Hz") != std::string::npos);
    f.click("music.report.raw");
    CHECK(text.text().find("\"midi\"") != std::string::npos);
    f.r().key(SDLK_ESCAPE);
    f.frame();
    CHECK_FALSE(f.r().find("music.report.window"));
    CHECK(f.code().text() == analysis);
    f.type(analysis + " note(0,'A4',1)");
    f.settle();
    CHECK(f.node("music.report").visible);
    CHECK(f.node("music.write").enabled);
    CHECK(f.text("music.preview") == "Preview");
    CHECK(f.node("music.phrase").visible);
    f.click("music.report");
    f.frame();
    CHECK(f.text("music.report.text").find("A4") != std::string::npos);
    f.click("music.report.close");
    f.frame();
    CHECK(f.app->head().version == version);
}

TEST_CASE("music editor: turn a recording into a new performance and keep the original interval") {
    Studio f(true);
    if (!f.music) return;
    auto input =
        f.exec("music.write", Value::object({{"new_track", true},
                                             {"position", 8},
                                             {"name", "Strike"},
                                             {"source", "emit(sine(550)*decay(.25),0,2,.5)"}}));
    const auto recording = f.item()["recipe"]["output_hash"];
    f.state.selectedItems = {input["item"].asString()};
    f.actions->invoke("ui.music.sample");
    REQUIRE(f.panel->isOpen());
    f.settle();
    CHECK(f.text("music.material") == "Strike…");
    CHECK(f.text("music.place").starts_with("Bar 3"));
    CHECK(f.text("music.target") == "New track…");
    CHECK(f.node("music.live").enabled);
    CHECK(f.code().text().find("sample(x") != std::string::npos);
    f.click("music.preview");
    f.settle();
    REQUIRE(f.app->auditionStatus().playing);
    f.click("music.write");
    f.settle();
    CHECK_FALSE(f.app->auditionStatus().playing);
    CHECK(f.text("music.material") == "Saved recording…");
    auto saved = f.exec("music.get", Value::object({{"item", "it_2"}}));
    CHECK(saved["recipe"]["input"]["hash"] == recording);
    CHECK(f.app->head().items.size() == 2);
    f.click("music.material");
    f.choose("None");
    f.settle();
    CHECK(f.text("music.material") == "None…");
    f.r().key(SDLK_Z, ui::kCtrl);
    f.settle();
    CHECK(f.text("music.material") == "Saved recording…");
    CHECK(f.music->draftKey().empty());
    f.click("music.draft");
    f.choose("Keep code on a new track");
    f.settle();
    f.click("music.write");
    f.settle();
    CHECK(f.exec("music.get", Value::object({{"item", "it_3"}}))["recipe"]["input"]["hash"] ==
          recording);
}

TEST_CASE("music editor: a draft never silently reads a different project's audio by reused ID") {
    Studio f;
    if (!f.music) return;
    const auto source =
        Value::object({{"new_track", true}, {"name", "Cup"}, {"source", "emit(sine(220),0,2)"}});
    f.exec("music.write", source);
    f.create();
    f.click("music.material");
    f.choose("Cup   ·   it_1");
    f.settle();
    CHECK(f.text("music.material") == "Cup…");
    f.exec("project.new");
    f.exec("music.write", source);
    f.frame();
    CHECK_FALSE(f.node("music.write").enabled);
    f.click("music.draft");
    f.choose("Keep code on a new track");
    f.settle();
    CHECK(f.text("music.material") == "None…");
}

TEST_CASE("music editor: a failed or stopped audition does not leave the check stranded") {
    SUBCASE("preview without an engine while adjusting a slider") {
        Studio f;
        if (!f.music) return;
        f.create();
        f.r().focus(&f.node("music.ctrl.1"));
        f.r().key(SDLK_RIGHT);
        f.settle();
        CHECK(f.text("music.status").find("engine") != std::string::npos);
        CHECK(f.node("music.live").enabled);
        CHECK(f.text("music.phrase") == "6");
    }
    SUBCASE("stop while a replacement preview is pending") {
        Studio f(true);
        if (!f.music) return;
        f.create();
        f.type("note(0,66,1)");
        f.click("music.preview");
        f.click("music.preview");
        f.settle();
        CHECK_FALSE(f.app->auditionStatus().playing);
        CHECK(f.text("music.summary").starts_with("MIDI"));
        CHECK(f.text("music.phrase") == "1");
    }
}

TEST_CASE("music editor: the project tempo can repair a score") {
    Studio f;
    if (!f.music) return;
    f.create();
    f.exec("tempo.set", json::parse(R"({"points":[{"beat":0,"bpm":1}]})").value());
    f.settle();
    CHECK(f.text("music.status").find("echo") != std::string::npos);
    f.exec("tempo.set", json::parse(R"({"points":[{"beat":0,"bpm":120}]})").value());
    f.settle();
    CHECK(f.text("music.status").find("echo") == std::string::npos);
    CHECK(f.text("music.phrase") == "6");
}

TEST_CASE("music editor: changing control declarations waits for an active field") {
    Studio f;
    if (!f.music) return;
    f.create();
    f.type("local x=knob('Ring',.38,.08,1.2) emit(x*sine(220),0,1)");
    f.frame();
    REQUIRE_FALSE(f.music->jobId().empty());
    auto* field = &f.node("music.ctrl.1.value");
    f.r().focus(field);
    f.r().key(SDLK_A, ui::kCtrl);
    f.r().text("0.63");
    f.settle();
    CHECK(f.r().focused() == field);
    REQUIRE(f.r().find("music.ctrl.3"));
    f.r().focus(&f.code());
    f.settle();
    CHECK(f.text("music.ctrl.1.value") == "0.63");
    CHECK_FALSE(f.r().find("music.ctrl.2"));
}

TEST_CASE("music editor: undo during a write cannot change its period") {
    Studio f;
    if (!f.music) return;
    f.create();
    f.r().focus(&f.node("music.length"));
    f.r().key(SDLK_A, ui::kCtrl);
    f.r().text("8");
    f.r().focus(&f.code());
    f.click("music.write");
    f.r().key(SDLK_Z, ui::kCtrl);
    f.settle();
    CHECK(f.item()["recipe"]["length"].asDouble() == 8);
    CHECK(f.text("music.length") == "8");
}

TEST_CASE("music editor: looped listening continues while editing, Ctrl+Enter hands over") {
    Studio f(true);
    if (!f.music) return;
    f.create();
    f.type("emit(sine(490),0,.125)");
    f.r().focus(&f.node("music.length"));
    f.r().key(SDLK_A, ui::kCtrl);
    f.r().text(".125");
    f.click("music.loop");
    f.click("music.preview");
    f.settle();
    REQUIRE(f.app->auditionStatus().playing);
    const auto first = f.app->auditionStatus().path;
    f.manualBackend->run(28);
    f.app->tick();
    f.frame();
    CHECK(f.app->auditionStatus().path == first);
    f.type("emit(sine(230),0,.125)");
    f.settle();
    CHECK(f.app->auditionStatus().path == first);
    f.r().key(SDLK_RETURN, ui::kCtrl);
    f.settle();
    CHECK(f.app->auditionStatus().playing);
    CHECK(f.app->auditionStatus().path != first);
    f.click("music.preview");
    CHECK_FALSE(f.app->auditionStatus().playing);
    CHECK(f.exec("job.list")["jobs"].size() == 0);
}

TEST_CASE("music editor: save unfinished code separately and protect external changes") {
    Studio f(false, true);
    if (!f.music) return;
    f.create();
    const auto head = f.app->head().version;
    f.type("local draft = ");
    f.settle();
    f.beginSave();
    f.fill("music.save.name", "Unfinished rivers");
    f.fill("music.save.about", "Voice sketches");
    f.frame();
    gui::test::snapshot(f.r(), "music-save.png");
    f.click("music.save.confirm");
    f.frame();
    REQUIRE_FALSE(f.r().find("music.save"));
    CHECK_FALSE(f.music->draftKey().empty());
    auto args = Value::object({{"name", "Unfinished rivers"}});
    const auto first = f.exec("music.library.get", args);
    CHECK(first.find("source")->asString() == "local draft = ");
    CHECK(first.find("about")->asString() == "Voice sketches");
    f.type("note(0,60,1)");
    f.settle();
    f.beginSave();
    CHECK(f.text("music.save.confirm") == "Replace");
    f.click("music.save.confirm");
    f.frame();
    auto second = f.exec("music.library.get", args);
    CHECK(second["source"] == f.code().text());
    f.r().key(SDLK_Z, ui::kCtrl);
    f.settle();
    f.beginSave();
    CHECK(f.text("music.save.confirm") == "Replace");
    f.exec("music.library.save", Value::object({{"name", "Unfinished rivers"},
                                                {"source", "note(0,75,1)"},
                                                {"expect_hash", second["hash"]}}));
    f.click("music.save.confirm");
    f.frame();
    CHECK(f.text("music.save.status").find("changed") != std::string::npos);
    f.fill("music.save.name", "Older idea");
    CHECK(f.text("music.save.confirm") == "Save");
    f.click("music.save.confirm");
    f.frame();
    CHECK(f.exec("music.library.get", args)["source"] == "note(0,75,1)");
    CHECK(f.exec("music.library.get", Value::object({{"name", "Older idea"}}))["source"] ==
          f.code().text());
    CHECK(f.app->head().version == head);
}

TEST_CASE("music editor: opening a copy recalls settings but keeps the chosen destination") {
    Studio f;
    if (!f.music) return;
    f.create();
    const auto rain = f.code().text();
    f.exec("music.library.save", Value::object({{"name", "Two rims"},
                                                {"source", rain},
                                                {"about", "A glass bell that bends into tune."},
                                                {"length", 7},
                                                {"seed", 26},
                                                {"controls", Value::object({{"Ring", .65}})}}));
    f.exec("music.library.save",
           Value::object({{"name", "Walking bass"}, {"source", "note(0,45,3)"}}));
    f.type("note(0,64,2)");
    f.settle();
    f.click("music.library");
    f.frame();
    gui::test::snapshot(f.r(), "music-library.png");
    CHECK(f.text("music.shelf.title") == "Two rims");
    CHECK(f.text("music.shelf.code") == rain);
    f.fill("music.shelf.search", "BASS");
    CHECK(f.text("music.shelf.title") == "Walking bass");
    CHECK_FALSE(f.node("music.shelf.insert").enabled);
    f.fill("music.shelf.search", "unknown");
    CHECK_FALSE(f.node("music.shelf.open").enabled);
    f.fill("music.shelf.search", "rims");
    f.click("music.shelf.open");
    f.frame();
    f.click("music.keep");
    f.frame();
    CHECK(f.code().text() == "note(0,64,2)");
    f.click("music.library");
    f.frame();
    f.click("music.shelf.open");
    f.frame();
    f.click("music.discard");
    f.settle();
    CHECK(f.code().text() == rain);
    CHECK(f.text("music.length") == "7");
    CHECK(f.text("music.seed") == "26");
    CHECK(f.text("music.ctrl.1.value") == "0.65");
    CHECK(f.text("music.place").starts_with("Bar 3"));
    f.r().key(SDLK_Z, ui::kCtrl);
    f.settle();
    CHECK(f.code().text() == "note(0,64,2)");
    CHECK(f.text("music.length") == "4");
    f.r().key(SDLK_Y, ui::kCtrl);
    f.settle();
    f.click("music.write");
    f.settle();
    CHECK(f.item()["recipe"]["source"] == rain);
    CHECK(f.item()["recipe"]["length"].asDouble() == 7);
    CHECK(f.app->head().items.size() == 1);
    f.beginSave();
    CHECK(f.text("music.save.confirm") == "Replace");
}

TEST_CASE(
    "music editor: insert functions as a single local edit without the example or its settings") {
    Studio f;
    if (!f.music) return;
    f.create();
    f.beginSave();
    f.click("music.save.confirm");
    f.frame();
    const std::string myScore = "play(rainGlass(.3,.4,.02), 0, 'C4', 1)";
    f.type(myScore);
    f.settle();
    f.click("music.library");
    f.frame();
    REQUIRE(f.node("music.shelf.insert").enabled);
    f.click("music.shelf.insert");
    f.settle();
    CHECK(f.code().text().find("function rainGlass") != std::string::npos);
    CHECK(f.code().text().find("@example") == std::string::npos);
    CHECK(f.code().text().ends_with(myScore));
    CHECK(f.text("music.summary").find("Audio") != std::string::npos);
    auto inserted = f.code().text();
    f.click("music.library");
    f.frame();
    f.click("music.shelf.insert");
    f.settle();
    CHECK(f.code().text() == inserted);
    f.r().key(SDLK_Z, ui::kCtrl);
    f.settle();
    CHECK(f.code().text() == myScore);
    f.r().key(SDLK_Y, ui::kCtrl);
    f.settle();
    CHECK(f.code().text() == inserted);
}

TEST_CASE("music editor: a library program uses this song's material and keeps the take period") {
    Studio f(false, true);
    if (!f.music) return;
    auto input = f.exec("music.write",
                        Value::object({{"new_track", true}, {"source", "emit(sine(440),0,1)"}}));
    f.exec("music.library.save", Value::object({{"name", "Borrowed time"},
                                                {"length", 9},
                                                {"material", true},
                                                {"source", "emit(sample(t),0,beats)"}}));
    REQUIRE(f.music->fromAudio(*model::Id::parse(input["item"].asString())));
    f.settle();
    f.click("music.write");
    f.settle();
    const auto length = f.text("music.length");
    f.click("music.library");
    f.frame();
    CHECK_FALSE(f.node("music.shelf.keep").enabled);
    gui::test::snapshot(f.r(), "music-library-light.png");
    f.click("music.shelf.open");
    f.settle();
    CHECK(f.text("music.length") == length);
    CHECK(f.text("music.material") == "Saved recording…");
    f.click("music.write");
    f.settle();
    auto take = f.exec("music.get", Value::object({{"item", "it_2"}}));
    CHECK(take["recipe"]["source"] == "emit(sample(t),0,beats)");
    CHECK(take["recipe"]["input"]["hash"] == f.item()["recipe"]["output_hash"]);
    CHECK(f.app->head().items.size() == 2);
}
TEST_CASE("music editor: moving an opened program keeps its library example independent") {
    Studio f;
    if (!f.music) return;
    f.create();
    f.click("music.write");
    f.settle();
    f.exec("music.library.save", Value::object({{"name", "Ferry"},
                                                {"length", 9},
                                                {"about", "Stretch"},
                                                {"material", true},
                                                {"source", "note(0,46,1)"}}));
    f.click("music.library");
    f.frame();
    f.click("music.shelf.open");
    f.settle();
    CHECK(f.text("music.length") == "4");
    CHECK(f.text("music.material") == "None…");
    f.beginSave();
    CHECK(f.text("music.save.length") == "9");
    CHECK(f.text("music.save.material") == "on");
    f.click("music.save.confirm");
    f.frame();
    auto fetch = [&] { return f.exec("music.library.get", Value::object({{"name", "Ferry"}})); };
    CHECK(fetch()["length"].asDouble() == 9);
    CHECK(fetch()["material"].asBool());
    f.type("note(0,66,2)");
    f.click("music.draft");
    f.choose("Keep code on a new track");
    f.settle();
    f.beginSave();
    CHECK(f.text("music.save.confirm") == "Replace");
    CHECK(f.text("music.save.about") == "Stretch");
    f.fill("music.save.length", "11");
    f.click("music.save.material");
    f.click("music.save.confirm");
    f.frame();
    CHECK(fetch()["length"].asDouble() == 11);
    CHECK_FALSE(fetch()["material"].asBool());
    CHECK(fetch()["source"] == "note(0,66,2)");
    CHECK(f.text("music.length") == "4");
}

TEST_CASE("music editor: find the current program beyond the first library page") {
    Studio f;
    if (!f.music) return;
    f.create();
    f.beginSave();
    f.fill("music.save.name", "Zither");
    f.click("music.save.confirm");
    f.frame();
    for (int i = 0; i < 25; ++i)
        f.exec("music.library.save",
               Value::object({{"name", "Bell " + std::to_string(i)}, {"source", "note(0,60,1)"}}));
    f.click("music.library");
    f.frame();
    CHECK(f.text("music.shelf.title") == "Zither");
    f.fill("music.shelf.search", "Bell");
    f.click("music.shelf.next");
    f.frame();
    CHECK(f.text("music.shelf.title") == "Bell 9");
    f.click("music.shelf.back");
    f.frame();
    CHECK(f.text("music.shelf.title") == "Bell 0");
}

model::Id musicalLane(Studio& f, bool ramp = false) {
    f.exec("music.write", Value::object({{"source", "emit(sine(220),0,12,.1)"},
                                         {"length", 12},
                                         {"new_track", true},
                                         {"name", "Cello"}}));
    auto points = Value::array();
    points.push_back(Value::object({{"beat", 0}, {"value", -2}}));
    if (ramp) points.push_back(Value::object({{"beat", 4}, {"value", -6}}));
    auto e = f.exec("env.add",
                    Value::object({{"track", "tr_1"}, {"param", "volume"}, {"points", points}}));
    return *model::Id::parse(e["env"].asString());
}

TEST_CASE("music editor: hear a gesture in the mix, jump to its line, then write one item") {
    Studio f(true);
    if (!f.music) return;
    const auto env = musicalLane(f);
    const auto start = f.app->head().version;
    REQUIRE(f.music->draw(env, 0, 4));
    f.settle();
    INFO(f.diagnostic("music.status"));
    CHECK(f.text("music.write") == "Draw item");
    CHECK(f.text("music.phrase") == "3");
    CHECK(f.text("music.summary").starts_with("Automation"));
    CHECK(f.text("music.target").find("Volume") != std::string::npos);
    CHECK(dynamic_cast<ui::Toggle&>(f.node("music.mix")).on());
    CHECK_FALSE(f.node("music.mix").enabled);
    CHECK_FALSE(f.node("music.live").visible);
    CHECK_FALSE(f.node("music.cover").visible);
    gui::test::snapshot(f.r(), "music-automation.png");
    const auto b = f.node("music.phrase").bounds();
    ui::Point point{b.x + 10 + (b.w - 20) * .35f, b.bottom() - 19};
    REQUIRE(f.node("music.phrase").hintAt(point).name.find("Line") != std::string::npos);
    f.r().pointer({.type = ui::PointerEvent::Type::Down, .pos = point, .button = 1});
    f.r().pointer({.type = ui::PointerEvent::Type::Up, .pos = point, .button = 1});
    f.settle();
    CHECK(f.code().caretLineColumn().first > 5);
    CHECK_FALSE(f.app->auditionStatus().playing);
    f.click("music.loop");
    f.r().key(SDLK_RETURN, ui::kCtrl);
    f.settle();
    CHECK(f.app->auditionStatus().playing);
    CHECK(f.app->auditionStatus().seconds == doctest::Approx(2.));
    CHECK(f.app->head().autoItems.empty());
    CHECK(f.app->head().version == start);
    CHECK_FALSE(std::filesystem::exists(f.app->rendersDir() / "auditions"));
    f.click("music.write");
    f.settle();
    REQUIRE(f.app->head().autoItems.size() == 1);
    CHECK(f.text("music.write") == "Update points");
    CHECK(f.node("music.copy").visible);
    CHECK_FALSE(f.node("music.length").enabled);
    CHECK(f.music->draftKey().empty());
    const auto id = f.app->head().autoItems.begin()->id;
    const std::string newCode = "curve(0,-6)\ncurve(beats,-2)";
    f.type(newCode);
    f.settle();
    f.click("music.write");
    f.settle();
    REQUIRE(f.app->head().autoItems.size() == 1);
    REQUIRE(f.app->head().autoItems.find(id)->music->source == newCode);
    f.panel->close();
    f.exec("history.undo");
    REQUIRE(f.music->draw(id, 2, 99));
    f.settle();
    CHECK(f.text("music.phrase") == "3");
    CHECK(f.text("music.length") == "4");
}

TEST_CASE("music editor: cover is explicit and belongs only to the chosen span") {
    Studio f(true, true);
    if (!f.music) return;
    const auto env = musicalLane(f, true);
    REQUIRE(f.music->draw(env, 0, 4));
    f.settle();
    CHECK(f.node("music.cover").visible);
    CHECK_FALSE(f.node("music.write").enabled);
    CHECK(f.node("music.cover").bounds().w >= 150);
    gui::test::snapshot(f.r(), "music-cover-light.png");
    f.click("music.preview");
    f.settle();
    CHECK(f.app->auditionStatus().playing);
    f.click("music.preview");
    f.click("music.cover");
    CHECK(f.node("music.write").enabled);
    f.fill("music.length", "2");
    f.settle();
    CHECK_FALSE(f.node("music.write").enabled);
    f.click("music.cover");
    CHECK(f.node("music.write").enabled);
    auto points = Value::array();
    points.push_back(Value::object({{"beat", 0}, {"value", -8}}));
    points.push_back(Value::object({{"beat", 4}, {"value", -1}}));
    f.exec("env.points.set", Value::object({{"env", env.str()}, {"points", points}}));
    f.settle();
    CHECK_FALSE(f.node("music.write").enabled);
    f.click("music.cover");
    f.click("music.write");
    f.settle();
    CHECK(f.app->head().autoItems.size() == 1);
    CHECK_FALSE(f.node("music.cover").visible);
    CHECK(f.node("music.write").enabled);
}

TEST_CASE("music editor: a handwritten point survives another version of the same idea") {
    Studio f;
    if (!f.music) return;
    const auto env = musicalLane(f);
    REQUIRE(f.music->draw(env, 1, 4));
    f.settle();
    f.click("music.write");
    f.settle();
    auto pts = Value::array();
    pts.push_back(Value::object({{"beat", 0}, {"value", -9}}));
    f.exec("autoitem.set", Value::object({{"item", "ai_1"}, {"points", pts}}));
    f.settle();
    INFO(f.diagnostic("music.status"));
    CHECK_FALSE(f.node("music.write").enabled);
    f.type("curve(0,-2)");
    f.settle();
    CHECK_FALSE(f.node("music.write").enabled);
    f.click("music.copy");
    f.settle();
    CHECK(f.node("music.write").enabled);
    CHECK(f.text("music.write") == "Draw item");
    f.click("music.write");
    f.settle();
    REQUIRE(f.app->head().autoItems.size() == 2);
    CHECK(f.app->head().autoItems.find(*model::Id::parse("ai_1"))->points[0].value == -9);
    CHECK(f.app->head().autoItems.find(*model::Id::parse("ai_2"))->position == 5);
    f.type("curve(0,-4)");
    f.exec("music.automate",
           Value::object({{"automation_item", "ai_2"}, {"source", "curve(0,-7)"}}));
    f.settle();
    CHECK_FALSE(f.node("music.write").enabled);
    CHECK(f.code().text() == "curve(0,-4)");
}

TEST_CASE("music editor: switching In mix during preview hears the channel mute") {
    Studio f(true);
    if (!f.music) return;
    musicalLane(f);
    f.exec("track.set", Value::object({{"track", "tr_1"}, {"mute", true}}));
    const auto before = f.app->head().version;
    REQUIRE(f.music->open("it_1"));
    f.settle();
    auto peak = [&] {
        f.settle();
        REQUIRE(f.app->auditionStatus().playing);
        f.manualBackend->run(8);
        f.app->tick();
        f.frame();
        const auto end = f.manualBackend->cycles() * 256;
        const auto& out = f.manualBackend->capture().channels[0];
        float mx = 0;
        for (auto n = end - 1024; n < end; ++n) mx = std::max(mx, std::abs(out[n]));
        return mx;
    };
    f.click("music.preview");
    CHECK(peak() > .05f);
    f.click("music.mix");
    CHECK(peak() < .00001f);
    f.click("music.mix");
    CHECK(peak() > .05f);
    CHECK(f.app->head().version == before);
    CHECK_FALSE(std::filesystem::exists(f.app->rendersDir() / "auditions"));
}

TEST_CASE("music editor: a revision typed during Draw can be written after a project undo") {
    Studio f;
    if (!f.music) return;
    auto env = musicalLane(f);
    REQUIRE(f.music->draw(env, 3, 4));
    f.settle();
    const auto source = f.code().text();
    f.click("music.write");
    f.type("curve(0,-3)");
    f.settle();
    REQUIRE(f.app->head().autoItems.size() == 1);
    CHECK(f.app->head().autoItems.begin()->value->music->source == source);
    CHECK(f.text("music.write") == "Update points");
    CHECK_FALSE(f.music->draftKey().empty());
    f.exec("history.undo");
    f.settle();
    CHECK_FALSE(f.node("music.write").enabled);
    f.click("music.draft");
    f.choose("Keep code on a free span");
    f.settle();
    CHECK(f.code().text() == "curve(0,-3)");
    f.click("music.write");
    f.settle();
    REQUIRE(f.app->head().autoItems.size() == 1);
    const auto& replacement = *f.app->head().autoItems.begin()->value;
    CHECK(replacement.position == 3);
    CHECK(replacement.music->source == "curve(0,-3)");
    CHECK(f.music->draftKey().empty());
}

TEST_CASE("music editor: Make room remembers its recording after the source item is removed") {
    Studio f;
    if (!f.music) return;
    const auto env = musicalLane(f);
    REQUIRE(f.music->draw(env, 0, 4));
    f.settle();
    f.click("music.examples");
    f.choose("Make room");
    f.settle();
    f.click("music.material");
    f.choose("Cello   ·   it_1");
    f.settle();
    INFO(f.diagnostic("music.status"));
    REQUIRE(f.code().text().find("level(") != std::string::npos);
    f.click("music.write");
    f.settle();
    REQUIRE(f.app->head().autoItems.size() == 1);
    const auto id = f.app->head().autoItems.begin()->id;
    const auto& original = *f.app->head().autoItems.find(id);
    REQUIRE(original.music->input);
    REQUIRE(original.points.size() > 3);
    CHECK(original.points[1].value < -2);
    const auto points = original.points;
    f.panel->close();
    f.exec("item.remove", Value::object({{"item", "it_1"}}));
    REQUIRE(f.music->draw(id, 0, 4));
    f.settle();
    CHECK(f.node("music.write").enabled);
    f.click("music.write");
    f.settle();
    CHECK(f.app->head().autoItems.find(id)->points == points);
}

TEST_CASE(
    "music editor: a different program committed before the draw result is polled is a conflict") {
    Studio f;
    if (!f.music) return;
    const auto lane = musicalLane(f);
    REQUIRE(f.music->draw(lane, 0, 4));
    f.settle();
    SUBCASE("the first write") {}
    SUBCASE("updating the same item") {
        f.click("music.write");
        f.settle();
    }
    const std::string mine = "curve(0,-3)";
    const std::string theirs = "curve(0,-3) -- same sound, different code";
    f.type(mine);
    f.settle();
    f.click("music.write");
    f.exec("job.wait", Value::object({{"job", f.music->jobId()}}));
    f.exec("music.automate", Value::object({{"automation_item", "ai_1"}, {"source", theirs}}));
    f.settle();
    CHECK(f.code().text() == mine);
    CHECK_FALSE(f.music->draftKey().empty());
    CHECK_FALSE(f.node("music.write").enabled);
    CHECK(f.text("music.target") == "Changed");
    f.type("curve(0,-4)");
    f.settle();
    CHECK_FALSE(f.node("music.write").enabled);
    f.click("music.draft");
    f.choose("Keep code on a free span");
    f.settle();
    f.click("music.write");
    f.settle();
    REQUIRE(f.app->head().autoItems.size() == 2);
    CHECK(f.app->head().autoItems.find(*model::Id::parse("ai_1"))->music->source == theirs);
    CHECK(f.app->head().autoItems.find(*model::Id::parse("ai_2"))->music->source == "curve(0,-4)");
}

TEST_CASE("music editor: a bad length or seed clears the pending note display") {
    Studio f;
    if (!f.music) return;
    f.create();
    f.fill("music.length", "0");
    f.settle();
    CHECK(f.text("music.summary") == "Invalid length");
    CHECK(f.text("music.phrase") == "0");
    f.fill("music.length", "4");
    f.settle();
    CHECK(f.text("music.phrase") != "0");
    f.fill("music.seed", "-1");
    f.settle();
    CHECK(f.text("music.summary") == "Invalid seed");
    CHECK(f.text("music.phrase") == "0");
}
TEST_CASE("music editor: try a sparse keyboard before there is a phrase") {
    Studio f(true, true);
    if (!f.music) return;
    const auto v = f.app->head().version;
    f.create();
    f.type(R"(
local pads = by_key({C2=110,["C#2"]=170,E2=230,[127]=880})
local sides = by_key({C2=-1,E2=1},0)
local v = sine(pads) * decay(.12)
instrument("Fired clay", pan(v,sides) * oneshot(.45))
)");
    f.settle();
    auto& keyboard = f.node("music.keys");
    REQUIRE(keyboard.visible);
    REQUIRE(keyboard.enabled);
    CHECK(keyboard.valueText() == "C2");
    CHECK(f.text("music.preview") == "Try key");
    CHECK_FALSE(f.node("music.write").enabled);
    CHECK(f.node("music.live").enabled);
    const auto b = keyboard.bounds();
    const ui::Point sharp{b.x + 19 + (b.w - 38) / 14, b.y + 10};
    CHECK(keyboard.hintAt(sharp).name.find("C#2") != std::string::npos);
    const auto click = [&](ui::Point p) {
        f.r().pointer({.type = ui::PointerEvent::Type::Down, .pos = p, .button = 1});
        f.r().pointer({.type = ui::PointerEvent::Type::Up, .pos = p, .button = 1});
        f.settle();
    };
    click(sharp);
    CHECK(keyboard.valueText() == "C#2");
    const auto first = f.app->auditionStatus();
    REQUIRE(first.playing);
    CHECK(first.seconds == doctest::Approx(.45));
    CHECK_FALSE(first.scoreBeat.has_value());
    gui::test::snapshot(f.r(), "music-keys-light.png");
    click({sharp.x + 4, b.bottom() - 6});  // D2 has no sample
    CHECK(f.app->auditionStatus().path == first.path);
    CHECK(keyboard.valueText() == "C#2");
    f.r().focus(&keyboard);
    f.r().key(SDLK_RIGHT, 0);
    f.settle();
    CHECK(keyboard.valueText() == "E2");
    CHECK(f.app->auditionStatus().path != first.path);
    f.r().key(SDLK_RIGHT, 0);
    f.settle();
    CHECK(keyboard.valueText() == "G9");
    f.click("music.preview");
    CHECK_FALSE(f.app->auditionStatus().playing);
    f.click("music.preview");
    f.settle();
    CHECK(f.app->auditionStatus().playing);
    CHECK(f.app->head().version == v);
}

TEST_CASE("music editor: keys are always dry even with In mix and Loop") {
    Studio f(true);
    if (!f.music) return;
    f.create();
    f.click("music.mix");
    f.click("music.loop");
    f.settle();
    auto& keyboard = f.node("music.keys");
    CHECK(keyboard.valueText() == "C4");
    f.r().focus(&keyboard);
    f.r().key(SDLK_SPACE, 0);
    f.settle();
    REQUIRE(f.app->auditionStatus().playing);
    CHECK_FALSE(f.app->auditionStatus().scoreBeat.has_value());
    gui::test::snapshot(f.r(), "music-keys.png");
    f.manualBackend->run(128);
    f.app->tick();
    f.frame();
    CHECK_FALSE(f.app->auditionStatus().playing);
    f.type("note(0,60,1)");
    f.settle();
    CHECK_FALSE(f.node("music.keys").visible);
}

TEST_CASE("music editor: Preview follows the checked kind and current map") {
    Studio f(true);
    if (!f.music) return;
    f.create();
    f.type(R"(
local n=control('Notes',0,0,4)
local v=instrument('Piano', sine(pitch)*decay(.1)*oneshot(.3))
for i=1,math.floor(n) do play(v,(i-1)/2,60,.4) end
)");
    SUBCASE("a key before the first check") {
        f.r().key(SDLK_RETURN, ui::kCtrl);
        f.settle();
        REQUIRE(f.app->auditionStatus().playing);
        CHECK_FALSE(f.app->auditionStatus().scoreBeat.has_value());
        CHECK(f.text("music.status").find("no events") == std::string::npos);
        CHECK(f.text("music.summary").starts_with("Instrument"));
    }
    SUBCASE("a knob creates a phrase and removes it again") {
        f.settle();
        for (const auto count : {"4", "0"}) {
            f.fill("music.ctrl.1.value", count);
            f.r().key(SDLK_RETURN, ui::kCtrl);
            f.settle();
            INFO(f.diagnostic("music.status"));
            const bool phrase = count[0] == '4';
            CHECK(f.text("music.phrase") == count);
            REQUIRE(f.app->auditionStatus().playing);
            CHECK(f.app->auditionStatus().scoreBeat.has_value() == phrase);
            CHECK(f.node("music.write").enabled == phrase);
        }
    }
    SUBCASE("a knob moves a sparse map before a scheduled key strike") {
        f.type(
            "local n=control('Root',36,36,60)\n"
            "instrument('Kit',sine(by_key({[math.floor(n)]=200}))*decay(.1)*oneshot(.3))");
        f.settle();
        CHECK(f.text("music.keys") == "C2");
        f.fill("music.ctrl.1.value", "60");
        f.r().key(SDLK_RETURN, ui::kCtrl);
        f.settle();
        INFO(f.diagnostic("music.status"));
        CHECK(f.text("music.keys") == "C4");
        CHECK(f.app->auditionStatus().playing);
    }
    SUBCASE("a later audition takes priority while the check is running") {
        f.r().key(SDLK_RETURN, ui::kCtrl);
        f.exec("music.preview", Value::object({{"source", "note(0,60,1)"}, {"play", true}}));
        const auto other = f.app->auditionStatus().path;
        f.settle();
        REQUIRE(!other.empty());
        CHECK(f.app->auditionStatus().path == other);
    }
    CHECK(f.app->head().items.empty());
}

TEST_CASE("music editor: keyboard gestures end across a recheck and commit a field on press") {
    Studio f(true);
    if (!f.music) return;
    f.create();
    const auto b = f.node("music.keys").bounds();
    const ui::Point c{b.x + 20 + (b.w - 38) / 28, b.bottom() - 6};
    const ui::Point g{c.x + 4 * (b.w - 38) / 14, c.y};
    using Type = ui::PointerEvent::Type;
    SUBCASE("release while the tempo changes") {
        f.r().pointer({.type = Type::Down, .pos = c, .button = 1});
        f.settle();
        CHECK(f.text("music.keys") == "C3");
        f.exec("tempo.set", json::parse(R"({"points":[{"beat":0,"bpm":91}]})").value());
        f.frame();
        f.r().pointer({.type = Type::Up, .pos = c, .button = 1});
        f.settle();
        const auto label = f.app->auditionStatus().path;
        f.r().pointer({.type = Type::Move, .pos = g});
        f.settle();
        CHECK(f.text("music.keys") == "C3");
        CHECK(f.app->auditionStatus().path == label);
    }
    SUBCASE("a key click takes the value in the field") {
        f.fill("music.ctrl.1.value", "0.7");
        f.r().pointer({.type = Type::Down, .pos = g, .button = 1});
        f.r().pointer({.type = Type::Up, .pos = g, .button = 1});
        f.settle();
        CHECK(f.text("music.ctrl.1.value") == "0.7");
        CHECK(f.text("music.keys") == "G3");
        const auto info = f.app->auditionStatus();
        REQUIRE(info.playing);
        CHECK_FALSE(info.scoreBeat.has_value());
        f.click("music.loop");
        f.click("music.mix");
        f.settle();
        CHECK(f.app->auditionStatus().path == info.path);
    }
    SUBCASE("small trackpad ticks accumulate") {
        for (int i = 0; i < 7; ++i) f.r().pointer({.type = Type::Wheel, .pos = c, .wheelY = .25f});
        CHECK(f.text("music.keys") == "C4");
        f.r().pointer({.type = Type::Wheel, .pos = c, .wheelY = .25f});
        CHECK(f.text("music.keys") == "C6");
    }
}

TEST_CASE("music editor: a written bar points at the notes rather than the playback call") {
    Studio f(true);
    if (!f.music) return;
    f.create();
    f.type(R"(local part = phrase([[
voice low
1: C3:q r:*
voice high
1: r:h C5:q r:*
]])
play(sine(pitch), part))");
    f.settle();
    auto& phrase = f.node("music.phrase");
    const auto b = phrase.bounds();
    const ui::Point point{b.x + b.w * .6f, b.y + 28};
    CHECK(phrase.hintAt(point).name.find("Line 5") != std::string::npos);
    f.r().pointer({.type = ui::PointerEvent::Type::Down, .pos = point, .button = 1});
    f.r().pointer({.type = ui::PointerEvent::Type::Up, .pos = point, .button = 1});
    f.settle();
    CHECK(f.code().caretLineColumn().first == 5);
    CHECK(f.app->auditionStatus().playing);
    CHECK(f.app->auditionStatus().seconds == doctest::Approx(.5));
    f.type("local v = phrase([[\n1: C4:w\n2: Q2:w\n]])\nnote(v)");
    f.settle();
    REQUIRE_FALSE(f.code().marks().empty());
    CHECK(f.code().marks().front().line == 3);
    CHECK(f.code().marks().front().column == 4);
    CHECK(f.app->head().items.empty());
}

TEST_CASE("music editor: inside a played note the ear can follow it back to the filter") {
    Studio f(true);
    if (!f.music) return;
    f.create();
    const auto version = f.app->head().version;
    const std::string source = R"(local open=knob("Open",.64,0,1)
local bow=saw(pitch) * .5
local air=highpass(noise(), 3800) * .13
local reed=lowpass(bow+air, 350+open*1400)
local v=instrument("Reed",tanh(reed*2.4)*attack(.014)*decay(.2))
play(v,0,"C3",1)
play(v,2,"C5",1.5))";
    f.type(source);
    f.frame();
    auto job = f.music->jobId();
    REQUIRE_FALSE(job.empty());
    f.settle();
    CHECK_FALSE(f.dispatcher->jobs().status(job));
    REQUIRE(f.node("music.inside").visible);
    const auto b = f.node("music.phrase").bounds();
    const ui::Point p{b.x + b.w * .6f, b.y + 28};
    CHECK(f.node("music.phrase").hintAt(p).name.find("Right-click") != std::string::npos);
    f.r().pointer({.type = ui::PointerEvent::Type::Down, .pos = p, .button = 3});
    f.r().pointer({.type = ui::PointerEvent::Type::Up, .pos = p, .button = 3});
    job = f.music->jobId();
    REQUIRE_FALSE(job.empty());
    f.settle();
    CHECK_FALSE(f.dispatcher->jobs().status(job));
    CHECK_FALSE(f.app->auditionStatus().playing);
    REQUIRE(f.node("music.trace").visible);
    CHECK_FALSE(f.code().visible);
    CHECK(f.text("music.trace.title").find("C5") != std::string::npos);
    CHECK(f.text("music.trace.title").find("Beat 2") != std::string::npos);
    CHECK(f.r().focused() == &f.node("music.trace.rows"));
    REQUIRE(f.text("music.trace.rows").find("High-pass") != std::string::npos);
    gui::test::snapshot(f.r(), "music-inside.png");
    f.r().key(SDLK_SPACE, 0);
    job = f.music->jobId();
    f.settle();
    CHECK_FALSE(f.dispatcher->jobs().status(job));
    CHECK(f.app->auditionStatus().playing);
    CHECK(f.node("music.status").hint.name.find("Tap") != std::string::npos);
    CHECK(f.app->auditionStatus().seconds == doctest::Approx(.75));
    f.manualBackend->run(40);
    f.app->tick();
    f.frame();
    gui::test::snapshot(f.r(), "music-tap.png");
    f.r().key(SDLK_B, 0);
    f.settle();
    CHECK(f.node("music.status").hint.name.find("Without") != std::string::npos);
    f.r().key(SDLK_D, 0);
    f.settle();
    CHECK(f.node("music.status").hint.name.starts_with("Dry note"));
    f.r().key(SDLK_RETURN, 0);
    f.frame();
    CHECK(f.code().visible);
    CHECK(f.r().focused() == &f.code());
    CHECK(f.code().caretLineColumn().first == 3);
    CHECK(f.app->head().version == version);
    CHECK(f.code().text() == source);
    CHECK(f.app->head().items.empty());
}

TEST_CASE("music editor: inside a key, mute only one contribution and keep the dry voice") {
    Studio f(true, true);
    if (!f.music) return;
    f.create();
    f.type(R"(local body = sine(pitch)*decay(.11)
local edge = .3*sine(pitch*2.4)*decay(.032)
local v = instrument("Cup", body + edge))");
    f.settle();
    f.click("music.inside");
    f.settle();
    REQUIRE(f.node("music.trace").visible);
    CHECK(f.text("music.trace.title").find("C4") != std::string::npos);
    f.r().key(SDLK_END, 0);
    f.frame();
    CHECK(f.text("music.trace.rows").starts_with("Sum"));
    REQUIRE(f.node("music.trace.without").visible);
    CHECK(f.text("music.trace.without") == "Mute A");
    CHECK(f.text("music.trace.second") == "Mute B");
    gui::test::snapshot(f.r(), "music-inside-light.png");
    f.click("music.trace.second");
    f.settle();
    auto a = f.app->auditionStatus().path;
    REQUIRE_FALSE(a.empty());
    f.click("music.trace.without");
    f.settle();
    const auto b = f.app->auditionStatus().path;
    REQUIRE_FALSE(b.empty());
    CHECK(a != b);
    f.r().focus(&f.node("music.keys"));
    f.r().key(SDLK_RIGHT, 0);
    f.settle();
    CHECK(f.text("music.trace.title").find("C#4") != std::string::npos);
    CHECK(f.app->auditionStatus().path != b);
    f.click("music.trace.detail");
    f.settle();
    CHECK(f.text("music.trace.detail") == "Sound path");
    f.r().focus(&f.node("music.trace.rows"));
    f.r().key(SDLK_HOME, 0);
    f.frame();
    CHECK_FALSE(f.node("music.trace.tap").enabled);
    const auto before = f.app->auditionStatus().path;
    f.r().key(SDLK_SPACE, 0);
    f.settle();
    CHECK(f.app->auditionStatus().path == before);
    f.r().key(SDLK_ESCAPE, 0);
    f.frame();
    CHECK(f.code().visible);
    CHECK_FALSE(f.node("music.trace").visible);
}

TEST_CASE("music editor: inside follows control changes and gives up a superseded result") {
    Studio f(true);
    if (!f.music) return;
    f.create();
    f.type(R"(local n=control('Root',36,36,60)
local v=instrument('Tile',sine(by_key({[math.floor(n)]=330})) * oneshot(.28)))");
    f.settle();
    f.click("music.inside");
    f.settle();
    REQUIRE(f.text("music.trace.title").find("C2") != std::string::npos);
    f.fill("music.ctrl.1.value", "60");
    f.r().key(SDLK_RETURN, 0);
    f.settle();
    CHECK(f.text("music.trace.title").find("C4") != std::string::npos);
    f.click("music.vary");
    f.settle();
    CHECK(f.app->auditionStatus().playing);
    CHECK(f.node("music.status").hint.name.find("C4") != std::string::npos);
    f.click("music.trace.detail");
    const auto old = f.music->jobId();
    REQUIRE_FALSE(old.empty());
    f.click("music.inside");
    CHECK_FALSE(f.dispatcher->jobs().status(old));
    f.settle();
    CHECK(f.code().visible);
    CHECK_FALSE(f.node("music.trace").visible);
    f.click("music.inside");
    auto abandoned = f.music->jobId();
    REQUIRE_FALSE(abandoned.empty());
    f.panel->close();
    CHECK_FALSE(f.dispatcher->jobs().status(abandoned));
    CHECK(f.music->jobId().empty());
    CHECK_FALSE(f.music->draftKey().empty());
    CHECK(f.app->head().items.empty());
}
TEST_CASE("music editor: inside has pages and works without a playback device") {
    Studio f;
    if (!f.music) return;
    f.create();
    f.type(R"(local n=control('Partials',60,1,64)
local s=sine(110)
for i=2,n do s=s+sine(110*i)/i end
emit(s,0,.5))");
    f.settle();
    f.click("music.inside");
    f.settle();
    CHECK(f.node("music.trace.next").visible);
    CHECK_FALSE(f.node("music.trace.prev").enabled);
    f.click("music.trace.next");
    f.settle();
    CHECK(f.node("music.trace.prev").enabled);
    CHECK(f.text("music.trace.count").starts_with("65"));
    f.fill("music.ctrl.1.value", "2");
    f.r().focus(&f.node("music.trace.rows"));
    f.settle();
    CHECK_FALSE(f.node("music.trace.next").visible);
    f.r().key(SDLK_END, 0);
    f.frame();
    CHECK(f.text("music.trace.info").find("L3") != std::string::npos);
    f.click("music.trace.tap");
    f.settle();
    CHECK(f.text("music.status").find("engine") != std::string::npos);
    CHECK(f.node("music.trace.line").enabled);
    f.click("music.trace.line");
    f.frame();
    CHECK(f.code().caretLineColumn().first == 3);
    CHECK(f.code().visible);
}
TEST_CASE("music editor: MIDI and readings have no misleading path through the reference voice") {
    Studio f;
    if (!f.music) return;
    f.create();
    for (const auto& text : {"note(0,60,1)", "report('v',3)"}) {
        f.type(text);
        f.settle();
        CHECK_FALSE(f.node("music.inside").visible);
        CHECK_FALSE(f.node("music.trace").visible);
        CHECK(f.code().visible);
    }
}

TEST_CASE("music editor: inside shortcuts stay local through a measurement, a write and undo") {
    Studio f(true);
    if (!f.music) return;
    f.create();
    f.type(R"(local v=lowpass(saw(pitch),knob("Tone",820,500,1100))
play(v,0,48,.5)
play(v,2,72,1))");
    f.settle();
    int leaked = 0;
    f.panel->onUnhandledKey = [&](const auto&, auto&) {
        ++leaked;
        return true;
    };
    f.click("music.inside");
    REQUIRE_FALSE(f.music->jobId().empty());
    for (auto key : {SDLK_SPACE, SDLK_HOME, SDLK_END, SDLK_D, SDLK_B, SDLK_A, SDLK_RETURN})
        f.r().key(key);
    CHECK(leaked == 0);
    f.settle();
    REQUIRE(f.text("music.trace.title").find("C3") != std::string::npos);
    f.click("music.trace.tap");
    f.settle();
    f.r().key(SDLK_D);
    f.settle();
    CHECK(f.node("music.status").hint.name.starts_with("Dry note"));
    f.r().key(SDLK_SPACE);
    f.settle();
    CHECK(f.node("music.status").hint.name.starts_with("Tap"));
    f.click("music.write");
    const auto b = f.node("music.phrase").bounds();
    const ui::Point p{b.x + b.w * .6f, b.y + 28};
    auto select = [&] {
        f.r().pointer({.type = ui::PointerEvent::Type::Down, .pos = p, .button = 1});
        f.r().pointer({.type = ui::PointerEvent::Type::Up, .pos = p, .button = 1});
        f.settle();
    };
    select();
    f.click("music.trace.dry");
    f.settle();
    CHECK(f.text("music.trace.title").find("C3") != std::string::npos);
    CHECK(f.app->auditionStatus().seconds == doctest::Approx(.25));
    f.r().key(SDLK_HOME);
    f.r().key(SDLK_DOWN);
    f.frame();
    const auto before = f.text("music.trace.line");
    select();
    REQUIRE(f.text("music.trace.title").find("C5") != std::string::npos);
    CHECK(f.text("music.trace.line") == before);
    f.r().focus(&f.node("music.ctrl.1"));
    f.r().key(SDLK_RIGHT);
    f.settle();
    f.r().key(SDLK_Z, ui::kCtrl);
    f.settle();
    REQUIRE(f.node("music.trace").visible);
    CHECK(f.text("music.ctrl.1.value") == "820");
    f.click("music.trace.dry");
    f.settle();
    f.r().key(SDLK_ESCAPE);
    f.frame();
    CHECK(f.panel->isOpen());
    CHECK(f.code().visible);
    CHECK(leaked == 0);
}

TEST_CASE("music editor: tune a decimal in the draft without touching the project") {
    Studio f(true);
    if (!f.music) return;
    f.create();
    const auto version = f.app->head().version;
    f.type("local ratio=2.02\nplay(sine(pitch*ratio)*decay(.1),0,60,1)");
    f.settle();
    const auto source = f.code().text();
    const auto token = f.music->draftKey();
    f.dragDigit(0, 15, 12, false, false);
    REQUIRE(f.code().text().starts_with("local ratio=2.14"));
    CHECK(f.music->draftKey() == token);
    CHECK(f.text("music.status").starts_with("2.14"));
    CHECK(f.music->jobId().empty());
    gui::test::snapshot(f.r(), "music-tune.png");
    f.r().key(SDLK_RETURN, ui::kCtrl);
    f.r().key(SDLK_Z, ui::kCtrl);
    CHECK(f.music->jobId().empty());
    REQUIRE(f.code().adjusting());
    SUBCASE("cancel the provisional spelling") {
        f.r().key(SDLK_ESCAPE);
        f.settle();
        REQUIRE(f.panel->isOpen());
        CHECK_FALSE(f.code().adjusting());
        CHECK(f.code().text() == source);
        CHECK(f.music->draftKey() == token);
        CHECK_FALSE(f.app->auditionStatus().playing);
    }
    SUBCASE("release, hear and undo in one step") {
        auto pos = f.digit(0, 15);
        pos.x += 72;
        f.r().pointer({ui::PointerEvent::Type::Up, pos, 1, 1, ui::kCtrl});
        f.settle();
        CHECK(f.app->auditionStatus().playing);
        CHECK(f.music->draftKey() != token);
        const auto tuned = f.code().text();
        CHECK(tuned.starts_with("local ratio=2.14"));
        f.r().key(SDLK_Z, ui::kCtrl);
        f.settle();
        CHECK(f.code().text() == source);
        f.r().key(SDLK_Y, ui::kCtrl);
        f.settle();
        CHECK(f.code().text() == tuned);
        f.dragDigit(0, 15, -1, true);
        f.settle();
        CHECK(f.code().text().starts_with("local ratio=2.139"));
        f.click("music.write");
        f.settle();
        CHECK(f.item()["recipe"]["source"].asString() == f.code().text());
        f.exec("history.undo");
    }
    CHECK(f.app->head().version == version);
}

TEST_CASE("music editor: tuning after a visit inside a note replays that note") {
    Studio f(true);
    if (!f.music) return;
    f.create();
    f.type(
        "local ratio=2.02\nlocal v=sine(pitch*ratio)*decay(.1)\nplay(v,0,48,.5)\nplay(v,2,72,1.5)");
    f.settle();
    const auto b = f.node("music.phrase").bounds();
    const ui::Point p{b.x + b.w * .6f, b.y + 28};
    using Type = ui::PointerEvent::Type;
    f.r().pointer({Type::Down, p, 3});
    f.r().pointer({Type::Up, p, 3});
    f.settle();
    REQUIRE(f.text("music.trace.title").find("C5") != std::string::npos);
    f.r().key(SDLK_RETURN);
    f.frame();
    REQUIRE(f.code().visible);
    for (int i = 0; i < 2; ++i) {
        f.dragDigit(0, 15, 2);
        f.settle();
        CHECK(f.app->auditionStatus().seconds == doctest::Approx(.75));
        CHECK(f.node("music.status").hint.name.starts_with("Dry note    Line 4"));
    }
    f.r().key(SDLK_RETURN, ui::kCtrl);
    f.settle();
    CHECK(f.app->auditionStatus().seconds == doctest::Approx(2));
}

TEST_CASE("music editor: tune report values offline without opening a popup") {
    Studio f;
    if (!f.music) return;
    f.create();
    f.type("report('Pitch',440)");
    f.settle();
    f.dragDigit(0, 15, 1);
    f.settle();
    CHECK(f.code().text() == "report('Pitch',540)");
    CHECK(f.text("music.status").find("engine") == std::string::npos);
    CHECK(f.node("music.readings").visible);
}

TEST_CASE("music editor: rapid tuning and comparison remember the selected attack") {
    Studio f(true);
    if (!f.music) return;
    f.create();
    f.type(
        "local repeats=2\nlocal v=sine(pitch)*decay(.1)\nfor i=1,repeats do play(v,0,48,.5) "
        "end\nplay(v,2,72,1.5)");
    f.settle();
    const auto b = f.node("music.phrase").bounds();
    const ui::Point p{b.x + b.w * .6f, b.y + 28};
    using Type = ui::PointerEvent::Type;
    f.r().pointer({Type::Down, p, 1});
    f.r().pointer({Type::Up, p, 1});
    f.settle();
    REQUIRE(f.app->auditionStatus().seconds == doctest::Approx(.75));
    const auto before = f.code().text();
    const int digit = static_cast<int>(before.find(".1)") - before.find('\n'));
    SUBCASE("compare with undo and redo") {
        f.dragDigit(1, digit, 1);
        f.settle();
        auto take = f.app->auditionStatus().path;
        f.r().key(SDLK_Z, ui::kCtrl);
        f.settle();
        CHECK(f.code().text() == before);
        CHECK(f.app->auditionStatus().path != take);
        CHECK(f.app->auditionStatus().seconds == doctest::Approx(.75));
        f.r().key(SDLK_Y, ui::kCtrl);
        f.settle();
        CHECK(f.app->auditionStatus().seconds == doctest::Approx(.75));
        f.r().key(SDLK_Z, ui::kCtrl);
        f.settle();
        f.dragDigit(1, digit, 2);
    }
    SUBCASE("press again before the next check finishes") {
        f.dragDigit(1, digit, 1);
        f.dragDigit(1, digit, 2);
    }
    SUBCASE("recover from an invalid value") {
        f.dragDigit(1, digit, -1);
        f.settle();
        REQUIRE(f.code().text().find("decay(.0)") != std::string::npos);
        f.dragDigit(1, digit, 2);
    }
    SUBCASE("an extra loop iteration displaces the addressed event") {
        f.dragDigit(0, 14, 1);
        f.settle();
        REQUIRE(f.code().text().starts_with("local repeats=3"));
        CHECK(f.app->auditionStatus().seconds == doctest::Approx(2));
        CHECK(f.node("music.status").hint.name.starts_with("Full score"));
        return;
    }
    f.settle();
    CHECK(f.app->auditionStatus().seconds == doctest::Approx(.75));
    CHECK(f.node("music.status").hint.name.starts_with("Dry note    Line 4"));
}

TEST_CASE("music editor: changing precision while tuning preserves the last value") {
    Studio f;
    if (!f.music) return;
    f.create();
    f.type("note(0,60,2.02)");
    f.settle();
    f.dragDigit(0, 13, 12, false, false);
    REQUIRE(f.code().text() == "note(0,60,2.14)");
    using Type = ui::PointerEvent::Type;
    auto p = f.digit(0, 13);
    p.x += 73;
    f.r().pointer({Type::Move, p, 0, 1, ui::kCtrl | ui::kShift});
    CHECK(f.code().text() == "note(0,60,2.14)");
    p.x += 5;
    f.r().pointer({Type::Move, p, 0, 1, ui::kCtrl | ui::kShift});
    CHECK(f.code().text() == "note(0,60,2.141)");
    p.x += 6;
    f.r().pointer({Type::Up, p, 1, 1, ui::kCtrl});
    f.settle();
    CHECK(f.code().text() == "note(0,60,2.151)");
}

TEST_CASE("music editor: hear the player's edits or just the code before writing another take") {
    Studio f(true);
    if (!f.music) return;
    f.create();
    f.type("local touch=control('Touch',90,1,127)\nnote(0,48,1,touch)\nnote(2,60,1,touch)");
    f.click("music.write");
    f.settle();
    CHECK_FALSE(f.node("music.keep-edits").visible);
    f.exec(
        "midi.edit",
        requireValue(json::parse(
            R"({"item":"it_1","ops":[{"op":"add","start":3,"length":0.5,"velocity":72,"pitch":72},{"op":"velocity","notes":[0],"velocity":51}]})")));
    f.settle();
    const auto version = f.app->head().version;
    auto& keep = dynamic_cast<ui::Toggle&>(f.node("music.keep-edits"));
    REQUIRE(keep.visible);
    REQUIRE(keep.on());
    CHECK(f.text("music.phrase") == "3");
    CHECK(f.text("music.edits.info").find("2 added") != std::string::npos);
    gui::test::snapshot(f.r(), "music-keep.png");
    const auto b = f.node("music.phrase").bounds();
    const ui::Point p{b.x + b.w * .8f, b.y + 28};
    CHECK(f.node("music.phrase").hintAt(p).name.find("Piano roll") != std::string::npos);
    const auto caret = f.code().caret();
    f.r().pointer({ui::PointerEvent::Type::Down, p, 1});
    f.r().pointer({ui::PointerEvent::Type::Up, p, 1});
    f.settle();
    CHECK(f.code().caret() == caret);
    CHECK(f.node("music.status").hint.name.starts_with("Piano-roll note"));
    CHECK(f.app->auditionStatus().seconds == doctest::Approx(.3));
    f.click("music.keep-edits");
    f.settle();
    CHECK_FALSE(keep.on());
    CHECK(f.text("music.phrase") == "2");
    CHECK(f.app->head().version == version);
    SUBCASE("clean take keeps the player's take as an alternative") {
        f.click("music.write");
        f.settle();
        CHECK_FALSE(f.item()["modified"].asBool());
        CHECK_FALSE(keep.visible);
        CHECK(f.text("music.phrase") == "2");
    }
    SUBCASE("the switch remembers the choice across a control change") {
        f.click("music.keep-edits");
        f.settle();
        f.fill("music.ctrl.1.value", "75");
        f.r().focus(&f.code());
        f.settle();
        REQUIRE(keep.on());
        f.click("music.write");
        f.settle();
        CHECK(f.item()["modified"].asBool());
        CHECK(f.text("music.phrase") == "3");
        REQUIRE(keep.on());
        const auto& s = f.app->head();
        const auto& seq =
            s.midi.find(*s.takes.find(*model::Id::parse(f.item()["take"].asString()))->source)
                ->sequence;
        REQUIRE(seq.notes.size() == 3);
        CHECK(seq.notes[0].velocity == 51);
        CHECK(seq.notes[1].velocity == 75);
    }
}

TEST_CASE("music editor: a conflicting piano-roll change can be left on the previous take") {
    Studio f;
    if (!f.music) return;
    f.create();
    f.type("note(0,60,1)\nnote(2,67,1)");
    f.click("music.write");
    f.settle();
    f.exec("midi.edit",
           requireValue(json::parse(R"({"item":"it_1","ops":[{"op":"remove","notes":[1]}]})")));
    f.settle();
    REQUIRE(f.node("music.keep-edits").visible);
    f.type("note(0,60,1)\nnote(2,69,1)");
    f.settle();
    CHECK(f.text("music.status").find("conflicts") != std::string::npos);
    CHECK(f.node("music.keep-edits").enabled);
    const auto version = f.app->head().version;
    f.click("music.write");
    f.settle();
    CHECK(f.app->head().version == version);
    f.click("music.keep-edits");
    f.settle();
    CHECK(f.text("music.phrase") == "2");
    CHECK(f.text("music.status").find("conflicts") == std::string::npos);
    f.click("music.write");
    f.settle();
    CHECK(f.item()["take"] == "tk_2");
    CHECK_FALSE(f.item()["modified"].asBool());
}

TEST_CASE("music editor: answer a played MIDI part, refresh it explicitly and keep the reply") {
    Studio f(true);
    if (!f.music) return;
    f.exec("music.write",
           Value::object({{"new_track", true},
                          {"position", 8},
                          {"length", 6},
                          {"name", "Hands"},
                          {"source", "note(0,60,.25) note(.5,67,.5) note(4,72,1)"}}));
    f.state.selectedItems = {"it_1"};
    f.actions->invoke("ui.music.part");
    REQUIRE(f.panel->isOpen());
    f.settle();
    CHECK(f.text("music.place").starts_with("Bar 3"));
    CHECK(f.text("music.target") == "New track…");
    CHECK(f.text("music.length") == "6");
    CHECK(f.text("music.part") == "Hands…");
    CHECK(f.text("music.material") == "None…");
    CHECK(f.code().text().find("n.ring") != std::string::npos);
    INFO(f.diagnostic("music.status"));
    f.click("music.preview");
    f.settle();
    REQUIRE(f.app->auditionStatus().playing);
    f.click("music.write");
    f.settle();
    auto reply = [&] { return f.exec("music.get", Value::object({{"item", "it_2"}})); };
    CHECK(f.text("music.part") == "Saved part…");
    auto original = reply();
    REQUIRE(original["part"]["status"] == "current");
    CHECK(original["part"]["notes"] == 3);
    CHECK(original["position"] == 8.);
    f.exec("midi.edit", requireValue(json::parse(
                            R"({"item":"it_1","ops":[{"op":"move","notes":[0],"semitones":5}]})")));
    f.settle();
    CHECK(f.text("music.part") == "Saved · changed…");
    CHECK(f.music->draftKey().empty());
    gui::test::snapshot(f.r(), "music-part-changed.png");
    f.click("music.part");
    f.frame();
    gui::test::snapshot(f.r(), "music-part-menu.png");
    f.choose("Update from Hands");
    f.settle();
    CHECK(f.text("music.part") == "Hands…");
    CHECK_FALSE(f.music->draftKey().empty());
    f.r().key(SDLK_Z, ui::kCtrl);
    f.settle();
    CHECK(f.text("music.part") == "Saved · changed…");
    CHECK(f.music->draftKey().empty());
    f.r().key(SDLK_Y, ui::kCtrl);
    f.settle();
    f.click("music.write");
    f.settle();
    auto revised = reply();
    CHECK(revised["part"]["hash"] != original["part"]["hash"]);
    CHECK(revised["part"]["status"] == "current");
    CHECK(f.text("music.part") == "Saved part…");
    f.exec("item.remove", Value::object({{"item", "it_1"}}));
    f.settle();
    CHECK(f.text("music.part") == "Saved · missing…");
    REQUIRE(f.node("music.write").enabled);
    f.click("music.write");
    f.settle();
    CHECK(reply()["recipe"]["output_hash"] == revised["recipe"]["output_hash"]);
}

TEST_CASE("music editor: undoing a source edit after publishing keeps the pinned part") {
    Studio f;
    if (!f.music) return;
    f.exec("music.write",
           Value::object({{"new_track", true}, {"source", "note(0,60,1)"}, {"name", "Player"}}));
    REQUIRE(f.music->fromPart(*model::Id::parse("it_1")));
    f.settle();
    f.type("note(part(), {transpose=12})");
    f.settle();
    f.click("music.write");
    f.type("note(part(), {transpose=7})");
    f.settle();
    CHECK(f.text("music.part") == "Saved part…");
    f.exec("item.remove", Value::object({{"item", "it_1"}}));
    f.r().key(SDLK_Z, ui::kCtrl);
    f.settle();
    CHECK(f.code().text() == "note(part(), {transpose=12})");
    CHECK(f.text("music.part") == "Saved · missing…");
    CHECK(f.music->draftKey().empty());
    CHECK(f.node("music.write").enabled);
}

TEST_CASE("music editor: a draft and a library program can use both a recording and a MIDI part") {
    Studio f(false, true);
    if (!f.music) return;
    f.exec(
        "music.write",
        Value::object({{"new_track", true}, {"name", "Tin"}, {"source", "emit(sine(110),0,1)"}}));
    f.exec("music.write",
           Value::object({{"new_track", true}, {"name", "Tap"}, {"source", "note(0,43,.2)"}}));
    f.create();
    f.click("music.part");
    f.choose("Tap   ·   it_2");
    f.click("music.material");
    f.choose("Tin   ·   it_1");
    f.type("play(sample(t), part())");
    f.settle();
    gui::test::snapshot(f.r(), "music-part-small.png");
    f.beginSave();
    f.fill("music.save.name", "Thimble");
    CHECK(f.text("music.save.material") == "on");
    CHECK(f.text("music.save.part") == "on");
    gui::test::snapshot(f.r(), "music-part-save.png");
    f.click("music.save.confirm");
    f.frame();
    auto saved = f.exec("music.library.get", Value::object({{"name", "Thimble"}}));
    CHECK(saved["material"] == true);
    CHECK(saved["uses_part"] == true);
    CHECK_FALSE(saved.find("part"));
    f.click("music.write");
    f.settle();
    auto result = f.exec("music.get", Value::object({{"item", "it_3"}}));
    CHECK(result["part"]["item"] == "it_2");
    CHECK(result["recipe"].find("input"));
    CHECK(f.text("music.part") == "Saved part…");
    CHECK(f.text("music.material") == "Saved recording…");
    f.click("music.part");
    f.choose("None");
    f.settle();
    CHECK(f.text("music.part") == "None…");
    CHECK(f.text("music.material") == "Saved recording…");
    f.r().key(SDLK_Z, ui::kCtrl);
    f.settle();
    CHECK(f.text("music.part") == "Saved part…");
}

TEST_CASE("music editor: keep code in a new project without binding a reused MIDI id") {
    Studio f;
    if (!f.music) return;
    auto source =
        Value::object({{"new_track", true}, {"source", "note(0,60,1)"}, {"name", "Piano"}});
    f.exec("music.write", source);
    REQUIRE(f.music->fromPart(*model::Id::parse("it_1")));
    f.settle();
    f.exec("project.new");
    f.exec("music.write", source);
    f.frame();
    CHECK_FALSE(f.node("music.write").enabled);
    f.click("music.draft");
    f.choose("Keep code on a new track");
    f.settle();
    CHECK(f.text("music.part") == "None…");
}
TEST_CASE("music editor: try the program's pedal with the player's expression and notes") {
    Studio f(true);
    if (!f.music) return;
    f.create();
    f.type(R"(-- The hand lets go before the foot.
local reach = control("Reach", 3, 1, 4)
note(0, 48, .5)
note(.5, 64, .5)
note(1, 67, .5)
note(1.5, 72, .5)
note(3, 60, .5)

pedal(0, reach)
cc("expression", {{0, 38}, {2, 94, "slow"}, {3.5, 64, "lin"}}))");
    f.settle();
    REQUIRE(f.node("music.midi.lane").visible);
    CHECK(f.text("music.midi.lane").starts_with("Damper pedal"));
    CHECK(f.text("music.midi.info").starts_with("Code"));
    CHECK_FALSE(f.node("music.midi.code").visible);
    const auto b = f.node("music.phrase").bounds();
    const auto value = [&] {
        return f.node("music.phrase").hintAt({b.x + b.w * .55f, b.bottom() - 15}).name;
    };
    CHECK(value().starts_with("Value 127"));
    CHECK(f.node("music.phrase").hintAt({b.x + 13, b.bottom() - 46}).name.find("Pedal") !=
          std::string::npos);
    f.click("music.write");
    f.settle();
    f.exec("midi.edit", requireValue(json::parse(R"({"item":"it_1","ops":[
        {"op":"cc.set","number":64,"points":[{"beat":1.25,"value":50}]},
        {"op":"cc.set","number":11,"points":[{"beat":1,"value":21}]},
        {"op":"velocity","notes":[0],"velocity":44}]})")));
    f.settle();
    const auto version = f.app->head().version;
    CHECK(f.text("music.midi.info").starts_with("Played"));
    CHECK(value().starts_with("Value 50"));
    auto& code = dynamic_cast<ui::Toggle&>(f.node("music.midi.code"));
    REQUIRE(code.visible);
    CHECK_FALSE(code.on());
    // The same press commits the numeric edit and selects the code pedal.
    f.fill("music.ctrl.1.value", "2.5");
    f.click("music.midi.code");
    f.settle();
    REQUIRE(code.on());
    f.click("music.midi.code");
    f.settle();
    CHECK(f.text("music.midi.info").find("Code changed") != std::string::npos);
    gui::test::snapshot(f.r(), "music-controllers.png");
    f.fill("music.ctrl.1.value", "2.75");
    f.click("music.midi.lane");
    f.choose("Expression   ·   Ch 1");
    f.settle();
    REQUIRE(f.text("music.midi.lane").starts_with("Expression"));
    f.click("music.midi.lane");
    f.choose("Damper pedal   ·   Ch 1");
    f.click("music.midi.code");
    f.settle();
    CHECK(code.on());
    CHECK(value().starts_with("Value 127"));
    CHECK(f.app->head().version == version);
    SUBCASE("a new edit supersedes an earlier choice") {
        f.exec("midi.edit", requireValue(json::parse(R"({"item":"it_1","ops":[
            {"op":"cc.set","number":64,"points":[{"beat":1.5,"value":38}]}]})")));
        f.settle();
        REQUIRE(code.visible);
        CHECK_FALSE(code.on());
        CHECK(value().starts_with("Value 38"));
    }
    SUBCASE("listen both ways, write, then update lane ownership") {
        f.click("music.keep-edits");
        f.settle();
        CHECK_FALSE(code.visible);
        f.click("music.keep-edits");
        f.settle();
        CHECK(code.visible);
        CHECK(code.on());
        f.click("music.midi.lane");
        f.choose("Expression   ·   Ch 1");
        REQUIRE(code.visible);
        CHECK_FALSE(code.on());
        CHECK(f.text("music.midi.info").starts_with("Played"));
        gui::test::snapshot(f.r(), "music-expression.png");
        f.click("music.write");
        f.settle();
        REQUIRE(f.item()["take"].asString() == "tk_2");
        const auto& s = f.app->head();
        const auto& seq = s.midi.find(*s.takes.find(*model::Id::parse("tk_2"))->source)->sequence;
        CHECK(seq.notes.front().velocity == 44);
        const auto present = [&](int cc, int tick, int at) {
            return std::any_of(seq.controls.begin(), seq.controls.end(), [&](const auto& p) {
                return p.number == cc && p.tick == tick && p.value == at;
            });
        };
        CHECK(present(11, 960, 21));
        CHECK_FALSE(present(64, 1200, 50));
        CHECK(present(64, 2640, 0));
        f.click("music.midi.lane");
        f.choose("Damper pedal   ·   Ch 1");
        CHECK_FALSE(code.visible);
        CHECK(f.text("music.midi.info").starts_with("Code"));
    }
}

TEST_CASE("music editor: an erased pedal stays empty until the player chooses the written one") {
    Studio f(false, true);
    if (!f.music) return;
    f.create();
    f.type("note(0,60,.5)\npedal(0,control('Lift',3,1,4))");
    f.click("music.write");
    f.settle();
    f.exec("midi.edit", requireValue(json::parse(R"({"item":"it_1","ops":[
        {"op":"cc.clear","number":64}]})")));
    f.settle();
    REQUIRE(f.node("music.midi.code").visible);
    CHECK(f.text("music.midi.info") == "Cleared by hand");
    CHECK(f.node("music.controls").bounds().h >= 50);
    gui::test::snapshot(f.r(), "music-controllers-small.png");
    f.click("music.midi.code");
    f.settle();
    CHECK(f.text("music.midi.info").starts_with("Code"));
    f.click("music.write");
    f.settle();
    CHECK_FALSE(f.item()["modified"].asBool());
    CHECK_FALSE(f.node("music.midi.code").visible);
    CHECK_FALSE(f.node("music.keep-edits").visible);
    f.type("note(0,60,1)");
    f.settle();
    CHECK_FALSE(f.node("music.midi.lane").visible);
}

TEST_CASE("music editor: take home one voice, play it and give it a new phrase") {
    Studio f(true);
    if (!f.music) return;
    f.create();
    const auto file = f.dir / "copper.instrument";
    std::string suggested;
    f.music->chooseInstrument = [&](std::string name, auto done) {
        suggested = name;
        done(file.string());
    };
    const auto version = f.app->head().version;
    const std::string first =
        "-- rehearsal\nlocal x=knob('Body',.6,.1,1)\n"
        "local v=instrument('Copper',sine(pitch)*decay(x))\nplay(v,1,52,.2)";
    f.type(first);
    f.settle();
    f.fill("music.ctrl.1.value", ".84");
    f.r().focus(&f.code());
    f.settle();
    f.click("music.live");
    f.choose("Save instrument file…");
    f.settle();
    CHECK(suggested == "Copper");
    REQUIRE(std::filesystem::exists(file));
    CHECK(f.text("music.status").starts_with("Saved Copper"));
    CHECK_FALSE(f.music->draftKey().empty());
    CHECK(f.code().text() == first);
    f.click("music.library");
    f.frame();
    gui::test::snapshot(f.r(), "music-exchange.png");
    f.click("music.shelf.instrument");
    f.settle();
    CHECK(suggested.empty());
    REQUIRE(f.r().find("music.confirm"));
    f.click("music.discard");
    f.settle();
    const auto extracted = f.code().text();
    CHECK(extracted.find("local voice = instrument") != std::string::npos);
    CHECK(extracted.find("rehearsal") == std::string::npos);
    CHECK(f.text("music.ctrl.1.value") == "0.84");
    CHECK(f.text("music.preview") == "Try key");
    CHECK(f.text("music.material") == "None…");
    CHECK(f.app->head().version == version);
    REQUIRE(std::filesystem::remove(file));
    f.click("music.preview");
    f.settle();
    CHECK(f.app->auditionStatus().playing);
    f.r().focus(&f.code());
    f.r().key(SDLK_Z, ui::kCtrl);
    f.settle();
    CHECK(f.code().text() == first);
    f.r().key(SDLK_Y, ui::kCtrl);
    f.settle();
    CHECK(f.code().text() == extracted);
    f.type(extracted + "\nplay(voice,0,69,.3)");
    f.settle();
    f.click("music.write");
    f.settle();
    REQUIRE(f.app->head().items.size() == 1);
    CHECK(f.item()["recipe"]["source"] == f.code().text());
}

TEST_CASE("music editor: a sampler shares the selected recording with consent") {
    Studio f(false, true);
    if (!f.music) return;
    const auto file = f.dir / "shell.instrument";
    std::function<void(std::string)> answer;
    f.music->chooseInstrument = [&](std::string, auto done) { answer = std::move(done); };
    f.exec("music.write", Value::object({{"source", "emit(sine(300),0,1)"},
                                         {"length", 2},
                                         {"new_track", true},
                                         {"name", "Tap"}}));
    f.create();
    f.click("music.material");
    f.choose("Tap   ·   it_1");
    f.type("local h=instrument('Shell',sample(t)*oneshot(.2))");
    f.settle();
    f.click("music.live");
    f.choose("Save instrument file…");
    gui::test::snapshot(f.r(), "music-share.png");
    CHECK(f.text("music.share.title").find("1 second") != std::string::npos);
    CHECK_FALSE(answer);
    SUBCASE("decline the recording") {
        f.click("music.share.cancel");
        f.settle();
        CHECK_FALSE(answer);
        CHECK_FALSE(std::filesystem::exists(file));
    }
    SUBCASE("choose a file then close the panel while saving") {
        f.click("music.share.choose");
        REQUIRE(answer);
        answer(file.string());
        REQUIRE_FALSE(f.music->jobId().empty());
        f.panel->close();
        f.settle();
        REQUIRE(std::filesystem::exists(file));
        CHECK(requireValue(readTextFile(file)).find("wav_base64") != std::string::npos);
        CHECK(f.app->head().items.size() == 1);
    }
    SUBCASE("a hidden change to the recording while choosing its name") {
        f.click("music.share.choose");
        REQUIRE(answer);
        f.exec("item.split", Value::object({{"item", "it_1"}, {"at", 1}}));
        answer(file.string());
        f.settle();
        CHECK_FALSE(std::filesystem::exists(file));
    }
}

TEST_CASE("music editor: a sampled voice becomes project material only when written") {
    Studio f;
    if (!f.music) return;
    const auto file = f.dir / "wood.instrument";
    f.exec("music.write", Value::object({{"source", "emit(sine(554),0,.5)"}, {"new_track", true}}));
    f.exec("music.instrument", Value::object({{"source", "instrument('Hook',sample(t))"},
                                              {"target", "file"},
                                              {"path", file.string()},
                                              {"input", "it_1"},
                                              {"seed", 87}}));
    f.exec("project.new");
    f.create();
    f.music->chooseInstrument = [&](std::string, auto done) { done(file.string()); };
    f.click("music.library");
    f.frame();
    f.click("music.shelf.instrument");
    f.settle();
    CHECK(f.app->head().media.empty());
    CHECK(f.text("music.seed") == "87");
    REQUIRE(f.text("music.material") == "Instrument file…");
    const auto text = f.code().text();
    f.click("music.material");
    f.choose("None");
    f.settle();
    CHECK_FALSE(f.node("music.live").enabled);
    f.r().focus(&f.code());
    f.r().key(SDLK_Z, ui::kCtrl);
    f.settle();
    CHECK(f.text("music.material") == "Instrument file…");
    CHECK(f.node("music.live").enabled);
    f.type(text + "\nplay(voice,0,70,1)");
    f.settle();
    SUBCASE("a replacement cannot change a draft's sound silently") {
        REQUIRE(writeFileAtomic(file, "replacement"));
        f.click("music.write");
        f.settle();
        CHECK(f.text("music.status").find("file has changed") != std::string::npos);
        CHECK(f.app->head().items.empty());
    }
    SUBCASE("the item and undo entries are independent of the exchange file") {
        f.click("music.write");
        f.settle();
        REQUIRE(f.app->head().items.size() == 1);
        CHECK(f.app->head().media.size() == 2);
        REQUIRE(std::filesystem::remove(file));
        f.r().focus(&f.code());
        f.r().key(SDLK_Z, ui::kCtrl);
        f.settle();
        CHECK(f.code().text() == text);
        CHECK(f.text("music.material") == "Saved recording…");
        CHECK(f.text("music.preview") == "Try key");
        f.r().key(SDLK_Y, ui::kCtrl);
        f.settle();
        f.click("music.write");
        f.settle();
        CHECK(f.app->head().takes.size() == 2);
    }
}

TEST_CASE("music editor: a late or failed open never replaces work") {
    Studio f;
    if (!f.music) return;
    f.create();
    const auto file = f.dir / "tiny.instrument";
    f.exec("music.instrument", Value::object({{"source", "instrument('Mini',sine(pitch))"},
                                              {"target", "file"},
                                              {"path", file.string()}}));
    f.type("note(0,44,1)");
    f.settle();
    const auto first = f.code().text();
    std::function<void(std::string)> answer;
    f.music->chooseInstrument = [&](std::string, auto done) { answer = std::move(done); };
    f.click("music.library");
    f.frame();
    f.click("music.shelf.instrument");
    REQUIRE(answer);
    SUBCASE("before reading") {
        f.type("note(0,63,1)");
        answer(file.string());
        f.settle();
        CHECK(f.code().text() == "note(0,63,1)");
    }
    SUBCASE("during a check") {
        answer(file.string());
        REQUIRE_FALSE(f.music->jobId().empty());
        f.type("note(0,63,1)");
        f.settle();
        CHECK(f.code().text() == "note(0,63,1)");
        CHECK_FALSE(f.r().popupOpen());
    }
    SUBCASE("after close and reopen") {
        f.panel->close();
        f.create();
        answer(file.string());
        f.settle();
        CHECK(f.code().text() == first);
    }
    SUBCASE("a damaged file") {
        REQUIRE(writeFileAtomic(file, "{}"));
        answer(file.string());
        f.settle();
        CHECK(f.code().text() == first);
        CHECK_FALSE(f.r().popupOpen());
        CHECK(f.node("music.write").enabled);
        CHECK(f.text("music.status").find("instrument") != std::string::npos);
    }
}

TEST_CASE("music editor: a file selector survives a branch move and an item pins across a file") {
    Studio f;
    if (!f.music) return;
    const auto file = f.dir / "shell.Instrument";
    f.music->chooseInstrument = [file](std::string, auto done) { done(file.string()); };
    f.exec(
        "music.write",
        Value::object({{"source", "emit(sine(554),0,.5)"}, {"new_track", true}, {"name", "Tap"}}));
    const std::string before = "emit(sample(t),0,1)";
    f.exec("music.write",
           Value::object({{"source", before}, {"input", "it_1"}, {"new_track", true}}));
    const auto sampler = "instrument('Hook',sample(t))";
    f.exec("music.write", Value::object({{"source", "emit(sine(90),0,1)"}, {"new_track", true}}));
    f.exec(
        "music.instrument",
        Value::object(
            {{"source", sampler}, {"target", "file"}, {"path", file.string()}, {"input", "it_3"}}));
    auto recording =
        f.exec("music.check", Value::object({{"voice_file", file.string()}}))["input"]["hash"];
    bool pinned = false;
    SUBCASE("use on the active take across a branch") { pinned = true; }
    SUBCASE("select the project item again before writing") {}
    if (pinned) {
        REQUIRE(f.music->open("it_2"));
    } else {
        f.create();
        f.click("music.material");
        f.choose("Tap   ·   it_1");
        f.type(before);
    }
    f.settle();
    f.click("music.library");
    f.frame();
    f.click("music.shelf.instrument");
    f.settle();
    if (f.r().find("music.confirm")) {
        f.click("music.discard");
        f.settle();
    }
    if (!pinned) {
        f.click("music.material");
        f.choose("Tap   ·   it_1");
        f.settle();
    }
    f.type(f.code().text() + "\nplay(voice,0,60,1)");
    f.settle();
    if (pinned) {
        f.exec("branch.create", Value::object({{"name", "reply"}}));
        f.frame();
        f.click("music.draft");
        f.choose("Use this code on the active take");
        f.settle();
        CHECK(f.text("music.material") == "Instrument file…");
    }
    f.click("music.write");
    f.settle();
    CHECK(f.text("music.material") == "Saved recording…");
    if (pinned) {
        auto other = f.exec("music.get", Value::object({{"item", "it_2"}}));
        CHECK(other["recipe"]["input"]["hash"] == recording);
    } else {
        f.r().focus(&f.code());
        for (int i = 0; i < 6 && f.code().text() != before; ++i) {
            f.r().key(SDLK_Z, ui::kCtrl);
            f.settle();
        }
        CHECK(f.code().text() == before);
        CHECK(f.text("music.material") == "Saved recording…");
    }
}

TEST_CASE("music editor: a knob being typed during open belongs to the old draft") {
    Studio f;
    if (!f.music) return;
    const auto path = f.dir / "new.instrument";
    const std::string code = "local x=knob('Body',.6,0,1)\nplay(sine(pitch)*x,0,60,1)";
    f.exec("music.write", Value::object({{"source", code}, {"new_track", true}}));
    f.exec("music.instrument",
           Value::object({{"source", "instrument('New',sine(pitch)*knob('Body',.3,0,1))"},
                          {"target", "file"},
                          {"path", path.string()}}));
    std::function<void(std::string)> answer;
    f.music->chooseInstrument = [&](std::string, auto done) { answer = std::move(done); };
    REQUIRE(f.music->open("it_1"));
    f.settle();
    f.click("music.library");
    f.frame();
    f.click("music.shelf.instrument");
    REQUIRE(answer);
    SUBCASE("before the chooser answers") {
        f.fill("music.ctrl.1.value", ".9");
        answer(path.string());
    }
    SUBCASE("while loading the voice") {
        answer(path.string());
        REQUIRE_FALSE(f.music->jobId().empty());
        f.fill("music.ctrl.1.value", ".9");
    }
    f.settle();
    CHECK(f.code().text() == code);
    CHECK(f.text("music.ctrl.1.value") == "0.9");
    CHECK_FALSE(f.music->draftKey().empty());
    f.click("music.library");
    f.frame();
    f.click("music.shelf.instrument");
    answer(path.string());
    f.settle();
    f.click("music.discard");
    f.settle();
    CHECK(f.text("music.ctrl.1.value") == "0.3");
}

TEST_CASE("music editor: locate a moved instrument by exact content without losing the phrase") {
    Studio f;
    if (!f.music) return;
    auto path = f.dir / "Hook.instrument";
    f.exec("music.write", Value::object({{"source", "emit(sine(400),0,.5)"}, {"new_track", true}}));
    f.exec("music.instrument", Value::object({{"source", "instrument('Hook',sample(t))"},
                                              {"input", "it_1"},
                                              {"target", "file"},
                                              {"path", path.string()}}));
    f.music->chooseInstrument = [&](std::string, auto answer) { answer(path.string()); };
    f.create();
    f.click("music.library");
    f.frame();
    f.click("music.shelf.instrument");
    f.settle();
    const auto voice = f.code().text();
    const auto tune = voice + "\nplay(voice,0,70,1)";
    f.type(tune);
    f.settle();
    const auto moved = f.dir / "moved.INSTRUMENT";
    std::filesystem::rename(path, moved);
    f.click("music.write");
    f.settle();
    CHECK(f.text("music.status").find("find that instrument") != std::string::npos);
    f.exec("music.instrument", Value::object({{"source", "instrument('Wrong',sine(200))"},
                                              {"target", "file"},
                                              {"path", path.string()}}));
    auto locate = [&] {
        f.click("music.material");
        f.choose("Locate instrument file…");
        f.settle();
        CHECK(f.code().text() == tune);
    };
    locate();
    CHECK(f.text("music.status").find("has changed") != std::string::npos);
    path = moved;
    locate();
    REQUIRE(f.node("music.live").enabled);
    f.r().focus(&f.code());
    f.r().key(SDLK_Z, ui::kCtrl);
    f.settle();
    CHECK(f.code().text() == voice);
    CHECK(f.text("music.preview") == "Try key");
    f.r().key(SDLK_Y, ui::kCtrl);
    f.settle();
    f.click("music.write");
    f.settle();
    CHECK(f.app->head().items.size() == 2);
}

TEST_CASE("music editor: a test phrase takes one undo step and plays the selected pads") {
    Studio f(true, true);
    if (!f.music) return;
    const auto file = f.dir / "Bells.instrument";
    f.exec("music.instrument",
           Value::object(
               {{"source", "instrument('Bells', sine(by_key({C2=220,F2=330}))*oneshot(.15))"},
                {"target", "file"},
                {"path", file.string()}}));
    f.music->chooseInstrument = [&](std::string, auto answer) { answer(file.string()); };
    f.create();
    f.fill("music.length", "1");
    f.click("music.library");
    f.frame();
    f.click("music.shelf.instrument");
    f.exec("tempo.set", json::parse(R"({"points":[{"beat":0,"bpm":100}]})").value());
    f.settle();
    if (f.r().find("music.confirm")) {
        f.click("music.discard");
        f.settle();
    }
    auto voice = f.code().text();
    gui::test::snapshot(f.r(), "music-voice-test.png");
    f.r().focus(&f.node("music.keys"));
    f.r().key(SDLK_RIGHT, 0);
    f.settle();
    REQUIRE(f.text("music.keys") == "F2");
    auto previous = f.app->head().version;
    f.fill("music.length", ".75");
    f.click("music.add-phrase");
    f.settle();
    INFO(f.diagnostic("music.status"));
    CHECK(f.code().text().find("play(voice, 0, \"F2\"") != std::string::npos);
    CHECK(f.text("music.phrase") == "5");
    CHECK(f.app->auditionStatus().playing);
    CHECK(f.app->head().version == previous);
    f.r().key(SDLK_Z, ui::kCtrl);
    f.settle();
    CHECK(f.code().text() == voice);
    CHECK(f.node("music.add-phrase").visible);
}
// Exercise the same installed script through the editor and dispatcher.
struct VoiceStudio : Studio {
    explicit VoiceStudio(bool small = false) : Studio(true, small, true) {}
    Value addVoice(bool sampler = false) {
        auto a = Value::object({{"target", "track"},
                                {"source",
                                 "local ring=knob('Ring',.25,.05,.8)\n"
                                 "local bell=instrument('Glass',sine(pitch)*decay(ring)*velocity)\n"
                                 "play(bell,2,66,.5)"}});
        if (sampler) {
            auto item = exec("music.write", Value::object({{"source", "emit(sine(440),0,.5)"},
                                                           {"name", "A"},
                                                           {"new_track", true}}));
            a["input"] = item["item"];
            a["source"] = "instrument('Ceramic',sample(t)*decay(.23)*oneshot(.5))";
        }
        return exec("music.instrument", a);
    }
    Value read(const Value& fx) {
        return exec("music.check", Value::object({{"fx", fx}, {"include_source", true}}));
    }
    void openVoice(const Value& fx) {
        REQUIRE(music->fromInstrument(*model::Id::parse(fx.asString())));
        settle();
        INFO(text("music.status"));
        REQUIRE(text("music.write") == "Update voice");
        REQUIRE(node("music.write").enabled);
    }
    void change(std::string_view from, std::string_view to) {
        auto source = code().text();
        auto at = source.find(from);
        REQUIRE(at != std::string::npos);
        source.replace(at, from.size(), to);
        type(source);
        settle();
    }
    void setRing(const Value& fx, double value) {
        exec("fx.param.set",
             Value::object({{"fx", fx}, {"values", Value::object({{"ring", value}})}}));
    }
};

const auto kVoicePlayer = std::filesystem::path(SUPPLE_CLAP_DIR) / "Script Player.clap";

TEST_CASE("music editor: a selected track instrument returns with the player's current sound") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    VoiceStudio f;
    if (!f.music) return;
    auto made = f.addVoice();
    auto fx = made["fx"];
    auto other = f.addVoice()["fx"];
    f.setRing(fx, .42);
    auto before = f.read(fx);
    auto twin = f.read(other);
    auto version = f.app->head().version;
    f.state.selectedTracks = {made["track"].asString()};
    f.actions->invoke("ui.music.instrument");
    REQUIRE(f.panel->isOpen());
    f.settle();
    INFO(f.diagnostic("music.status"));
    REQUIRE(f.text("music.write") == "Update voice");
    REQUIRE(f.code().text() == before["source"].asString());
    CHECK(f.text("music.ctrl.1.value") == "0.42");
    CHECK(f.music->draftKey().empty());
    CHECK_FALSE(f.node("music.mix").visible);
    CHECK_FALSE(f.node("music.target").enabled);
    gui::test::snapshot(f.r(), "music-track-voice.png");
    f.click("music.preview");
    f.settle();
    CHECK(f.app->auditionStatus().playing);
    f.change("sine(pitch)", "triangle(pitch)");
    REQUIRE(f.node("music.write").enabled);
    REQUIRE(f.app->head().version == version);
    f.click("music.write");
    f.settle();
    INFO(f.diagnostic("music.status"));
    auto after = f.read(fx);
    REQUIRE(f.app->head().version == version + 1);
    CHECK(after["fx_hash"] != before["fx_hash"]);
    CHECK(after["source"].asString() == f.code().text());
    CHECK(f.read(other)["fx_hash"] == twin["fx_hash"]);
    CHECK(f.music->draftKey().empty());
    CHECK(f.app->head().items.empty());
    f.click("music.write");  // unchanged
    f.settle();
    CHECK(f.app->head().version == version + 1);
    f.exec("history.undo");
    f.settle();
    CHECK(f.read(fx)["fx_hash"] == before["fx_hash"]);
    CHECK_FALSE(f.node("music.write").enabled);
    CHECK(f.code().text() == after["source"].asString());
    f.exec("history.redo");
    f.settle();
    CHECK(f.node("music.write").enabled);
    f.change("triangle(pitch)", "saw(pitch)");
    f.click("music.write");
    f.settle();
    CHECK(f.app->head().version == version + 2);
    CHECK(f.read(fx)["source"].asString() == f.code().text());
}

// docs/specs/music-rack-editor.md: Make playable's "Add to rack…" lists the
// racks; the chosen one gets the voice as a new Plugin module.
TEST_CASE("music editor: Make playable adds the voice to a chosen rack") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    VoiceStudio f;
    if (!f.music) return;
    f.create();
    f.type("local bell=instrument('Glass',sine(pitch)*decay(.3)*velocity)\nplay(bell,2,66,.5)");
    f.settle();
    const auto source = f.code().text();
    auto rackEntry = [&]() -> std::optional<ui::MenuItem> {
        f.click("music.live");
        f.frame();
        std::optional<ui::MenuItem> found;
        for (const auto& item : ui::menuItems(f.node("music.menu")))
            if (item.label == "Add to rack…") found = item;
        f.r().closePopup();
        f.frame();
        return found;
    };
    auto none = rackEntry();
    REQUIRE(none);
    CHECK_FALSE(none->enabled);  // no rack yet
    f.exec("rack.add", Value::object({{"name", "Bells"}}));
    auto strings = f.exec("rack.add", Value::object({{"name", "Strings"}}))["rack"];
    REQUIRE(rackEntry()->enabled);
    std::vector<model::Id> shown;
    f.music->showModule = [&](model::Id module) -> Status {
        shown.push_back(module);
        return {};
    };
    const auto version = f.app->head().version;
    const auto modules = f.app->head().modules.size();
    f.click("music.live");
    f.choose("Add to rack…");
    {
        const auto racks = ui::menuItems(f.node("music.menu"));
        REQUIRE(racks.size() == 2);
        CHECK(racks[0].label == "Bells");
        CHECK(racks[1].label == "Strings");
    }
    f.choose("Strings");
    f.settle();
    INFO(f.diagnostic("music.status"));
    CHECK(f.text("music.status").starts_with("Added Glass to Strings as a Plugin module."));
    CHECK(f.app->head().version == version + 1);  // one undo step
    CHECK(f.app->head().modules.size() == modules + 1);
    REQUIRE(shown.size() == 1);
    const auto* module = f.app->head().modules.find(shown.front());
    REQUIRE(module);
    CHECK(module->rack.str() == strings.asString());
    CHECK(module->type == model::kPluginModule);
    REQUIRE(module->fx);
    CHECK(engine::isMusicInstrument(f.app->head().fx.find(*module->fx)->plugin));
    // The draft stays a draft: installing a copy never pins it to the module.
    CHECK(f.code().text() == source);
    CHECK(f.text("music.write") != "Update voice");
    f.exec("history.undo");
    f.settle();
    CHECK_FALSE(f.app->head().modules.contains(shown.front()));
}

// A Plugin module's generated voice opens as an FX instrument does: its
// code, the rack as its target, inspection, words and Update voice.
TEST_CASE("music editor: a rack's generated voice opens with its inspection and words") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    VoiceStudio f;
    if (!f.music) return;
    auto rack = f.exec("rack.add", Value::object({{"name", "Bells"}}))["rack"];
    auto made = f.exec("music.instrument", Value::object({{"source", R"(local lip=knob("Lip",.3,0,1)
instrument("Pane",lip*sine(pitch)*decay(.3),{words={mm={Lip=.25}}}))"},
                                                          {"instrument", "Pane"},
                                                          {"target", "rack"},
                                                          {"rack", rack}}));
    CHECK(made["rack"] == rack);
    auto fx = made["fx"];
    const auto module = *model::Id::parse(made["module"].asString());
    REQUIRE(f.app->head().modules.find(module)->fx == model::Id::parse(fx.asString()));
    REQUIRE_FALSE(model::trackOfFx(f.app->head(), *model::Id::parse(fx.asString())));
    auto before = f.read(fx);
    f.openVoice(fx);
    CHECK(f.code().text() == before["source"].asString());
    CHECK(f.text("music.target") == "Bells");
    CHECK_FALSE(f.node("music.target").enabled);
    CHECK(f.text("music.live") == "Make a copy…");
    // Words and inspection read the module's own voice.
    REQUIRE(f.node("music.words").visible);
    CHECK(f.text("music.word").find("Plain key") != std::string::npos);
    f.click("music.word.next");
    f.settle();
    INFO(f.diagnostic("music.status"));
    CHECK(f.text("music.word").find("mm") != std::string::npos);
    f.click("music.inside");
    f.settle();
    REQUIRE(f.node("music.trace").visible);
    f.click("music.inside");
    f.settle();
    CHECK(f.code().visible);
    // Update voice revises the module's plug-in in place.
    const auto version = f.app->head().version;
    f.change("sine(pitch)", "triangle(pitch)");
    REQUIRE(f.node("music.write").enabled);
    f.click("music.write");
    f.settle();
    CHECK(f.text("music.status").starts_with("Voice updated in the rack."));
    CHECK(f.app->head().version == version + 1);
    auto after = f.read(fx);
    CHECK(after["fx_hash"] != before["fx_hash"]);
    CHECK(after["source"].asString() == f.code().text());
    CHECK(f.app->head().modules.find(module)->fx == model::Id::parse(fx.asString()));
    CHECK(f.app->head().items.empty());
    // A removed module's voice can no longer be opened.
    f.exec("module.remove", Value::object({{"module", module.str()}}));
    f.settle();
    CHECK_FALSE(f.music->fromInstrument(*model::Id::parse(fx.asString())));
}

// A new draft's notes can go to a rack's Notes module from the target menu:
// on the channel the module plays or on a new routed track, as music.write
// {rack} does (music-rack-destination.md, music-rack-editor.md §3).
struct RackNotesStudio : Studio {
    std::string synth, rack, notes;
    RackNotesStudio() {
        if (!music) return;
        synth = exec("track.add", Value::object({{"name", "Synth"}}))["track"].asString();
        rack = exec("rack.add", Value::object({{"track", synth}, {"name", "Bells"}}))["rack"]
                   .asString();
        notes = exec("module.add", Value::object({{"rack", rack}, {"type", "notes"}}))["module"]
                    .asString();
    }
    std::vector<std::string> targets() {
        click("music.target");
        frame();
        std::vector<std::string> labels;
        for (const auto& item : ui::menuItems(node("music.menu")))
            if (!item.separator) labels.push_back(item.label);
        r().closePopup();
        frame();
        return labels;
    }
    void target(const char* label) {
        click("music.target");
        choose(label);
    }
};

TEST_CASE("music editor: a new draft writes notes on the channel a rack's Notes module plays") {
    RackNotesStudio f;
    if (!f.music) return;
    f.create();
    f.type("note(0,60,1)\nnote(1,64,1)");
    f.settle();
    const auto labels = f.targets();
    CHECK(std::ranges::count(labels, "Bells rack, on Synth") == 1);
    CHECK(std::ranges::count(labels, "Bells rack, on a new track") == 1);
    f.target("Bells rack, on Synth");
    CHECK(f.text("music.target") == "Bells rack…");
    CHECK(f.node("music.target").hint.name == "Notes for the Bells rack, on Synth");
    CHECK(f.text("music.write") == "Write notes");
    REQUIRE(f.node("music.write").enabled);
    const auto modules = f.app->head().modules.size();
    const auto routes = f.app->head().routes.size();
    const auto tracks = f.app->head().tracks.size();
    f.click("music.write");
    f.settle();
    INFO(f.diagnostic("music.status"));
    CHECK(f.text("music.status") ==
          "Notes written on Synth for the Bells rack. Write again to add another take.");
    REQUIRE(f.app->head().items.size() == 1);
    CHECK(f.item()["track"].asString() == f.synth);
    // The rack, its modules and routes stay as they were.
    CHECK(f.app->head().modules.size() == modules);
    CHECK(f.app->head().routes.size() == routes);
    CHECK(f.app->head().tracks.size() == tracks);
    // The draft now revises the item it wrote, as any other.
    CHECK(f.text("music.target") == "Synth");
    CHECK_FALSE(f.node("music.target").enabled);
    CHECK(f.text("music.write") == "New take");
    f.type("note(0,62,1)");
    f.settle();
    f.click("music.write");
    f.settle();
    CHECK(f.text("music.status").starts_with("New take active."));
    CHECK(f.app->head().items.size() == 1);
    CHECK(f.app->head().modules.size() == modules);
    CHECK(f.app->head().routes.size() == routes);
}

TEST_CASE("music editor: a Notes module that plays no channel gets a new routed track") {
    RackNotesStudio f;
    if (!f.music) return;
    f.exec("module.set", Value::object({{"module", f.notes}, {"source", "none"}}));
    f.create();
    f.type("note(0,60,1)");
    f.settle();
    const auto labels = f.targets();
    CHECK(std::ranges::count(labels, "Bells rack, on Synth") == 0);
    f.target("Bells rack, on a new track");
    CHECK(f.node("music.target").hint.name ==
          "Notes for the Bells rack, on a new track routed to it");
    const auto version = f.app->head().version;
    const auto routes = f.app->head().routes.size();
    const auto tracks = f.app->head().tracks.size();
    f.click("music.write");
    f.settle();
    INFO(f.diagnostic("music.status"));
    CHECK(f.text("music.status").find("a new track routed to the Bells rack.") !=
          std::string::npos);
    CHECK(f.app->head().tracks.size() == tracks + 1);
    CHECK(f.app->head().routes.size() == routes + 1);
    CHECK(f.app->head().items.size() == 1);
    // Track, route and item are one undo step; the module keeps source none.
    CHECK(f.app->head().version == version + 1);
    CHECK(f.app->head().modules.find(*model::Id::parse(f.notes))->sourceOff);
    f.exec("history.undo");
    f.settle();
    CHECK(f.app->head().tracks.size() == tracks);
    CHECK(f.app->head().routes.size() == routes);
    CHECK(f.app->head().items.empty());
}

TEST_CASE("music editor: a rack destination refuses audio, a removed module and a rewiring") {
    RackNotesStudio f;
    if (!f.music) return;
    f.create();
    f.type("emit(sine(440),0,1)");
    f.settle();
    f.target("Bells rack, on Synth");
    // A rack plays notes: an audio score cannot be written there.
    CHECK_FALSE(f.node("music.write").enabled);
    CHECK(f.node("music.write").hint.name.find("A rack plays notes") != std::string::npos);
    f.type("note(0,60,1)");
    f.settle();
    CHECK(f.node("music.write").enabled);

    SUBCASE("a rewiring while writing publishes nothing") {
        f.holdJobs = true;
        f.click("music.write");
        REQUIRE_FALSE(f.music->jobId().empty());
        f.exec("module.set", Value::object({{"module", f.notes}, {"source", "none"}}));
        f.settle();
        INFO(f.diagnostic("music.status"));
        CHECK(f.text("music.status").starts_with("The rack's Notes module was rewired"));
        CHECK(f.app->head().items.empty());
        // The draft keeps its rack and writes again on a new routed track.
        CHECK(f.text("music.target") == "Bells rack…");
        f.click("music.write");
        f.settle();
        CHECK(f.app->head().items.size() == 1);
        CHECK(f.text("music.status").find("routed to the Bells rack") != std::string::npos);
    }
    SUBCASE("a removed module never retargets the draft") {
        f.exec("module.remove", Value::object({{"module", f.notes}}));
        f.frame();
        CHECK(f.text("music.target") == "Rack removed…");
        CHECK(f.node("music.target").enabled);
        CHECK_FALSE(f.node("music.write").enabled);
        CHECK(f.app->head().items.empty());
        f.target("New track");
        CHECK(f.text("music.target") == "New track…");
        CHECK(f.text("music.write") == "Create item");
        CHECK(f.node("music.write").enabled);
    }
}

TEST_CASE("music editor: a revised instrument keeps unsaved score text and a test phrase") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    VoiceStudio f(true);
    if (!f.music) return;
    auto made = f.addVoice();
    auto fx = made["fx"];
    f.openVoice(fx);
    auto original = f.code().text();
    f.click("music.add-phrase");
    f.settle();
    REQUIRE(f.code().text().find("play(voice,") != std::string::npos);
    gui::test::snapshot(f.r(), "music-track-voice-small.png");
    f.change("sine(pitch)", "square(pitch)");
    auto full = f.code().text();
    f.click("music.write");
    f.settle();
    INFO(f.diagnostic("music.status"));
    CHECK(f.code().text() == full);
    CHECK_FALSE(f.music->draftKey().empty());
    auto saved = f.read(fx)["source"].asString();
    CHECK(saved != original);
    CHECK(saved.find("square(pitch)") != std::string::npos);
    CHECK(saved.find("play(") == std::string::npos);
    f.click("music.draft");
    f.choose("Keep code on a new track");
    f.settle();
    CHECK(f.text("music.write") == "Create item");
    CHECK(f.code().text() == full);
    f.click("music.write");
    f.settle();
    CHECK(f.app->head().items.size() == 1);
    CHECK(f.read(fx)["source"].asString() == saved);
}

TEST_CASE("music editor: another client revising a track instrument never takes over the draft") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    VoiceStudio f;
    if (!f.music) return;
    const auto fx = f.addVoice()["fx"];
    f.openVoice(fx);
    f.change("sine(pitch)", "saw(pitch)");
    auto mine = f.code().text();
    SUBCASE("before Update") { f.setRing(fx, .5); }
    SUBCASE("after Update before the panel polls") {
        f.click("music.write");
        REQUIRE_FALSE(f.music->jobId().empty());
        f.exec("job.wait", Value::object({{"job", f.music->jobId()}}));
        f.setRing(fx, .5);
    }
    auto theirs = f.read(fx);
    auto version = f.app->head().version;
    f.settle();
    INFO(f.diagnostic("music.status"));
    CHECK(f.code().text() == mine);
    CHECK_FALSE(f.node("music.write").enabled);
    CHECK(f.text("music.status").find("changed") != std::string::npos);
    f.type(mine + "\n-- still mine");
    f.settle();
    CHECK_FALSE(f.node("music.write").enabled);
    CHECK(f.app->head().version == version);
    f.click("music.draft");
    f.choose("Reload track instrument");
    f.settle();
    REQUIRE(f.r().find("music.confirm"));
    f.click("music.discard");
    f.settle();
    CHECK(f.node("music.write").enabled);
    CHECK(f.code().text() == theirs["source"].asString());
    CHECK(f.music->draftKey().empty());
}

TEST_CASE("music editor: an installed recording stays available for a second revision and a take") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    VoiceStudio f;
    if (!f.music) return;
    auto made = f.addVoice(true);
    auto fx = made["fx"];
    f.exec("item.remove", Value::object({{"item", "it_1"}}));
    auto sample = f.read(fx)["input"]["hash"];
    f.openVoice(fx);
    CHECK(f.text("music.material") == "Track sample…");
    f.change("0.23", "0.33");
    f.click("music.write");
    f.settle();
    INFO(f.diagnostic("music.status"));
    CHECK(f.text("music.material") == "Track sample…");
    CHECK(f.read(fx)["input"]["hash"] == sample);
    f.change("0.33", "0.41");
    f.click("music.write");
    f.settle();
    CHECK(f.read(fx)["source"].asString().find("0.41") != std::string::npos);
    f.click("music.draft");
    f.choose("Keep code on a new track");
    f.settle();
    CHECK(f.text("music.material") == "Track sample…");
    f.type(f.code().text() + "\nplay(voice,0,60,1)");
    f.settle();
    f.click("music.write");
    f.settle();
    INFO(f.diagnostic("music.status"));
    CHECK(f.text("music.material") == "Saved recording…");
    CHECK(f.exec("music.get", Value::object({{"item", "it_2"}}))["recipe"]["input"]["hash"] ==
          sample);
}
TEST_CASE(
    "music editor: installed voice updates take a pending knob and leave later typing alone") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    VoiceStudio f;
    if (!f.music) return;
    auto made = f.addVoice();
    auto fx = made["fx"];
    f.openVoice(fx);
    auto old = f.code().text();
    f.exec("fx.set", Value::object({{"fx", fx}, {"label", "Glass left"}, {"wet", 67}}));
    f.settle();
    f.fill("music.ctrl.1.value", ".53");
    f.click("music.write");
    REQUIRE_FALSE(f.music->jobId().empty());
    f.type("-- keep this line\n" + old);
    f.settle();
    INFO(f.diagnostic("music.status"));
    auto adjusted = f.read(fx);
    CHECK(adjusted["source"].asString().find("0.53") != std::string::npos);
    CHECK(f.code().text().starts_with("-- keep this line"));
    CHECK_FALSE(f.music->draftKey().empty());
    CHECK(f.node("music.write").enabled);
    auto current = f.app->head().fx.find(*model::Id::parse(fx.asString()));
    REQUIRE(current);
    CHECK(current->label == "Glass left");
    CHECK(current->wet == 67);
    f.click("music.write");
    f.settle();
    CHECK_FALSE(f.music->draftKey().empty());
    CHECK(f.read(fx)["source"] == adjusted["source"]);
}

TEST_CASE("music editor: installed voice guards a changed recording in the local history") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    VoiceStudio f;
    if (!f.music) return;
    auto fx = f.addVoice(true)["fx"];
    auto material = f.read(fx)["input"]["hash"];
    auto b = f.exec(
        "music.write",
        Value::object({{"name", "Bell"}, {"new_track", true}, {"source", "emit(sine(713),0,.5)"}}));
    auto bell = f.exec("music.get", Value::object({{"item", b["item"]}}))["recipe"]["output_hash"];
    REQUIRE(bell != material);
    f.openVoice(fx);
    f.click("music.material");
    f.choose("Bell   ·   it_2");
    f.settle();
    f.click("music.write");
    f.settle();
    REQUIRE(f.read(fx)["input"]["hash"] == bell);
    CHECK(f.text("music.material") == "Track sample…");
    f.r().focus(&f.code());
    f.r().key(SDLK_Z, ui::kCtrl);
    f.settle();
    REQUIRE(f.text("music.material") == "Track sample…");
    REQUIRE(f.node("music.write").enabled);
    CHECK(f.read(fx)["input"]["hash"] == bell);
    f.click("music.write");
    f.settle();
    CHECK(f.read(fx)["input"]["hash"] == material);
    f.r().focus(&f.code());
    f.r().key(SDLK_Z, ui::kCtrl | ui::kShift);
    f.settle();
    CHECK(f.text("music.material") == "Track sample…");
    REQUIRE(f.node("music.write").enabled);
    f.click("music.write");
    f.settle();
    CHECK(f.read(fx)["input"]["hash"] == bell);
}

TEST_CASE("music editor: installed track and a portable instrument have separate destinations") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    VoiceStudio f;
    if (!f.music) return;
    auto fx = f.addVoice()["fx"];
    f.openVoice(fx);
    auto before = f.read(fx);
    const auto file = f.dir / "coral.instrument";
    f.exec("music.instrument",
           Value::object({{"source", "instrument('Coral',saw(pitch)*decay(.32))"},
                          {"target", "file"},
                          {"path", file.string()}}));
    f.music->chooseInstrument = [&](std::string, auto answer) { answer(file.string()); };
    f.click("music.library");
    f.frame();
    f.click("music.shelf.instrument");
    f.settle();
    CHECK(f.code().text().find("Coral") != std::string::npos);
    CHECK(f.node("music.target").enabled);
    f.click("music.add-phrase");
    f.settle();
    CHECK(f.text("music.write") == "Create item");
    f.click("music.write");
    f.settle();
    CHECK(f.app->head().items.size() == 1);
    CHECK(f.read(fx)["fx_hash"] == before["fx_hash"]);
}

TEST_CASE("music editor: installed voice opens only on the intended draft and branch") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    VoiceStudio f;
    if (!f.music) return;
    auto fx = f.addVoice()["fx"];
    auto id = *model::Id::parse(fx.asString());
    f.create();
    SUBCASE("typing after the request") {
        REQUIRE(f.music->fromInstrument(id));
        f.type("note(0,60,.5)");
        f.settle();
        CHECK(f.code().text() == "note(0,60,.5)");
        CHECK(f.text("music.write") == "Create item");
    }
    SUBCASE("pending field on a dirty draft") {
        f.fill("music.ctrl.1.value", ".7");
        REQUIRE(f.music->fromInstrument(id));
        f.settle();
        REQUIRE(f.r().find("music.confirm"));
        f.click("music.discard");
        f.settle();
        CHECK(f.text("music.write") == "Update voice");
        CHECK(f.text("music.ctrl.1.value") == "0.25");
    }
    SUBCASE("branch switch after opening") {
        f.openVoice(fx);
        f.change("sine(pitch)", "saw(pitch)");
        auto mine = f.code().text();
        f.exec("branch.create", Value::object({{"name", "twin"}}));
        f.settle();
        CHECK_FALSE(f.node("music.write").enabled);
        f.click("music.draft");
        f.choose("Keep code on a new track");
        f.settle();
        CHECK(f.node("music.target").enabled);
        CHECK(f.code().text() == mine);
        CHECK(f.read(fx)["source"].asString() != mine);
    }
}

TEST_CASE("music editor: installed player needs a choice after an ambiguous rename") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    VoiceStudio f;
    if (!f.music) return;
    const auto fx = f.addVoice()["fx"];
    f.openVoice(fx);
    auto original = f.read(fx);
    const auto first = "local bass=instrument('Bass',saw(pitch)*decay(.2))\n";
    const auto before = f.code().text();
    SUBCASE("the original name is present until it changes") {
        f.type(first + before);
        f.settle();
        CHECK(f.text("music.voice").starts_with("Glass "));
        f.change("Glass", "Crystal");
    }
    SUBCASE("one instrument was missing briefly while typing") {
        f.type(first);
        f.settle();
        CHECK(f.text("music.voice").starts_with("Bass "));
        auto next = first + before;
        next.replace(next.find("Glass"), 5, "Crystal");
        f.type(next);
        f.settle();
    }
    INFO(f.diagnostic("music.status"));
    CHECK(f.text("music.voice") == "Choose instrument…");
    CHECK_FALSE(f.node("music.write").enabled);
    CHECK(f.read(fx)["fx_hash"] == original["fx_hash"]);
    f.click("music.voice");
    f.choose("Crystal");
    REQUIRE(f.node("music.write").enabled);
    f.click("music.write");
    f.settle();
    CHECK(f.read(fx)["instruments"].at(0) == "Crystal");
    CHECK(f.text("music.voice").starts_with("Crystal "));
}

TEST_CASE("music editor: installed sample can become a take after its first player changes") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    VoiceStudio f;
    if (!f.music) return;
    const auto fx = f.addVoice(true)["fx"];
    auto hash = f.read(fx)["input"]["hash"];
    f.exec("item.remove", Value::object({{"item", "it_1"}}));
    f.openVoice(fx);
    f.change("0.23", "0.37");
    SUBCASE("the player changes the level before copying") {
        f.exec("fx.param.set",
               Value::object({{"fx", fx}, {"values", Value::object({{"output_gain", .31}})}}));
        f.settle();
        CHECK_FALSE(f.node("music.write").enabled);
    }
    SUBCASE("the player undoes a revision") {
        f.click("music.write");
        f.settle();
        f.exec("history.undo", Value::object());
        f.settle();
        CHECK_FALSE(f.node("music.write").enabled);
    }
    SUBCASE("the player keeps the code on another branch") {
        f.exec("branch.create", Value::object({{"name", "second"}}));
        f.settle();
    }
    SUBCASE("only the copy changes") {}
    f.click("music.draft");
    f.choose("Keep code on a new track");
    f.settle();
    INFO(f.diagnostic("music.status"));
    REQUIRE(f.text("music.material") == "Track sample…");
    REQUIRE(f.text("music.voice").starts_with("Ceramic "));
    f.type(f.code().text() + "\nplay(voice,0,60,1)");
    f.settle();
    f.exec("fx.remove", Value::object({{"fx", fx}}));
    f.settle();
    REQUIRE(f.node("music.write").enabled);
    f.click("music.write");
    f.settle();
    CHECK(f.text("music.material") == "Saved recording…");
    auto recipe = f.exec("music.get", Value::object({{"item", "it_2"}}))["recipe"];
    CHECK(recipe["input"]["hash"] == hash);
    CHECK(recipe["source"].asString().find("0.37") != std::string::npos);
}

TEST_CASE("music editor: installed sampler keeps its recording when a plain voice is chosen") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    VoiceStudio f;
    if (!f.music) return;
    const auto fx = f.addVoice(true)["fx"];
    auto original = f.read(fx);
    f.openVoice(fx);
    const auto before = f.code().text();
    const std::string synth = "instrument('Plain',sine(pitch)*decay(.2))";
    bool both = false;
    SUBCASE("Only the new voice uses no recording") { both = true; }
    SUBCASE("Undoing a source change needs the old sample") {}
    f.type(both ? before + "\n" + synth : synth);
    f.settle();
    if (both) {
        f.click("music.voice");
        f.choose("Plain");
    }
    REQUIRE(f.node("music.write").enabled);
    f.click("music.write");
    f.settle();
    auto plain = f.read(fx);
    REQUIRE(plain["instruments"].at(0) == "Plain");
    CHECK_FALSE(plain.find("input"));
    if (both) {
        REQUIRE(f.node("music.voice").enabled);
        f.click("music.voice");
        f.choose("Ceramic");
    } else {
        f.r().focus(&f.code());
        f.r().key(SDLK_Z, ui::kCtrl);
        f.settle();
        CHECK(f.code().text() == before);
    }
    INFO(f.diagnostic("music.status"));
    CHECK(f.text("music.material") == "Track sample…");
    REQUIRE(f.node("music.write").enabled);
    f.click("music.write");
    f.settle();
    CHECK(f.read(fx)["input"]["hash"] == original["input"]["hash"]);
}

TEST_CASE("music editor: installed voice recovers when the current settings match again") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    VoiceStudio f;
    if (!f.music) return;
    const auto fx = f.addVoice()["fx"];
    f.openVoice(fx);
    f.change("sine(pitch)", "triangle(pitch)");
    auto edited = f.code().text();
    SUBCASE("freezing and unfreezing can make the default patch explicit") {
        auto track = model::trackOfFx(f.app->head(), *model::Id::parse(fx.asString()));
        REQUIRE(track);
        f.exec("music.write", Value::object({{"track", track->str()}, {"source", "note(0,60,1)"}}));
        f.exec("track.freeze", Value::object({{"track", track->str()}}));
        f.settle();
        f.exec("track.unfreeze", Value::object({{"track", track->str()}}));
    }
    SUBCASE("materialising a default is harmless") { f.setRing(fx, .25); }
    SUBCASE("a refused update recovers when the player undoes a simultaneous knob change") {
        f.click("music.write");
        REQUIRE_FALSE(f.music->jobId().empty());
        f.setRing(fx, .53);
        f.settle();
        CHECK_FALSE(f.node("music.write").enabled);
        f.exec("history.undo", Value::object());
    }
    f.settle();
    INFO(f.diagnostic("music.status"));
    CHECK(f.code().text() == edited);
    REQUIRE(f.node("music.write").enabled);
    f.click("music.write");
    f.settle();
    CHECK(f.read(fx)["source"].asString().find("triangle(pitch)") != std::string::npos);
}

TEST_CASE("music editor: hear what excited a resonator and read the strike at note-on") {
    Studio f(true);
    if (!f.music) return;
    f.create();
    f.type(R"(local bow = saw(pitch) * decay(.03)
local tap = velocity * decay(.006)
instrument("Wire", resonate(bow, pitch, 1.8, tap)))");
    f.settle();
    const auto version = f.app->head().version;
    f.click("music.inside");
    f.settle();
    f.r().key(SDLK_END, 0);
    f.frame();
    const auto row = f.text("music.trace.rows");
    INFO(row);
    REQUIRE(row.starts_with("Resonator"));
    CHECK(row.find("Ring 1.8 s") != std::string::npos);
    CHECK(row.find("Strike 1") != std::string::npos);
    gui::test::snapshot(f.r(), "music-inside-wire.png");
    f.r().key(SDLK_SPACE, 0);
    f.settle();
    const auto ring = f.app->auditionStatus().path;
    REQUIRE_FALSE(ring.empty());
    f.r().key(SDLK_B, 0);
    f.settle();
    auto drive = f.app->auditionStatus().path;
    CHECK_FALSE(drive.empty());
    CHECK(ring != drive);
    CHECK(f.app->head().version == version);
    CHECK(f.app->head().items.empty());
}

TEST_CASE("music editor: the note and its knob explain a limited turn") {
    Studio f(true);
    if (!f.music) return;
    f.create();
    f.type(R"(local open=knob("Open",.6,0,1)
local cutoff=knob("Cutoff",12000,50,20000)
local v=instrument("Horn",lowpass(sine(pitch)*open,cutoff))
play(v,0,"C3",1)
play(v,2,"C5",1.5,{turn={Open=.5,Cutoff=1200}}))");
    f.frame();
    f.settle();
    const auto b = f.node("music.phrase").bounds();
    const ui::Point p{b.x + b.w * .6f, b.y + 28};
    const auto caption = f.node("music.phrase").hintAt(p).name;
    CHECK(caption.find("Open +0.5 (at limit)") != std::string::npos);
    CHECK(caption.find("Cutoff +1200") != std::string::npos);
    f.r().pointer({.type = ui::PointerEvent::Type::Down, .pos = p, .button = 3});
    f.r().pointer({.type = ui::PointerEvent::Type::Up, .pos = p, .button = 3});
    f.settle();
    f.r().key(SDLK_HOME);
    for (int i = 0; i < 6 && !f.text("music.trace.rows").starts_with("Open"); ++i)
        f.r().key(SDLK_DOWN);
    const auto label = f.text("music.trace.rows");
    CHECK(label.find("0.6 + 0.5") != std::string::npos);
    CHECK(label.find("At limit") != std::string::npos);
    f.r().key(SDLK_DOWN);
    CHECK(f.text("music.trace.rows").find("12000 + 1200") != std::string::npos);
    gui::test::snapshot(f.r(), "music-inside-turn.png");
}

TEST_CASE(
    "music editor: a player can keep a setting while its default moves through it and reset it "
    "explicitly") {
    Studio f;
    if (!f.music) return;
    auto source = [](const std::string& start) {
        return "local v=knob('Air'," + start + ",0,1)\nemit(sine(440)*v,0,1)";
    };
    f.exec("music.write", Value::object({{"new_track", true},
                                         {"source", source(".4")},
                                         {"controls", Value::object({{"Air", .8}})}}));
    REQUIRE(f.music->open("it_1"));
    f.settle();
    CHECK(f.text("music.ctrl.1.value") == "0.8");
    f.type(source(".8"));
    f.settle();
    f.click("music.write");
    f.settle();
    auto score = f.exec("music.get", Value::object({{"item", "it_1"}}));
    REQUIRE(score["recipe"]["controls"].at(0).find("retained"));
    f.panel->close();
    REQUIRE(f.music->open("it_1"));
    f.settle();
    auto& slider = f.node("music.ctrl.1");
    REQUIRE(slider.hint.name.find("Kept") != std::string::npos);
    bool reset = false;
    SUBCASE("keep the adjustment") {}
    SUBCASE("double-click while the value coincides with the new default") {
        using Type = ui::PointerEvent::Type;
        const auto b = slider.bounds();
        const ui::Point p{b.x + b.w * .5f, b.y + b.h * .5f};
        f.r().pointer({.type = Type::Down, .pos = p, .button = 1, .clicks = 2});
        f.r().pointer({.type = Type::Up, .pos = p, .button = 1, .clicks = 2});
        f.settle();
        CHECK(f.node("music.ctrl.1").hint.name.find("Kept") == std::string::npos);
        reset = true;
    }
    f.type(source(".6"));
    f.settle();
    CHECK(f.text("music.ctrl.1.value") == (reset ? "0.6" : "0.8"));
}

struct Song : Studio {
    using Studio::Studio;
    void tines() {
        const std::string source = "local tone = control('Tone',.4,0,1)\n-- @example\n";
        for (int i = 0; i < 4; ++i) {
            Value args = Value::object(
                {{"name", std::string("Tines · ") + std::to_string(i + 1)},
                 {"source", (i == 3 ? "-- An unrelated score\n" + source : source) + "note(0," +
                                std::to_string(60 + i) + ",.5,{velocity=math.floor(tone*100)})"},
                 {"length", 6},
                 {"position", 4 * i}});
            if (i == 0)
                args["new_track"] = true;
            else
                args["track"] = "tr_1";
            if (i == 2) args["controls"] = Value::object({{"Tone", .25}});
            exec("music.write", args);
        }
    }
    void kick() {
        exec("music.write", Value::object({{"new_track", true},
                                           {"name", "Foot"},
                                           {"source", "note(0,60,.25) note(1,62,.5)"}}));
        exec("music.write", Value::object({{"new_track", true},
                                           {"name", "Kick"},
                                           {"part", "it_1"},
                                           {"source", "play(sine(pitch)*decay(.1),part())"}}));
        for (const auto& track : {"tr_1", "tr_2"}) {
            auto lane =
                requireValue(json::parse(R"({"param":"volume","points":[{"beat":0,"value":-3}]})"));
            lane["track"] = track;
            exec("music.automate",
                 Value::object(
                     {{"env", exec("env.add", lane)["env"]},
                      {"part", "it_1"},
                      {"source", "for _, n in ipairs(part()) do curve(n.beat,(n.key-72)*.5) end"},
                      {"name", "Room for the kick"}}));
        }
        exec("midi.edit",
             requireValue(json::parse(
                 R"({"item":"it_1","ops":[{"op":"move","notes":[0],"semitones":-2}]})")));
    }
    ui::List& scores() { return dynamic_cast<ui::List&>(node("music.scores.list")); }
    void showTone() {
        REQUIRE(r().click("music.ctrl.1", 3));
        choose("Set in other scores…");
        settle();
    }
    void showKick() {
        state.selectedItems = {"it_1"};
        actions->invoke("ui.music.update");
        settle();
    }
    Value facts() { return exec("music.list")["scores"]; }
    double tone(int i) { return facts().at(i).find("controls")->find("Tone")->asDouble(); }
    std::string partState(int i) { return facts().at(i).find("part")->find("status")->asString(); }
};

TEST_CASE("music scores: find the right overlapping score and keep an unwritten draft") {
    Song f;
    if (!f.music) return;
    f.tines();
    auto start = f.app->head().version;
    f.state.selectedTracks = {"tr_1"};
    f.actions->invoke("ui.music.at_playhead");
    f.settle();
    REQUIRE(f.scores().count() == 2);
    CHECK(f.text("music.scores.detail").find("Tines · 3") != std::string::npos);
    f.r().key(SDLK_DOWN);
    CHECK(f.text("music.scores.detail").find("Tines · 2") != std::string::npos);
    f.r().key(SDLK_UP);
    f.r().key(SDLK_RETURN);
    f.settle();
    CHECK(f.text("music.title") == "Tines · 3");
    f.type("note(0,79,.1)");
    f.settle();
    const auto key = f.music->draftKey();
    f.click("music.scores");
    f.settle();
    REQUIRE(f.scores().count() == 4);
    f.fill("music.scores.search", "tines · 4");
    f.frame();
    CHECK(f.scores().count() == 1);
    f.click("music.scores.edit");
    f.frame();
    f.click("music.keep");
    f.settle();
    CHECK(f.code().text() == "note(0,79,.1)");
    CHECK(f.music->draftKey() == key);
    CHECK(f.app->head().version == start);
}

TEST_CASE("music scores: tone goes to the related sections only, with one guarded undo") {
    Song f;
    if (!f.music) return;
    f.tines();
    const auto before = f.facts();
    REQUIRE(f.music->open("it_1"));
    f.settle();
    const auto start = f.app->head().version;
    f.showTone();
    REQUIRE(f.scores().count() == 4);
    f.fill("music.scores.amount", "0.76");
    f.settle();
    INFO(f.diagnostic("music.scores.notice"));
    INFO(f.diagnostic("music.scores.detail"));
    CHECK(f.app->head().version == start);
    REQUIRE(f.text("music.scores.write") == "Update 2 scores");
    REQUIRE(f.node("music.scores.write").enabled);
    gui::test::snapshot(f.r(), "music-scores-ready.png");
    f.click("music.scores.write");
    CHECK_FALSE(f.music->draftKey().empty());
    f.settle();
    INFO(f.diagnostic("music.scores.notice"));
    CHECK(f.tone(0) == .76);
    CHECK(f.tone(1) == .76);
    CHECK(f.facts().at(2) == before.at(2));
    CHECK(f.facts().at(3) == before.at(3));
    CHECK(f.music->draftKey().empty());
    REQUIRE(f.node("music.scores.undo").enabled);
    gui::test::snapshot(f.r(), "music-scores-applied.png");
    SUBCASE("fine tune the same group without swallowing a player's exception") {
        f.click("music.scores.back");
        f.settle();
        f.showTone();
        f.fill("music.scores.amount", "0.7");
        f.r().key(SDLK_RETURN);
        f.r().key(SDLK_RETURN);
        f.settle();
        REQUIRE(f.text("music.scores.write") == "Update 2 scores");
        f.click("music.scores.write");
        f.settle();
        CHECK(f.tone(0) == .7);
        CHECK(f.tone(1) == .7);
        CHECK(f.facts().at(2) == before.at(2));
        CHECK(f.facts().at(3) == before.at(3));
    }
    SUBCASE("project undo while the sheet is open follows the original take") {
        f.exec("history.undo");
        f.settle();
        CHECK(f.facts() == before);
        CHECK(f.text("music.scores.notice").find("undone") != std::string::npos);
        bool restored = false;
        SUBCASE("another client restores the group") {
            f.exec("history.redo");
            f.settle();
            CHECK(f.text("music.scores.notice").find("restored") != std::string::npos);
            restored = true;
        }
        SUBCASE("follow repeated project history changes while the sheet stays open") {
            for (int i = 0; i < 2; ++i) {
                f.exec("history.redo");
                f.settle();
                CHECK(f.node("music.scores.undo").enabled);
                f.exec("history.undo");
                f.settle();
                CHECK(f.facts() == before);
                CHECK(f.text("music.scores.notice").find("undone") != std::string::npos);
            }
        }
        SUBCASE("leave it undone") {}
        f.click("music.scores.back");
        f.settle();
        CHECK(f.text("music.ctrl.1.value") == (restored ? "0.76" : "0.4"));
        CHECK(f.node("music.write").enabled);
    }
    SUBCASE("clean draft follows the new take") {
        f.click("music.scores.back");
        f.settle();
        CHECK(f.text("music.ctrl.1.value") == "0.76");
        CHECK(f.node("music.write").enabled);
    }
    SUBCASE("undo the revision and reload the clean take") {
        f.click("music.scores.undo");
        f.settle();
        CHECK(f.facts() == before);
        f.click("music.scores.back");
        f.settle();
        CHECK(f.text("music.ctrl.1.value") == "0.4");
        CHECK(f.node("music.write").enabled);
    }
    SUBCASE("an intervening edit disables only this undo") {
        f.exec("track.set", Value::object({{"track", "tr_1"}, {"name", "Someone else's edit"}}));
        f.click("music.scores.undo");
        f.frame();
        CHECK_FALSE(f.node("music.scores.undo").enabled);
        CHECK(f.facts().at(0).find("track_name")->asString() == "Someone else's edit");
        CHECK(f.tone(0) == .76);
    }
}

TEST_CASE("music scores: a stale or hand-edited drawing cannot slip into a group update") {
    Song f(false, true);
    if (!f.music) return;
    f.kick();
    bool blocked = false;
    SUBCASE("both drawings and audio") {}
    SUBCASE("untick a drawing that the player changed") {
        auto points = Value::array();
        points.push_back(Value::object({{"beat", 0}, {"value", -8}}));
        f.exec("autoitem.set", Value::object({{"item", "ai_1"}, {"points", points}}));
        blocked = true;
    }
    const auto before = f.facts();
    f.showKick();
    REQUIRE(f.scores().count() == 3);
    REQUIRE(f.text("music.scores.write") == "Update 3 scores");
    INFO(f.diagnostic("music.scores.notice"));
    if (blocked) {
        REQUIRE_FALSE(f.node("music.scores.write").enabled);
        f.r().key(SDLK_DOWN);
        f.frame();
        gui::test::snapshot(f.r(), "music-scores-blocked.png");
        f.r().key(SDLK_RETURN);
        f.settle();
        CHECK(f.text("music.scores.write") == "Update 2 scores");
    }
    REQUIRE(f.node("music.scores.write").enabled);
    f.click("music.scores.write");
    f.settle();
    CHECK(f.facts().at(0) == before.at(0));
    CHECK(f.partState(1) == "current");
    CHECK(f.partState(2) == (blocked ? "changed" : "current"));
    CHECK(f.partState(3) == "current");
    f.click("music.scores.undo");
    f.settle();
    CHECK(f.facts() == before);
    CHECK(f.partState(1) == "changed");
}

TEST_CASE("music scores: from the roll one update brings two ducks and a kick to the edited foot") {
    Song f;
    if (!f.music) return;
    f.kick();
    gui::MidiEditor roll(*f.root, *f.actions, *f.dispatcher, *f.app, f.state);
    auto frame = std::make_unique<ui::Node>("window");
    frame->layout.dir = ui::Layout::Dir::Column;
    frame->emplace<ui::Node>("arrange").layout.height = ui::SizeRule::fraction();
    frame->add(roll.build());
    f.root->setContent(std::move(frame));
    f.state.selectedItems = {"it_2"};  // the wrong item is selected outside the roll
    REQUIRE(roll.open("it_1"));
    f.root->frame(false);
    auto* button = f.root->find("midi.scores");
    REQUIRE(button);
    CHECK(button->valueText() == "3 scores…");
    CHECK(button->hint.name.starts_with("3 scores use"));
    gui::test::snapshot(*f.root, "music-scores-roll.png");
    REQUIRE(f.root->click("midi.scores"));
    f.settle();
    CHECK(f.text("music.scores.write") == "Update 3 scores");
    f.click("music.scores.write");
    f.settle();
    roll.sync(Song::Clock::now());
    CHECK(button->hint.name.starts_with("Show"));
    f.click("music.scores.undo");
    f.settle();
    roll.sync(Song::Clock::now());
    CHECK(button->hint.name.starts_with("3 scores use"));
}

TEST_CASE("music scores: edit at playhead goes to the written line through a trim, rate and loop") {
    Song f;
    if (!f.music) return;
    bool midi = false;
    SUBCASE("audio") {}
    SUBCASE("piano roll") { midi = true; }
    f.exec("music.write",
           Value::object({{"name", "Three strikes"},
                          {"new_track", true},
                          {"position", 4},
                          {"length", 4},
                          {"source", midi ? "note(0,60,.5)\nnote(1,65,.5)\nnote(2,69,.5)"
                                          : "local "
                                            "v=instrument('Rod',sine(pitch)*decay(.1))\nplay(v,0,"
                                            "60,.5)\nplay(v,1,65,.5)\nplay(v,2,69,.5)"}}));
    f.exec("take.set", Value::object({{"take", "tk_1"},
                                      {"start_offset", midi ? 1. : .5},
                                      {"playrate", 2.},
                                      {"preserve_pitch", false}}));
    f.exec("item.set", Value::object({{"item", "it_1"}, {"length", 8}, {"loop", true}}));
    f.music->playhead = [] { return 6.60; };  // source beat 2.2 on the second pass
    f.actions->invoke("ui.music.at_playhead");
    f.settle();
    REQUIRE(f.scores().count() == 1);
    f.click("music.scores.edit");
    f.settle();
    INFO(f.diagnostic("music.status"));
    CHECK(f.code().caretLineColumn().first == (midi ? 3 : 4));
    CHECK(f.app->auditionStatus().path.empty());
    gui::test::snapshot(f.r(), midi ? "music-scores-seek-midi.png" : "music-scores-seek-audio.png");
}

TEST_CASE(
    "music scores: leave an unwritten score alone through a revision, cancellation or refusal") {
    Song f;
    if (!f.music) return;
    f.tines();
    REQUIRE(f.music->open("it_1"));
    f.settle();
    const std::string draft = "-- Remember this pickup\n" + f.code().text();
    f.type(draft);
    f.settle();
    auto key = f.music->draftKey();
    REQUIRE_FALSE(key.empty());
    const auto first = f.facts().at(0);
    f.showTone();
    f.fill("music.scores.amount", "0.67");
    f.settle();
    CHECK(f.text("music.scores.write") == "Update 1 score");
    f.r().focus(&f.scores());
    f.r().key(SDLK_RETURN);
    f.settle();
    CHECK(f.text("music.scores.write") == "Update 1 score");
    SUBCASE("write and undo") {
        f.click("music.scores.write");
        f.settle();
        REQUIRE(f.tone(1) == .67);
        f.click("music.scores.undo");
        f.settle();
        CHECK(f.tone(1) == .4);
    }
    SUBCASE("cancel before publication") {
        f.holdJobs = true;
        f.click("music.scores.write");
        f.r().frame(false);
        f.click("music.scores.cancel");
        f.settle();
        CHECK(f.tone(1) == .4);
        CHECK(f.text("music.scores.notice").find("cancelled") != std::string::npos);
    }
    SUBCASE("another editor changes the target and refresh gives a new check") {
        f.exec("music.write",
               Value::object({{"item", "it_2"}, {"controls", Value::object({{"Tone", .9}})}}));
        f.click("music.scores.write");
        f.frame();
        CHECK_FALSE(f.node("music.scores.write").enabled);
        f.click("music.scores.refresh");
        f.settle();
        CHECK(f.text("music.scores.write") == "Update 0 scores");
        CHECK(f.tone(1) == .9);
    }
    f.click("music.scores.back");
    f.settle();
    CHECK(f.code().text() == draft);
    CHECK(f.music->draftKey() == key);
    CHECK(f.facts().at(0) == first);
}

TEST_CASE("music scores: a late result must not undo the next edit, even before the first poll") {
    Song f;
    if (!f.music) return;
    f.kick();
    f.showKick();
    f.click("music.scores.write");
    REQUIRE_FALSE(f.music->jobId().empty());
    f.exec("job.wait", Value::object({{"job", f.music->jobId()}}));
    f.exec("track.set", Value::object({{"track", "tr_2"}, {"name", "New label"}}));
    f.settle();
    CHECK(f.partState(1) == "current");
    CHECK_FALSE(f.node("music.scores.undo").enabled);
    CHECK_FALSE(f.r().click("music.scores.undo"));
    f.settle();
    CHECK(*f.facts().at(1).find("track_name") == "New label");
}

TEST_CASE("music scores: a background update follows its closed panel, a check does not") {
    Song f;
    if (!f.music) return;
    f.tines();
    REQUIRE(f.music->open("it_1"));
    f.settle();
    f.showTone();
    f.fill("music.scores.amount", ".67");
    bool write = false, reopen = false;
    SUBCASE("hide during check") {}
    SUBCASE("finish publishing hidden") { write = true; }
    SUBCASE("reopen while writing") {
        write = true;
        reopen = true;
    }
    if (write) {
        f.settle();
        f.holdJobs = true;
        f.click("music.scores.write");
        REQUIRE_FALSE(f.music->draftKey().empty());
    }
    REQUIRE_FALSE(f.music->jobId().empty());
    f.panel->close();
    CHECK(f.music->jobId().empty() == !write);
    if (reopen) {
        f.actions->invoke("ui.music.scores");
        REQUIRE(f.panel->isOpen());
        CHECK(f.scores().count() == 4);
        CHECK(f.text("music.scores.amount") == "0.67");
    }
    f.settle();
    CHECK(f.tone(0) == (write ? .67 : .4));
    CHECK(f.tone(1) == (write ? .67 : .4));
    CHECK(f.music->draftKey().empty());
    if (reopen) {
        REQUIRE(f.node("music.scores.undo").enabled);
        f.click("music.scores.back");
        f.settle();
        CHECK(f.text("music.ctrl.1.value") == "0.67");
    }
}

TEST_CASE("music scores: a new project or branch with the same ids needs a new choice") {
    Song f;
    if (!f.music) return;
    f.kick();
    f.showKick();
    SUBCASE("branch") { f.exec("branch.create", Value::object({{"name", "other"}})); }
    SUBCASE("same item ids and version in a fresh project") {
        f.exec("project.new");
        f.kick();
    }
    // The press can arrive before the next display refresh.
    f.click("music.scores.write");
    f.settle();
    CHECK(f.partState(1) == "changed");
    CHECK_FALSE(f.node("music.scores.write").enabled);
    CHECK(f.text("music.scores.notice").find("branch") != std::string::npos);
    f.click("music.scores.refresh");
    f.settle();
    CHECK(f.text("music.scores.title") == "Scores");
    CHECK(f.scores().count() == 4);
}

TEST_CASE("music scores: browse every page and refuse to split a large selection") {
    Song f;
    if (!f.music) return;
    for (int i = 1; i <= 131; ++i) {
        auto args =
            Value::object({{"name", "Section " + std::to_string(i)},
                           {"position", 4 * i},
                           {"source", "note(0,60,.5,{velocity=control('Hit',100,1,127)})"}});
        if (i == 1)
            args["new_track"] = true;
        else
            args["track"] = "tr_1";
        f.exec("music.write", args);
    }
    f.actions->invoke("ui.music.scores");
    f.settle();
    CHECK(f.scores().count() == 131);
    f.r().key(SDLK_END);
    f.r().key(SDLK_RETURN);
    f.settle();
    CHECK(f.text("music.title") == "Section 131");
    f.r().focus(&f.node("music.ctrl.1"));
    f.r().key(SDLK_F10, ui::kShift);
    f.choose("Set in other scores…");
    f.settle();
    CHECK(f.scores().count() == 131);
    CHECK(f.text("music.scores.notice").find("32") != std::string::npos);
    CHECK_FALSE(f.node("music.scores.write").enabled);
    f.click("music.scores.clear");
    f.frame();
    auto& list = f.scores();
    const auto b = list.bounds();
    const ui::Point p{b.x + 18, b.y + list.rowHeight / 2};
    f.r().pointer({ui::PointerEvent::Type::Down, p, 1});
    f.r().pointer({ui::PointerEvent::Type::Up, p, 1});
    f.fill("music.scores.amount", "77");
    f.settle();
    CHECK(f.text("music.scores.write") == "Update 1 score");
    CHECK(f.node("music.scores.write").enabled);
}

TEST_CASE("music scores: stopping on a recording traces the note heard before a tempo edit") {
    Song f;
    if (!f.music) return;
    f.exec("music.write",
           Value::object({{"new_track", true},
                          {"position", 4},
                          {"length", 4},
                          {"source",
                           "local "
                           "v=instrument('Rod',sine(pitch)*decay(.1))\nplay(v,0,60,.5)\nplay(v,1,"
                           "62,.5)\nplay(v,2,64,.5)\nplay(v,3,65,.5)"}}));
    f.exec("tempo.set", requireValue(json::parse(R"({"points":[{"beat":0,"bpm":60}]})")));
    f.music->playhead = [] { return 5.1; };
    f.actions->invoke("ui.music.at_playhead");
    f.settle();
    f.click("music.scores.edit");
    f.settle();
    CHECK(f.code().caretLineColumn().first == 4);
    CHECK(f.app->auditionStatus().path.empty());
}

TEST_CASE("music scores: refresh after an unrelated edit keeps my choices") {
    Song f;
    if (!f.music) return;
    f.tines();
    REQUIRE(f.music->open("it_1"));
    f.settle();
    f.showTone();
    f.fill("music.scores.amount", ".67");
    f.r().focus(&f.scores());
    f.r().key(SDLK_RETURN);
    f.settle();
    REQUIRE(f.text("music.scores.write") == "Update 1 score");
    f.exec("track.set", Value::object({{"track", "tr_1"}, {"name", "Tines"}}));
    f.settle();
    f.click("music.scores.refresh");
    f.settle();
    REQUIRE(f.text("music.scores.write") == "Update 1 score");
    f.click("music.scores.write");
    f.settle();
    CHECK(f.tone(0) == .4);
    CHECK(f.tone(1) == .67);
    CHECK(f.tone(2) == .25);
}

TEST_CASE("music scores: keep up with an intervening edit when returning to a clean take") {
    Song f;
    if (!f.music) return;
    f.tines();
    REQUIRE(f.music->open("it_1"));
    f.settle();
    f.showTone();
    f.fill("music.scores.amount", ".73");
    f.settle();
    f.click("music.scores.write");
    f.exec("job.wait", Value::object({{"job", f.music->jobId()}}));
    f.exec("track.set", Value::object({{"track", "tr_1"}, {"name", "My Tines"}}));
    f.settle();
    CHECK_FALSE(f.node("music.scores.undo").enabled);
    f.click("music.scores.back");
    f.settle();
    CHECK(f.text("music.ctrl.1.value") == "0.73");
    CHECK(f.node("music.write").enabled);
}

// The project's instruments on disk, seen through the sheet that carries them.
// Which row is which, and the words on it, are the sheet's own business.
struct Transfer : VoiceStudio {
    using Files = std::map<std::string, std::string>;
    using VoiceStudio::VoiceStudio;
    void save(const std::filesystem::path& folder) {
        exec("project.save", Value::object({{"path", (folder / "song.json").string()}}));
    }
    std::filesystem::path packDir() const { return app->mediaDir() / "instruments"; }
    static Files digests(const std::filesystem::path& root) {
        Files out;
        if (!std::filesystem::exists(root)) return out;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(root))
            if (entry.is_regular_file())
                out[entry.path().lexically_relative(root).generic_string()] =
                    requireValue(sha256File(entry.path()));
        return out;
    }
    Files packed() const { return digests(packDir()); }
    // What music code installs, without anything else the library may keep.
    Files installed() const {
        auto out = digests(app->scriptDir());
        std::erase_if(out, [](const auto& entry) {
            const std::filesystem::path path = entry.first;
            return !entry.first.starts_with("music_") ||
                   (path.extension() != ".cpp" && path.extension() != ".wav" &&
                    path.filename() != "voice.lua");
        });
        return out;
    }
    void show(const char* action = "ui.music.instruments") {
        actions->invoke(action);
        REQUIRE(panel->isOpen());
        settle();
        INFO(diagnostic("music.transfer.notice"));
        REQUIRE(node("music.transfer.page").visibleInTree());
    }
    ui::List& rows() { return dynamic_cast<ui::List&>(node("music.transfer.list")); }
    void toggle(std::size_t row) {
        auto& list = rows();
        REQUIRE(row < list.count());
        const auto b = list.bounds();
        const ui::Point p{b.x + 18,
                          b.y + (static_cast<float>(row) + .5f) * list.rowHeight - list.scroll()};
        REQUIRE(b.contains(p));
        r().pointer({ui::PointerEvent::Type::Down, p, 1});
        r().pointer({ui::PointerEvent::Type::Up, p, 1});
        settle();
    }
    void press(const char* id) {
        click(id);
        settle();
    }
    bool ready() { return node("music.transfer.write").enabled; }
    bool asks() { return node("music.transfer.recordings").visibleInTree(); }
    bool permitted() { return dynamic_cast<ui::Toggle&>(node("music.transfer.recordings")).on(); }
    void permit() {
        REQUIRE(asks());
        REQUIRE_FALSE(permitted());
        CHECK_FALSE(ready());
        press("music.transfer.recordings");
        REQUIRE(permitted());
    }
    void write() {
        INFO(diagnostic("music.transfer.notice"));
        REQUIRE(ready());
        press("music.transfer.write");
    }
    std::string material(const Value& fx) const {
        const auto* player = app->head().fx.find(*model::Id::parse(fx.asString()));
        REQUIRE(player);
        REQUIRE(player->patch);
        const auto* properties = player->patch->find("properties");
        REQUIRE(properties);
        REQUIRE(properties->find("material"));
        return properties->find("material")->asString();
    }
};

TEST_CASE("music transfer: collecting asks before each recording and leaves the draft alone") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    gui::test::ScratchDir song("music-transfer");
    Transfer f;
    if (!f.music) return;
    f.addVoice();
    f.addVoice(true);
    f.save(song.path);
    f.create();
    const auto first = f.code().text();
    const std::string mine = "note(0,79,.1)";
    f.type(mine);
    f.settle();
    const auto draft = f.music->draftKey();
    REQUIRE_FALSE(draft.empty());
    const auto version = f.app->head().version;
    const auto library = f.installed();

    // Every player is here, so the sheet offers to collect.
    f.show();
    REQUIRE(f.rows().count() == 2);
    CHECK(f.asks());
    CHECK_FALSE(f.permitted());
    CHECK_FALSE(f.ready());
    CHECK_FALSE(f.r().click("music.transfer.write"));
    f.permit();
    CHECK(f.ready());

    gui::test::snapshot(f.r(), "music-transfer-collect.png");
    // Permission covers only the selection and the check it was given for.
    SUBCASE("switch to Bring and back") {
        f.press("music.transfer.bring");
        CHECK_FALSE(f.asks());
        f.press("music.transfer.collect");
    }
    SUBCASE("refresh") { f.press("music.transfer.refresh"); }
    SUBCASE("change the selection and restore it") {
        f.toggle(0);
        if (f.asks()) CHECK_FALSE(f.permitted());
        f.toggle(0);
    }
    REQUIRE(f.asks());
    CHECK_FALSE(f.permitted());
    CHECK_FALSE(f.ready());
    CHECK(f.packed().empty());
    CHECK(f.music->draftKey() == draft);

    f.permit();
    f.write();
    INFO(f.diagnostic("music.transfer.notice"));
    CHECK(f.packed().size() == 2);
    CHECK_FALSE(f.text("music.transfer.notice").empty());
    CHECK(f.installed() == library);
    CHECK(f.app->head().version == version);
    CHECK(f.music->draftKey() == draft);

    f.press("music.transfer.back");
    REQUIRE(f.panel->isOpen());
    CHECK_FALSE(f.node("music.transfer.page").visibleInTree());
    CHECK(f.code().text() == mine);
    f.r().focus(&f.code());
    f.r().key(SDLK_Z, ui::kCtrl);
    f.settle();
    CHECK(f.code().text() == first);
    CHECK(f.app->head().version == version);
}

TEST_CASE("music transfer: only the checked rows are written, by mouse or keyboard") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    gui::test::ScratchDir song("music-transfer");
    Transfer f(true);
    if (!f.music) return;
    f.addVoice();
    f.addVoice(true);
    f.save(song.path);
    f.show("ui.music.collect");
    REQUIRE(f.rows().count() == 2);
    gui::test::snapshot(f.r(), "music-transfer-small.png");
    f.press("music.transfer.clear");
    CHECK_FALSE(f.ready());
    CHECK_FALSE(f.asks());
    f.press("music.transfer.all");
    CHECK(f.asks());

    // Either row can be the sampler. Excluding it also withdraws the question.
    f.r().focus(&f.rows());
    f.r().key(SDLK_HOME);
    f.r().key(SDLK_RETURN);
    f.settle();
    const bool sampler = f.asks();
    f.toggle(0);
    f.toggle(1);
    CHECK(f.asks() != sampler);
    f.toggle(1);
    f.toggle(0);
    REQUIRE(f.asks() == sampler);
    if (sampler) f.permit();
    f.write();
    INFO(f.diagnostic("music.transfer.notice"));
    const auto one = f.packed();
    REQUIRE(one.size() == 1);
    // A sampler's file is also named for its recording.
    CHECK((one.begin()->first.find('-') != std::string::npos) == sampler);

    f.press("music.transfer.refresh");
    f.press("music.transfer.all");
    // The recording in a file that is already there needs no second permission.
    REQUIRE(f.asks() != sampler);
    if (!sampler) f.permit();
    f.write();
    const auto both = f.packed();
    CHECK(both.size() == 2);
    REQUIRE(both.contains(one.begin()->first));
    CHECK(both.at(one.begin()->first) == one.begin()->second);
    f.press("music.transfer.refresh");
    CHECK_FALSE(f.ready());
    CHECK_FALSE(f.asks());
    CHECK(f.text("music.transfer.summary").find("2 s") != std::string::npos);
    gui::test::snapshot(f.r(), "music-transfer-packed.png");
}

TEST_CASE("music transfer: a blocked instrument stays put while the others are collected") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    gui::test::ScratchDir song("music-transfer");
    Transfer f;
    if (!f.music) return;
    f.addVoice();
    f.addVoice(true);
    f.save(song.path);
    std::filesystem::path synth, sampler;
    const auto plan = f.exec("music.collect");
    for (const auto& row : plan.find("instruments")->asArray())
        (row.find("material_hash") ? sampler : synth) = row.find("path")->asString();
    REQUIRE_FALSE(synth.empty());
    REQUIRE_FALSE(sampler.empty());
    const std::string other = "-- someone else's file";
    std::filesystem::create_directories(synth.parent_path());
    REQUIRE(writeFileAtomic(synth, other));

    f.show("ui.music.collect");
    REQUIRE(f.rows().count() == 2);
    gui::test::snapshot(f.r(), "music-transfer-blocked.png");
    f.permit();
    f.write();
    INFO(f.diagnostic("music.transfer.notice"));
    CHECK(requireValue(readTextFile(synth)) == other);
    REQUIRE(std::filesystem::exists(sampler));
    const auto recording = requireValue(sha256File(sampler));

    REQUIRE(std::filesystem::remove(synth));
    f.press("music.transfer.refresh");
    f.press("music.transfer.all");
    CHECK_FALSE(f.asks());
    f.write();
    REQUIRE(std::filesystem::exists(synth));
    CHECK(requireValue(readTextFile(synth)) != other);
    CHECK(requireValue(sha256File(sampler)) == recording);
}

TEST_CASE("music transfer: an edit after the check needs a refresh before anything is written") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    gui::test::ScratchDir song("music-transfer");
    Transfer f;
    if (!f.music) return;
    const auto track = f.addVoice()["track"];
    f.save(song.path);
    const auto folder = f.packDir();
    f.show();
    REQUIRE(f.rows().count() == 1);
    CHECK_FALSE(f.asks());
    REQUIRE(f.ready());
    bool replaced = false;
    SUBCASE("the press arrives before the next display refresh") {
        f.exec("track.set", Value::object({{"track", track}, {"name", "Left bell"}}));
        f.r().click("music.transfer.write");
    }
    SUBCASE("the sheet has already noticed") {
        f.exec("track.set", Value::object({{"track", track}, {"name", "Left bell"}}));
        f.settle();
        CHECK_FALSE(f.r().click("music.transfer.write"));
    }
    SUBCASE("another branch") {
        f.exec("branch.create", Value::object({{"name", "other"}}));
        f.r().click("music.transfer.write");
    }
    SUBCASE("another project") {
        f.exec("project.new");
        f.r().click("music.transfer.write");
        replaced = true;
    }
    f.settle();
    CHECK_FALSE(f.ready());
    CHECK_FALSE(f.text("music.transfer.notice").empty());
    CHECK(Transfer::digests(folder).empty());
    f.press("music.transfer.refresh");
    if (replaced) {
        // The new project has no file yet, and so no folder to collect in.
        CHECK_FALSE(f.ready());
        CHECK_FALSE(f.text("music.transfer.notice").empty());
    } else {
        f.write();
        CHECK(f.packed().size() == 1);
    }
}

TEST_CASE("music transfer: a song with no file or no instruments says so and writes nothing") {
    gui::test::ScratchDir song("music-transfer");
    Studio f(false, true);
    if (!f.music) return;
    const char* action = "ui.music.instruments";
    SUBCASE("File menu") {}
    SUBCASE("Collect") { action = "ui.music.collect"; }
    SUBCASE("Bring") { action = "ui.music.bring"; }
    f.actions->invoke(action);
    REQUIRE(f.panel->isOpen());
    f.settle();
    const auto idle = [&] {
        CHECK_FALSE(f.text("music.transfer.notice").empty());
        CHECK_FALSE(f.node("music.transfer.write").enabled);
        CHECK_FALSE(f.node("music.transfer.recordings").visibleInTree());
        CHECK_FALSE(f.r().click("music.transfer.write"));
        CHECK(f.music->jobId().empty());
    };
    idle();
    f.exec("project.save", Value::object({{"path", (song.path / "song.json").string()}}));
    const auto version = f.app->head().version;
    f.settle();
    f.click("music.transfer.refresh");
    f.settle();
    CHECK(dynamic_cast<ui::List&>(f.node("music.transfer.list")).count() == 0);
    CHECK(f.node("music.transfer.empty").visibleInTree());
    CHECK_FALSE(f.text("music.transfer.empty").empty());
    gui::test::snapshot(f.r(), "music-transfer-empty.png");
    idle();
    CHECK_FALSE(std::filesystem::exists(f.app->mediaDir() / "instruments"));
    CHECK(f.app->head().version == version);
    // There was never a draft to go back to.
    f.click("music.transfer.back");
    f.frame();
    CHECK_FALSE(f.panel->isOpen());
    CHECK(f.music->draftKey().empty());
}

TEST_CASE("music transfer: closing stops a check, and only Cancel stops a write") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    gui::test::ScratchDir song("music-transfer");
    Transfer f;
    if (!f.music) return;
    f.addVoice();
    f.save(song.path);
    f.create();
    const std::string mine = "note(0,62,.25)";
    f.type(mine);
    f.settle();
    const auto draft = f.music->draftKey();
    const auto version = f.app->head().version;
    bool written = false;
    SUBCASE("close during the check") {
        f.actions->invoke("ui.music.instruments");
        REQUIRE_FALSE(f.music->jobId().empty());
        f.panel->close();
        CHECK(f.music->jobId().empty());
        f.settle();
    }
    SUBCASE("cancel the write") {
        f.show();
        REQUIRE(f.ready());
        f.holdJobs = true;
        f.click("music.transfer.write");
        REQUIRE_FALSE(f.music->jobId().empty());
        // Lay out the Cancel button without polling the job.
        f.r().frame(false);
        f.click("music.transfer.cancel");
        f.settle();
        CHECK_FALSE(f.text("music.transfer.notice").empty());
    }
    SUBCASE("finish the write hidden") {
        f.show();
        f.holdJobs = true;
        f.click("music.transfer.write");
        REQUIRE_FALSE(f.music->jobId().empty());
        f.panel->close();
        CHECK_FALSE(f.music->jobId().empty());
        f.settle();
        written = true;
    }
    SUBCASE("reopen during the write and try to start something else") {
        f.show();
        f.holdJobs = true;
        f.click("music.transfer.write");
        const auto job = f.music->jobId();
        REQUIRE_FALSE(job.empty());
        f.panel->close();
        f.actions->invoke("ui.music.instruments");
        REQUIRE(f.panel->isOpen());
        f.r().frame(false);
        CHECK(f.music->jobId() == job);
        for (const char* id : {"music.transfer.refresh", "music.transfer.bring",
                               "music.transfer.clear", "music.transfer.write"}) {
            CAPTURE(id);
            f.r().click(id);
            CHECK(f.music->jobId() == job);
        }
        f.actions->invoke("ui.music.new");
        CHECK(f.music->jobId() == job);
        f.settle();
        written = true;
    }
    CHECK(f.packed().size() == (written ? 1u : 0u));
    CHECK(f.app->head().version == version);
    CHECK(f.music->draftKey() == draft);

    // The sheet is usable again, and the draft is still behind it.
    f.show("ui.music.collect");
    f.press("music.transfer.refresh");
    REQUIRE(f.rows().count() == 1);
    if (!written) f.write();
    CHECK(f.packed().size() == 1);
    f.press("music.transfer.back");
    CHECK(f.code().text() == mine);
    CHECK(f.music->draftKey() == draft);
}

TEST_CASE(
    "music transfer: another studio brings the players and recordings without editing the song") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    gui::test::ScratchDir song("music-transfer");
    Value glass, tape, notes, item;
    std::string binding, recording;
    Transfer::Files definitions;
    std::filesystem::path donorScripts;
    {
        Transfer donor;
        if (!donor.music) return;
        glass = donor.addVoice();
        donor.setRing(glass["fx"], .42);
        tape = donor.addVoice(true);
        item = donor.exec("music.write", Value::object({{"track", tape["track"]},
                                                        {"source", "note(.5,69,1,90)"}}))["item"];
        notes = donor.exec("midi.notes", Value::object({{"item", item}}))["notes"];
        REQUIRE(notes.size() == 1);
        donor.save(song.path);
        donor.show();
        donor.permit();
        donor.write();
        INFO(donor.diagnostic("music.transfer.notice"));
        REQUIRE(donor.packed().size() == 2);
        definitions = donor.installed();
        donorScripts = donor.app->scriptDir();
        binding = donor.material(tape["fx"]);
        REQUIRE(binding == tape["sample_input"].asString());
        recording = requireValue(
            sha256File(std::filesystem::path(tape["properties"]["material"].asString())));
    }
    REQUIRE_FALSE(std::filesystem::exists(donorScripts));

    Transfer f;
    if (!f.music) return;
    f.exec("project.open", Value::object({{"path", (song.path / "song.json").string()}}));
    REQUIRE(f.material(tape["fx"]) == binding);
    const auto glassId = *model::Id::parse(glass["fx"].asString());
    const auto tapeId = *model::Id::parse(tape["fx"].asString());
    REQUIRE_FALSE(f.app->instanceOf(glassId));
    REQUIRE_FALSE(f.app->instanceOf(tapeId));
    f.create();
    const std::string mine = "note(0,64,.5)";
    f.type(mine);
    f.settle();
    const auto draft = f.music->draftKey();
    const auto version = f.app->head().version;
    const auto files = f.packed();

    // The players are missing, so the sheet offers to bring them. A look at
    // it installs nothing.
    f.show();
    REQUIRE(f.rows().count() == 2);
    CHECK_FALSE(f.asks());
    CHECK(f.installed().empty());
    gui::test::snapshot(f.r(), "music-transfer-bring.png");
    CHECK(f.app->head().version == version);
    f.write();
    INFO(f.diagnostic("music.transfer.notice"));
    CHECK(f.installed() == definitions);
    CHECK(f.packed() == files);
    CHECK(f.app->head().version == version);
    CHECK(f.material(tape["fx"]) == binding);
    const auto here = f.app->scriptDir() / ("music_" + binding.substr(7, 32)) /
                      ("material-" + binding.substr(40) + ".wav");
    REQUIRE(std::filesystem::is_regular_file(here));
    CHECK(std::filesystem::equivalent(here.parent_path().parent_path(), f.app->scriptDir()));
    CHECK(requireValue(sha256File(here)) == recording);
    CHECK(f.app->instanceOf(glassId));
    CHECK(f.app->instanceOf(tapeId));
    CHECK(f.read(glass["fx"])["controls"].at(0).find("value")->asDouble() == doctest::Approx(.42));
    CHECK(f.exec("midi.notes", Value::object({{"item", item}}))["notes"] == notes);
    CHECK(f.music->draftKey() == draft);

    f.press("music.transfer.refresh");
    CHECK_FALSE(f.ready());
    CHECK(f.app->head().version == version);
    CHECK(f.material(tape["fx"]) == binding);
    CHECK(f.installed() == definitions);
    f.press("music.transfer.back");
    CHECK(f.code().text() == mine);
    CHECK(f.music->draftKey() == draft);
}
TEST_CASE("music transfer: the studio can reload a recording restored by another window") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    gui::test::ScratchDir song("music-transfer");
    Transfer f(true);
    if (!f.music) return;
    auto tape = f.addVoice(true);
    const auto id = *model::Id::parse(tape["fx"].asString());
    f.save(song.path);
    const auto file = std::filesystem::path(tape["properties"]["material"].asString());
    const auto parked = f.dir / "backup.wav";
    const auto settleAudio = [&] {
        do {
            f.manualBackend->run(2);
            f.app->tick();
            std::this_thread::yield();
        } while (f.app->preparingAudio());
    };
    settleAudio();
    REQUIRE(f.app->instanceOf(id));
    f.show("ui.music.collect");
    f.permit();
    f.write();
    const auto version = f.app->head().version;
    std::filesystem::rename(file, parked);
    f.exec("fx.restart", Value::object({{"fx", tape["fx"]}}));
    settleAudio();
    REQUIRE_FALSE(f.app->instanceOf(id));
    std::filesystem::rename(parked, file);
    const auto before = f.installed();
    f.show();
    REQUIRE(f.ready());
    CHECK(f.text("music.transfer.write").find("Reload") != std::string::npos);
    gui::test::snapshot(f.r(), "music-transfer-reload.png");
    f.write();
    settleAudio();
    CHECK(f.app->instanceOf(id));
    CHECK(f.installed() == before);
    CHECK(f.app->head().version == version);
    CHECK(f.material(tape["fx"]) == tape["sample_input"].asString());
    f.press("music.transfer.refresh");
    CHECK_FALSE(f.ready());
}
TEST_CASE("music transfer: a project missing its voice opens on the receiving side") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    gui::test::ScratchDir song("music-transfer");
    {
        Transfer donor;
        if (!donor.music) return;
        donor.addVoice();
        donor.save(song.path);
    }
    Transfer f;
    if (!f.music) return;
    f.exec("project.open", Value::object({{"path", (song.path / "song.json").string()}}));
    f.show();
    CHECK_FALSE(f.ready());
    CHECK(f.text("music.transfer.detail").find("sending studio") != std::string::npos);
    CHECK(f.text("music.transfer.summary").find("This studio") != std::string::npos);
}

TEST_CASE("music transfer: saving clears the reminder and keeps the checked recordings") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    gui::test::ScratchDir song("music-transfer");
    Transfer f;
    if (!f.music) return;
    f.save(song.path);
    f.addVoice(true);
    f.show("ui.music.collect");
    f.permit();
    REQUIRE(f.ready());
    CHECK(f.text("music.transfer.folder").find("Save the latest") != std::string::npos);
    f.exec("project.save");
    f.settle();
    CHECK(f.text("music.transfer.folder").find("Save the latest") == std::string::npos);
    CHECK(f.permitted());
    CHECK(f.ready());
}
TEST_CASE("music transfer: a disabled player is explained before choosing what to install") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    gui::test::ScratchDir song("music-transfer");
    Transfer f;
    if (!f.music) return;
    auto glass = f.addVoice();
    f.save(song.path);
    auto mode = Value::object({{"plugin", glass["plugin"]}, {"mode", "disable"}});
    f.exec("plugin.override", mode);
    f.show();
    CHECK(f.text("music.transfer.detail").find("disabled") != std::string::npos);
    CHECK(f.text("music.transfer.detail").find("FX window") != std::string::npos);
    CHECK_FALSE(f.ready());
    f.press("music.transfer.collect");
    CHECK(f.ready());
    f.write();
    CHECK(f.packed().size() == 1);
    mode["mode"] = "normal";
    f.exec("plugin.override", mode);
    f.show();
    CHECK(f.text("music.transfer.summary").find("Project media") != std::string::npos);
}

struct Stairwell : Song {
    using Song::Song;
    void flight(bool dual = false) {
        exec("music.write",
             Value::object(
                 {{"new_track", true}, {"name", "Bellows · 7"}, {"source", "emit(.25,0,2)"}}));
        exec("music.write", Value::object({{"new_track", true},
                                           {"name", "Stairwell · 7"},
                                           {"input", "it_1"},
                                           {"source", "emit(sample(t)*.5,1,2)"}}));
        exec("music.write", Value::object({{"new_track", true},
                                           {"name", "Runner · 7"},
                                           {"input", "it_1"},
                                           {"source",
                                            "local _,p=level(.1,.1) note(1,44,.25,77) "
                                            "note(2,48+math.floor(p*16+.5),.5,82)"}}));
        const auto lane =
            exec("env.add",
                 requireValue(json::parse(
                     R"({"track":"tr_3","param":"volume","points":[{"beat":0,"value":-4}]})")));
        exec("music.automate",
             Value::object({{"env", *lane.find("env")},
                            {"name", "The room opens"},
                            {"input", "it_1"},
                            {"source", "local _,p=level(.1,.1) curve(1,-p*12)"}}));
        if (dual) {
            exec("music.write",
                 Value::object(
                     {{"new_track", true},
                      {"name", "Double reading"},
                      {"part", "it_3"},
                      {"input", "it_1"},
                      {"source",
                       "for _,n in ipairs(part()) do emit(sample(t),n.beat,n.duration) end"}}));
            exec("midi.edit",
                 requireValue(json::parse(
                     R"({"item":"it_3","ops":[{"op":"move","notes":[0],"semitones":-2}]})")));
        }
        exec("music.write", Value::object({{"item", "it_1"}, {"source", "emit(.5,0,2)"}}));
    }
    std::string reading(const char* id, const char* key = "input") {
        auto row =
            exec("music.get",
                 Value::object(
                     {{std::string_view(id).starts_with("ai_") ? "automation_item" : "item", id}}));
        REQUIRE(row.find(key));
        REQUIRE(row[key].find("status"));
        return row[key]["status"].asString();
    }
    void findScore(const std::string& name) {
        actions->invoke("ui.music.scores");
        settle();
        fill("music.scores.search", name);
        frame();
        REQUIRE(scores().count() == 1);
    }
};

TEST_CASE("music scores: the arrangement updates three answers to a new vocal take in one step") {
    Stairwell f(false, true);
    if (!f.music) return;
    f.flight();
    const auto changed = f.app->head().version;
    for (auto id : {"it_2", "it_3", "ai_1"}) CHECK(f.reading(id) == "changed");
    f.showKick();
    REQUIRE(f.scores().count() == 3);
    CHECK(f.text("music.scores.write") == "Update 3 scores");
    CHECK(f.text("music.scores.summary").find("recording") != std::string::npos);
    gui::test::snapshot(f.r(), "music-scores-recording.png");
    f.click("music.scores.write");
    f.settle();
    for (auto id : {"it_2", "it_3", "ai_1"}) CHECK(f.reading(id) == "current");
    f.click("music.scores.undo");
    f.settle();
    CHECK(f.app->head().version == changed);
    CHECK(f.text("music.scores.notice").find("recording") != std::string::npos);
    for (auto id : {"it_2", "it_3", "ai_1"}) CHECK(f.reading(id) == "changed");
    f.exec("history.redo");
    f.settle();
    f.actions->invoke("ui.music.update");
    f.settle();
    CHECK(f.text("music.scores.notice").find("current recording") != std::string::npos);
}

TEST_CASE(
    "music scores: choose the recording or the part independently on a score that reads both") {
    Stairwell f(false, true);
    if (!f.music) return;
    f.flight(true);
    f.findScore("double reading");
    CHECK(f.text("music.scores.detail").find("Both changed") != std::string::npos);
    CHECK(f.node("music.scores.part").visible);
    CHECK(f.node("music.scores.recording").visible);
    gui::test::snapshot(f.r(), "music-scores-two-inputs.png");
    SUBCASE("only the recording") {
        f.click("music.scores.recording");
        f.settle();
        REQUIRE(f.scores().count() == 4);
        INFO(f.diagnostic("music.scores.notice"));
        REQUIRE(f.node("music.scores.write").enabled);
        // The last answer reads the notes from the third track, whose MIDI
        // score is in this update. Its saved part must remain independent.
        f.click("music.scores.write");
        f.settle();
        CHECK(f.reading("it_4") == "current");
        CHECK(f.reading("it_4", "part") == "changed");
    }
    SUBCASE("only the notes") {
        f.click("music.scores.part");
        f.settle();
        REQUIRE(f.scores().count() == 1);
        f.click("music.scores.write");
        f.settle();
        CHECK(f.reading("it_4") == "changed");
        CHECK(f.reading("it_4", "part") == "current");
    }
}

TEST_CASE("music scores: the lead finds its answers without rewriting an open draft") {
    Stairwell f;
    if (!f.music) return;
    f.flight();
    REQUIRE(f.music->open("it_2"));
    f.settle();
    const auto code = "emit(sample(t*.7),1,1.7)";
    f.type(code);
    f.settle();
    auto saved = f.music->draftKey();
    f.actions->invoke("ui.music.scores");
    f.settle();
    f.fill("music.scores.search", "Bellows · 7");
    f.frame();
    REQUIRE(f.scores().count() == 4);  // The lead and the three answers.
    REQUIRE(f.text("music.scores.detail").starts_with("Bellows"));
    REQUIRE(f.node("music.scores.answers").visible);
    f.click("music.scores.answers");
    f.settle();
    CHECK(f.text("music.scores.write") == "Update 2 scores");
    f.click("music.scores.write");
    f.settle();
    CHECK(f.reading("it_2") == "changed");
    CHECK(f.reading("it_3") == "current");
    CHECK(f.reading("ai_1") == "current");
    f.click("music.scores.back");
    f.settle();
    CHECK(f.code().text() == code);
    CHECK(f.music->draftKey() == saved);
}

TEST_CASE("music scores: an older recording can still be read after the singer leaves") {
    Stairwell f;
    if (!f.music) return;
    f.flight();
    f.exec("item.remove", Value::object({{"item", "it_1"}}));
    f.findScore("Stairwell · 7");
    REQUIRE(f.node("music.scores.recording").visible);
    f.click("music.scores.recording");
    f.settle();
    REQUIRE(f.scores().count() == 3);
    CHECK(f.text("music.scores.write") == "Update 0 scores");
    CHECK_FALSE(f.node("music.scores.write").enabled);
    CHECK(f.text("music.scores.detail").find("missing") != std::string::npos);
    CHECK(f.text("music.scores.notice").find("Material") != std::string::npos);
}

TEST_CASE("music scores: retiming the take explains why the same recording is current") {
    Stairwell f;
    if (!f.music) return;
    f.flight();
    f.showKick();
    f.click("music.scores.write");
    f.settle();
    auto take = f.exec("music.get", Value::object({{"item", "it_1"}}))["take"];
    f.exec("take.set", Value::object({{"take", take}, {"playrate", 2}}));
    f.exec("item.set", Value::object({{"item", "it_1"}, {"length", 2}}));
    f.showKick();
    CHECK(f.text("music.scores.summary").find("original recording") != std::string::npos);
    CHECK(f.text("music.scores.notice").find("current recording") != std::string::npos);
    CHECK_FALSE(f.node("music.scores.write").enabled);
}

TEST_CASE("music scores: a score sampling itself cannot block the other answers") {
    Stairwell f;
    if (!f.music) return;
    f.flight();
    f.exec("music.write",
           Value::object(
               {{"item", "it_1"}, {"input", "it_1"}, {"source", "emit(sample(t)*.75,0,2)"}}));
    f.showKick();
    REQUIRE(f.scores().count() == 4);
    INFO(f.diagnostic("music.scores.notice"));
    gui::test::snapshot(f.r(), "music-scores-self.png");
    CHECK(f.text("music.scores.notice").find("Material") != std::string::npos);
    CHECK(f.text("music.scores.write") == "Update 3 scores");
    REQUIRE(f.node("music.scores.write").enabled);
    f.click("music.scores.write");
    f.settle();
    CHECK(f.reading("it_1") == "changed");
    for (auto id : {"it_2", "it_3", "ai_1"}) CHECK(f.reading(id) == "current");
}

TEST_CASE("music scores: find the answers by a plain vocal track and follow the next echo") {
    Stairwell f;
    if (!f.music) return;
    f.flight();
    f.exec("music.detach", Value::object({{"item", "it_1"}}));
    f.exec("track.set", Value::object({{"track", "tr_1"}, {"name", "Rooftop singer"}}));
    f.exec("music.write",
           Value::object(
               {{"new_track", true}, {"input", "it_2"}, {"source", "emit(sample(t)*.5,0,4)"}}));
    CHECK(f.reading("it_4") == "current");
    f.actions->invoke("ui.music.scores");
    f.settle();
    f.fill("music.scores.search", "rooftop");
    f.frame();
    REQUIRE(f.scores().count() == 3);
    REQUIRE(f.node("music.scores.recording").visible);
    f.click("music.scores.recording");
    f.settle();
    REQUIRE(f.node("music.scores.write").enabled);
    f.click("music.scores.write");
    f.settle();
    CHECK(f.reading("it_4") == "changed");
    CHECK(f.text("music.scores.summary").find("1 score still uses") != std::string::npos);
    gui::test::snapshot(f.r(), "music-scores-more.png");
    f.click("music.scores.undo");
    f.settle();
    CHECK(f.reading("it_4") == "current");
    CHECK(f.text("music.scores.summary").find("1 score still uses") == std::string::npos);
    f.exec("history.redo");
    f.settle();
    CHECK(f.text("music.scores.summary").find("1 score still uses") != std::string::npos);
}

TEST_CASE("music scores: a score sampling only its own take offers neither update") {
    Stairwell f;
    if (!f.music) return;
    f.exec("music.write",
           Value::object({{"new_track", true}, {"name", "Alone"}, {"source", "emit(.25,0,2)"}}));
    f.exec("music.write",
           Value::object(
               {{"item", "it_1"}, {"input", "it_1"}, {"source", "emit(sample(t)*.75,0,2)"}}));
    f.findScore("alone");
    CHECK_FALSE(f.node("music.scores.answers").visible);
    CHECK_FALSE(f.node("music.scores.recording").visible);
}

TEST_CASE("music scores: a missing part leaves a changed recording visible and vice versa") {
    Stairwell f;
    if (!f.music) return;
    f.flight(true);
    SUBCASE("lost the MIDI item") {
        f.exec("item.remove", Value::object({{"item", "it_3"}}));
        f.findScore("double reading");
        CHECK(f.text("music.scores.detail").find("Part missing · recording changed") !=
              std::string::npos);
        REQUIRE(f.node("music.scores.recording").visible);
        gui::test::snapshot(f.r(), "music-scores-half.png");
    }
    SUBCASE("lost the recording") {
        f.exec("item.remove", Value::object({{"item", "it_1"}}));
        f.findScore("double reading");
        CHECK(f.text("music.scores.detail").find("Part changed · recording missing") !=
              std::string::npos);
        REQUIRE(f.node("music.scores.part").visible);
    }
}

TEST_CASE("music words: try a word on a key, then on the next key, and hear what it moved") {
    Studio f(true);
    if (!f.music) return;
    f.create();
    CHECK_FALSE(f.node("music.words").visible);
    f.click("music.examples");
    f.choose("Pane");
    f.settle();
    const auto& words = f.node("music.words");
    REQUIRE(words.visible);
    CHECK(f.text("music.word").find("Plain key") != std::string::npos);
    const auto source = f.code().text();
    const auto version = f.app->head().version;
    const auto draft = f.music->draftKey();
    f.click("music.word");
    f.frame();
    const auto entries = ui::menuItems(f.node("music.menu"));
    REQUIRE(entries.size() == 5);
    CHECK(entries.front().checked);
    CHECK(entries[1].label == "ah");
    CHECK(entries[1].shortcut.find("Vowel +0.83") != std::string::npos);
    gui::test::snapshot(f.r(), "music-words-menu.png");
    f.choose("oh");
    f.settle();
    INFO(f.diagnostic("music.status"));
    REQUIRE(f.app->auditionStatus().playing);
    CHECK(f.text("music.word").find("oh") != std::string::npos);
    CHECK(f.node("music.status").hint.name.find("(oh)") != std::string::npos);
    CHECK(f.node("music.status").hint.name.find("Throat +0.92") != std::string::npos);
    const auto heard = f.node("music.status").hint.name;
    f.click("music.word.next");
    f.settle();
    CHECK(f.text("music.word").find("ping") != std::string::npos);
    CHECK(f.node("music.status").hint.name.find("(ping)") != std::string::npos);
    f.click("music.word.previous");
    f.settle();
    CHECK(f.node("music.status").hint.name == heard);
    f.r().focus(&f.node("music.keys"));
    f.r().key(SDLK_RIGHT, 0);
    f.settle();
    CHECK(f.node("music.status").hint.name.find("(oh)") != std::string::npos);
    CHECK(f.node("music.status").hint.name.find("C#4") != std::string::npos);
    gui::test::snapshot(f.r(), "music-words.png");
    f.click("music.inside");
    f.settle();
    CHECK(f.text("music.trace.title").find("(oh)") != std::string::npos);
    f.click("music.word.previous");
    f.settle();
    CHECK(f.text("music.trace.title").find("(frost)") != std::string::npos);
    CHECK(f.node("music.status").hint.name.find("Fog +0.12") != std::string::npos);
    gui::test::snapshot(f.r(), "music-words-inside.png");
    CHECK(f.music->draftKey() == draft);
    CHECK(f.code().text() == source);
    CHECK(f.app->head().version == version);
}

TEST_CASE(
    "music words: the note explains its own word and a changed voice forgets the old choice") {
    Studio f(true, true);
    if (!f.music) return;
    f.create();
    const auto source = R"lua(local lip=knob("Lip",.53,0,1)
local v=instrument("Pipe",lip*sine(pitch),{words={cry={Lip=.5},aa={}}})
instrument("Bell",lip*sine(2*pitch),{words={cry={Lip=-.1}}})
play(v,phrase("1: C3:h(aa) C5:h(cry)")))lua";
    f.type(source);
    f.settle();
    REQUIRE(f.node("music.words").visible);
    CHECK(f.node("music.words").bounds().bottom() <= f.node("music.keys").bounds().y);
    CHECK(f.node("music.controls").bounds().h >= 52);
    const auto b = f.node("music.phrase").bounds();
    const ui::Point p{b.x + b.w * .6f, b.y + 28};
    const auto caption = f.node("music.phrase").hintAt(p).name;
    CHECK(caption.find("(cry)") != std::string::npos);
    CHECK(caption.find("Lip +0.5 (at limit)") != std::string::npos);
    f.click("music.word.previous");
    f.settle();
    CHECK(f.text("music.word").find("cry") != std::string::npos);
    CHECK(f.node("music.word").hint.name.find("at limit") != std::string::npos);
    gui::test::snapshot(f.r(), "music-words-small.png");
    f.click("music.voice");
    f.choose("Bell");
    f.settle();
    CHECK(f.text("music.word").find("Plain key") != std::string::npos);
    f.click("music.word");
    f.choose("cry");
    f.settle();
    CHECK(f.node("music.word").hint.name.find("−0.1") != std::string::npos);
    f.type("instrument('Bell',sine(pitch),{words={ring={}}})");
    f.settle();
    CHECK(f.text("music.word").find("Plain key") != std::string::npos);
    f.click("music.word.next");
    f.settle();
    CHECK(f.text("music.word").find("ring") != std::string::npos);
    f.type("instrument('Bell',sine(pitch))");
    f.settle();
    CHECK_FALSE(f.node("music.words").visible);
    f.r().focus(&f.node("music.keys"));
    f.r().key(SDLK_SPACE, 0);
    f.settle();
    CHECK(f.node("music.status").hint.name.find("Velocity") != std::string::npos);
}

TEST_CASE("music words: a portable instrument can write the selected word into a test phrase") {
    Studio f(true);
    if (!f.music) return;
    const auto file = f.dir / "Pane.instrument";
    f.exec("music.instrument", Value::object({{"source", R"(local lip=knob("Lip",.3,0,1)
instrument("Pane",lip*sine(pitch),{words={mm={Lip=.25}}}))"},
                                              {"target", "file"},
                                              {"path", file.string()}}));
    f.music->chooseInstrument = [&](std::string, auto answer) { answer(file.string()); };
    f.create();
    f.click("music.library");
    f.frame();
    f.click("music.shelf.instrument");
    f.settle();
    const auto fromFile = f.code().text();
    REQUIRE(f.node("music.words").visible);
    CHECK_FALSE(f.node("music.phrase").visible);
    CHECK(f.text("music.inside") == "Inside key");
    const auto fullHeight = f.code().bounds().h;
    f.click("music.word.next");
    f.settle();
    f.click("music.add-phrase");
    f.settle();
    CHECK(f.code().text().find("word=\"mm\"") != std::string::npos);
    CHECK(f.text("music.phrase") == "5");
    CHECK(f.node("music.phrase").visible);
    CHECK(f.text("music.inside") == "Inside note");
    CHECK(f.code().bounds().h < fullHeight);
    f.r().key(SDLK_Z, ui::kCtrl);
    f.settle();
    CHECK(f.code().text() == fromFile);
    CHECK_FALSE(f.node("music.phrase").visible);
    CHECK(f.code().bounds().h == fullHeight);
}

TEST_CASE("music words: a written note and the whole tune leave the player's touch alone") {
    Studio f(true);
    if (!f.music) return;
    f.create();
    f.click("music.examples");
    f.choose("Pane");
    f.settle();
    const auto click = [&](ui::Point point) {
        f.r().pointer({.type = ui::PointerEvent::Type::Down, .pos = point, .button = 1});
        f.r().pointer({.type = ui::PointerEvent::Type::Up, .pos = point, .button = 1});
        f.settle();
    };
    const auto keys = f.node("music.keys").bounds();
    click({keys.x + keys.w * .55f, keys.y + keys.h * .72f});
    REQUIRE(f.text("music.keys") == "C4");
    const auto compare = [&](const std::string& word) {
        f.click("music.word.next");
        f.settle();
        INFO(f.diagnostic("music.status"));
        CHECK(f.text("music.status").find("C4    Velocity 0.81") != std::string::npos);
        CHECK(f.text("music.status").find("Peak ") != std::string::npos);
        CHECK(f.text("music.status").find("(" + word + ")") != std::string::npos);
    };
    compare("ah");
    const auto phrase = f.node("music.phrase").bounds();
    click({phrase.x + phrase.w * .6f, phrase.y + 30});
    REQUIRE(f.node("music.status").hint.name.find("(frost)") != std::string::npos);
    compare("frost");
    f.click("music.preview");
    f.frame();
    f.click("music.preview");
    f.settle();
    REQUIRE(f.node("music.status").hint.name.find("Full score") != std::string::npos);
    compare("oh");
    f.r().focus(&f.node("music.keys"));
    f.r().key(SDLK_SPACE, 0);
    f.settle();
    CHECK(f.node("music.status").hint.name.find("Velocity 0.81") != std::string::npos);
}

TEST_CASE("music words: a long first knob keeps a readable name and amount in the menu") {
    Studio f(true);
    if (!f.music) return;
    f.create();
    const std::string name = "A very long controlé name stretching across a keyboard";
    f.type("local k=knob('" + name +
           "',.25,0,1)\n"
           "instrument('Pane',sine(pitch)*k,{words={near={['" +
           name + "']=.3}}})");
    f.settle();
    f.click("music.word");
    f.frame();
    const auto entries = ui::menuItems(f.node("music.menu"));
    REQUIRE(entries.size() == 2);
    CHECK(entries[1].shortcut == "    A very long control… +0.3");
    f.choose("near");
    f.settle();
    CHECK(f.node("music.word").hint.name.find(name) != std::string::npos);
}
struct WordStudio : Studio {
    explicit WordStudio(bool small = false) : Studio(true, small) {}
    void pane() {
        create();
        click("music.examples");
        choose("Pane");
        settle();
    }
    void listen(float x, float y, bool inside = false) {
        const auto b = node("music.phrase").bounds();
        const ui::Point at{b.x + b.w * x, b.y + y};
        const auto which = static_cast<unsigned char>(inside ? 3 : 1);
        r().pointer({.type = ui::PointerEvent::Type::Down, .pos = at, .button = which});
        r().pointer({.type = ui::PointerEvent::Type::Up, .pos = at, .button = which});
        settle();
    }
    void say(const char* name) {
        click("music.note.word");
        choose(name);
        settle();
    }
};

TEST_CASE("music words: try a new vowel on B4 and change the whole chord in the draft") {
    WordStudio f;
    if (!f.music) return;
    f.pane();
    f.fill("music.ctrl.1.value", "0.17");
    f.r().key(SDLK_RETURN, 0);
    f.settle();
    const auto source = f.code().text();
    const auto draft = f.music->draftKey();
    const auto version = f.app->head().version;
    const auto start = source.find("[E4 B4]:q(frost)");
    REQUIRE(start != std::string::npos);
    f.listen(.6f, 30);
    CHECK(f.code().caret() == start);
    REQUIRE(f.node("music.note.words").visible);
    CHECK(f.text("music.note.word").find("B4") != std::string::npos);
    CHECK(f.text("music.note.word").find("frost") != std::string::npos);
    CHECK(f.text("music.word").find("Plain key") != std::string::npos);
    CHECK_FALSE(f.node("music.note.use").enabled);
    f.click("music.note.next");
    f.settle();
    CHECK(f.text("music.note.word").find("oh") != std::string::npos);
    CHECK(f.text("music.status").find("(oh)") != std::string::npos);
    CHECK(f.text("music.note.use") == "Use on 2 notes");
    f.click("music.note.previous");
    f.settle();
    CHECK_FALSE(f.node("music.note.use").enabled);
    f.say("ah");
    CHECK(f.code().text() == source);
    CHECK(f.music->draftKey() == draft);
    CHECK(f.app->head().version == version);
    REQUIRE(f.node("music.note.use").enabled);
    const auto hint = [&] {
        auto& strip = f.node("music.phrase");
        const auto b = strip.bounds();
        return strip.hintAt({b.x + b.w * .6f, b.y + 30}).name;
    };
    CHECK(hint().find("Trying (ah)") != std::string::npos);
    f.click("music.inside");
    f.settle();
    CHECK(f.text("music.trace.title").find("(ah)") != std::string::npos);
    f.click("music.inside");
    f.settle();
    CHECK(hint().find("Trying (ah)") != std::string::npos);
    CHECK(f.text("music.note.use") == "Use on 2 notes");
    gui::test::snapshot(f.r(), "music-word-chord.png");
    f.click("music.note.use");
    f.settle();
    auto after = source;
    after.replace(start + 9, 7, "(ah)");
    CHECK(f.code().text() == after);
    auto [first, last] = f.code().selection();
    CHECK(f.code().text().substr(first, last - first) == "(ah)");
    CHECK(f.text("music.ctrl.1.value") == "0.17");
    CHECK(f.text("music.note.word").find("ah") != std::string::npos);
    REQUIRE(f.node("music.note.words").visible);
    CHECK_FALSE(f.node("music.note.use").enabled);
    gui::test::snapshot(f.r(), "music-word-applied.png");
    for (int i = 0; i < 2; ++i) {
        f.r().key(SDLK_Z, ui::kCtrl);
        f.settle();
        CHECK(f.code().text() == source);
        CHECK(f.node("music.status").hint.name.find("(frost)") != std::string::npos);
        f.r().key(SDLK_Z, ui::kCtrl | ui::kShift);
        f.settle();
        CHECK(f.code().text() == after);
        CHECK(f.node("music.status").hint.name.find("(ah)") != std::string::npos);
    }
    CHECK(f.app->head().version == version);
    f.click("music.note.done");
    f.settle();
    CHECK_FALSE(f.node("music.note.words").visible);
    CHECK(f.node("music.cost").visible);
    f.click("music.write");
    f.settle();
    CHECK(f.item()["recipe"]["source"] == after);
}

TEST_CASE(
    "music words: inside a written note uses its own voice and preserves the keyboard choice") {
    WordStudio f(true);
    if (!f.music) return;
    f.create();
    const std::string source = R"lua(local g=knob("Grain",.1,0,1)
local bell=instrument("Bell",sine(pitch)*g,{words={ring={Grain=.15}}})
local pipe=instrument("Pipe",sine(pitch*2)*g,{words={oo={Grain=.2},air={Grain=-.04}}})
report("Size", 2)
play(bell,0,54,1)
play(pipe,phrase("1: r:h D5:h(oo)"))
)lua";
    f.type(source);
    f.settle();
    f.click("music.word.next");
    f.settle();
    REQUIRE(f.text("music.word").find("ring") != std::string::npos);
    f.listen(.7f, 30, true);
    REQUIRE(f.node("music.note.words").visible);
    CHECK(f.text("music.trace.title").find("(oo)") != std::string::npos);
    CHECK(f.text("music.note.word").find("D5") != std::string::npos);
    f.say("air");
    CHECK(f.text("music.trace.title").find("(air)") != std::string::npos);
    CHECK(f.text("music.word").find("ring") != std::string::npos);
    REQUIRE(f.node("music.note.use").enabled);
    CHECK(f.text("music.note.use") == "Use here");
    CHECK(f.node("music.note.done").bounds().right() <= f.node("music.inside").bounds().x);
    CHECK(f.node("music.report").bounds().right() <= f.node("music.phrase").bounds().right() + 1);
    gui::test::snapshot(f.r(), "music-word-inside.png");
    f.say("Without a word");
    CHECK(f.text("music.trace.title").find("(oo)") == std::string::npos);
    f.click("music.note.use");
    f.settle();
    auto plain = source;
    plain.erase(plain.find("(oo)"), 4);
    CHECK(f.code().text() == plain);
    CHECK(f.code().visible);
    f.say("oo");
    f.click("music.note.use");
    f.settle();
    CHECK(f.code().text() == source);
    CHECK(f.text("music.word").find("ring") != std::string::npos);
}

TEST_CASE("music words: generated notes and rhythm decisions get the audition without an edit") {
    WordStudio f;
    if (!f.music) return;
    f.create();
    const std::string start =
        "local x=knob('Air',.2,0,1)\n"
        "local v=instrument('Pipe',sine(pitch)*x,{words={sing={Air=.2}}})\n";
    for (const std::string notes : {"play(v,0,60,1)",
                                    "local p=phrase('1: C4:q r:*')\n"
                                    "if p[1].word then p[1].duration=.2 end play(v,p)"}) {
        f.type(start + notes);
        f.settle();
        f.listen(.1f, 67);
        REQUIRE(f.node("music.note.words").visible);
        f.say("sing");
        CHECK(f.node("music.status").hint.name.find("Audition only") != std::string::npos);
        CHECK(f.node("music.status").hint.name.find("(sing)") != std::string::npos);
        CHECK_FALSE(f.node("music.note.use").enabled);
        CHECK(f.code().text() == start + notes);
        gui::test::snapshot(f.r(), "music-word-computed.png");
    }
}

TEST_CASE("music words: replacing the note, source or song invalidates an offered change") {
    WordStudio f;
    if (!f.music) return;
    f.pane();
    const auto source = f.code().text();
    f.listen(.6f, 30);
    f.say("ah");
    REQUIRE(f.node("music.note.use").enabled);
    auto use = dynamic_cast<ui::Button&>(f.node("music.note.use")).onClick;
    SUBCASE("a different note") {
        f.listen(.36f, 44);
        use();
        CHECK(f.code().text() == source);
    }
    SUBCASE("another client edits the tempo before the next frame") {
        f.exec("tempo.set", json::parse(R"({"points":[{"beat":0,"bpm":80}]})").value());
        use();
        f.settle();
        CHECK(f.code().text() == source);
        CHECK_FALSE(f.node("music.note.use").enabled);
    }
    SUBCASE("text edited before the next preview arrives") {
        f.click("music.note.next");
        f.type(source + "\n-- my draft");
        f.settle();
        use();
        CHECK(f.code().text() == source + "\n-- my draft");
    }
    SUBCASE("another press overtakes the pending audition") {
        f.click("music.note.next");
        f.click("music.note.next");
        f.settle();
        REQUIRE(f.node("music.note.use").enabled);
        f.click("music.note.use");
        f.settle();
        CHECK(f.code().text().find("[E4 B4]:q(oh)") != std::string::npos);
    }
}

TEST_CASE("music words: keep touch when walking the keyboard") {
    WordStudio f;
    if (!f.music) return;
    f.pane();
    const auto b = f.node("music.keys").bounds();
    const auto at = ui::Point{b.x + b.w * .55f, b.y + b.h * .72f};
    f.r().pointer({.type = ui::PointerEvent::Type::Down, .pos = at, .button = 1});
    f.r().pointer({.type = ui::PointerEvent::Type::Up, .pos = at, .button = 1});
    f.settle();
    f.r().focus(&f.node("music.keys"));
    for (auto key : {SDLK_RIGHT, SDLK_LEFT, SDLK_RIGHT}) {
        f.r().key(key, 0);
        f.settle();
        CHECK(f.node("music.status").hint.name.find("Velocity 0.81") != std::string::npos);
    }
}
TEST_CASE("music words: walk a unison from the keyboard, try and restore its second sound") {
    WordStudio f;
    if (!f.music) return;
    f.create();
    const std::string score = R"lua(local air=knob("Air",0,0,1)
local v=instrument("Pipe",(sine(pitch)+air*noise())*decay(.25),{
   words={plain={},hiss={Air=.25},hush={Air=.1}}})
play(v,phrase([[
voice a ch 1
1: A4:w(plain)
voice b ch 1
1: A4:w(hiss)
]]))
)lua";
    f.type(score);
    f.settle();
    auto& strip = f.node("music.phrase");
    REQUIRE(strip.focusable);
    f.r().focus(&strip);
    const auto hear = [&](auto key, const char* word) {
        f.r().key(key, 0);
        f.settle();
        REQUIRE(f.r().focused() == &strip);
        REQUIRE(f.node("music.note.words").visible);
        CHECK(f.text("music.note.word").find(word) != std::string::npos);
        CHECK(f.code().text() == score);
    };
    hear(SDLK_RIGHT, "plain");
    CHECK(f.code().caret() == score.find("A4:w(plain)"));
    hear(SDLK_RIGHT, "hiss");
    CHECK(f.code().caret() == score.find("A4:w(hiss)"));
    hear(SDLK_UP, "hush");
    CHECK(f.node("music.note.use").enabled);
    gui::test::snapshot(f.r(), "music-word-twins.png");
    hear(SDLK_SPACE, "hiss");
    CHECK_FALSE(f.node("music.note.use").enabled);
    hear(SDLK_LEFT, "plain");
    hear(SDLK_RIGHT, "hiss");
    hear(SDLK_UP, "hush");
    hear(SDLK_UP, "plain");
    CHECK_FALSE(f.node("music.note.use").enabled);
    CHECK(f.text("music.note.use") == "Audition only");
    CHECK(f.node("music.status").hint.name.find("remove notes") != std::string::npos);
}
TEST_CASE("music words: a refused word leaves the written note available for inspection") {
    WordStudio f;
    if (!f.music) return;
    f.create();
    const std::string score =
        "local lip=knob('Lip',.2,0,1)\n"
        "local v=instrument('Pane',sine(pitch)*lip*decay(.2),{words={plain={},mm={Lip=.25}}})\n"
        "play(v,phrase('1: C4:w(plain)'),{turn={Lip=.1}})";
    f.type(score);
    f.settle();
    f.listen(.2f, 67);
    f.say("mm");
    CHECK(f.text("music.status").find("Lip") != std::string::npos);
    CHECK(f.text("music.note.word").find("plain") != std::string::npos);
    CHECK(f.text("music.note.use") == "Use here");
    CHECK_FALSE(f.node("music.note.use").enabled);
    f.click("music.inside");
    f.settle();
    CHECK(f.text("music.trace.title").find("(plain)") != std::string::npos);
    CHECK(f.code().text() == score);
}

TEST_CASE("music words: interrupted comparisons belong only to their jobs") {
    WordStudio f;
    if (!f.music) return;
    f.pane();
    const auto source = f.code().text();
    f.listen(.6f, 30);
    f.click("music.note.word");
    f.choose("ah");
    REQUIRE_FALSE(f.music->jobId().empty());
    SUBCASE("stop") { f.click("music.preview"); }
    SUBCASE("leave to see the other scores") {
        f.click("music.scores");
        f.frame();
        f.r().key(SDLK_ESCAPE, 0);
    }
    SUBCASE("done before the device takes it") {
        f.click("music.note.done");
        f.settle();
        CHECK_FALSE(f.node("music.note.words").visible);
        CHECK(f.app->auditionStatus().path.empty());
        CHECK(f.text("music.status").find("Dry note") == std::string::npos);
        return;
    }
    SUBCASE("done before the editor polls the device") {
        f.exec("job.wait", Value::object({{"job", f.music->jobId()}}));
        f.click("music.note.done");
        f.settle();
        CHECK_FALSE(f.node("music.note.words").visible);
        CHECK(f.app->auditionStatus().path.empty());
        return;
    }
    SUBCASE("try the word after ah without waiting for ah") {
        f.click("music.note.next");
        f.settle();
    }
    f.settle();
    CHECK(f.text("music.status").find("Rendering preview") == std::string::npos);
    CHECK(f.text("music.note.word").find("frost") != std::string::npos);
    CHECK(f.text("music.note.use") == "Use here");
    CHECK_FALSE(f.node("music.note.use").enabled);
    CHECK(f.code().text() == source);
}

TEST_CASE(
    "music words: the reason a word needs hand editing stays with it after hearing the song") {
    WordStudio f;
    if (!f.music) return;
    f.create();
    f.type("local v=instrument('Pipe',sine(pitch),{words={ping={}}})\nplay(v,0,60,1)");
    f.settle();
    f.listen(.1f, 67);
    f.say("ping");
    const auto reason = f.node("music.note.use").hint.name;
    CHECK(reason.find("spelling") != std::string::npos);
    f.click("music.preview");
    f.settle();
    if (f.text("music.status").find("Full score") == std::string::npos) {
        f.click("music.preview");
        f.settle();
    }
    CHECK(f.node("music.status").hint.name.find("Full score") != std::string::npos);
    CHECK(f.node("music.note.use").hint.name == reason);
    CHECK(f.text("music.note.use") == "Audition only");
}

TEST_CASE("music words: reopening a publishing draft does not revive the trial") {
    WordStudio f;
    if (!f.music) return;
    f.pane();
    f.listen(.6f, 30);
    f.say("ah");
    REQUIRE(f.node("music.note.use").enabled);
    f.click("music.write");
    f.panel->close();
    f.actions->invoke("ui.music.resume");
    f.settle();
    if (f.node("music.note.words").visible) {
        CHECK(f.text("music.note.word").find("frost") != std::string::npos);
        CHECK(f.text("music.note.use") == "Use here");
    }
    CHECK(f.code().text().find("[E4 B4]:q(frost)") != std::string::npos);
}
TEST_CASE("music hold: compare the same soft key and word from a tap through a long release") {
    Studio f(true, true);
    if (!f.music) return;
    f.create();
    f.type(R"(local lift=knob("Lift",.35,0,1)
instrument("Bow",lift*sine(pitch)*adsr(.02,.1,.8,.25),
           {words={sing={Lift=.2}}}))");
    f.settle();
    const auto source = f.code().text();
    const auto draft = f.music->draftKey();
    const auto version = f.app->head().version;
    const auto keys = f.node("music.keys").bounds();
    CHECK(f.node("music.live").bounds().x > f.node("music.hold").bounds().right());
    CHECK(f.text("music.hold") == "Hold 0.35 s");
    const ui::Point at{keys.x + keys.w * .55f, keys.y + keys.h * .72f};
    f.r().pointer({.type = ui::PointerEvent::Type::Down, .pos = at, .button = 1});
    f.r().pointer({.type = ui::PointerEvent::Type::Up, .pos = at, .button = 1});
    f.settle();
    f.click("music.word.next");
    f.settle();
    REQUIRE(f.app->auditionStatus().seconds == doctest::Approx(.6));
    // In-memory auditions get a fresh ticket every time, even for identical sound.
    const auto level = [&] {
        f.manualBackend->run(30);
        f.app->tick();
        f.frame();
        const auto end = f.manualBackend->cycles() * 256;
        const auto& samples = f.manualBackend->capture().channels[0];
        float peak = 0;
        for (auto i = end - 1024; i < end; ++i) peak = std::max(peak, std::abs(samples[i]));
        return static_cast<double>(peak);
    };
    const auto original = level();
    REQUIRE(original > .01);
    f.click("music.inside");
    f.settle();
    CHECK_FALSE(f.node("music.phrase").visible);
    CHECK(f.node("music.trace.rows").bounds().h > 180);
    f.click("music.hold");
    f.frame();
    {
        const auto list = ui::menuItems(f.node("music.menu"));
        REQUIRE(list.size() == 7);
        CHECK(list[2].checked);
        CHECK(list[2].label == "0.35 s");
    }
    f.r().key(SDLK_END, 0);
    f.r().key(SDLK_UP, 0);
    f.r().key(SDLK_RETURN, 0);
    f.settle();
    CHECK(f.text("music.hold") == "Hold 5 s");
    CHECK(f.app->auditionStatus().seconds == doctest::Approx(5.25));
    CHECK(f.text("music.trace.title").find("5.25 s") != std::string::npos);
    CHECK(f.text("music.status").find("C4    Velocity 0.81") != std::string::npos);
    CHECK(f.text("music.status").find("(sing)") != std::string::npos);
    CHECK(level() == doctest::Approx(original).epsilon(.001));
    gui::test::snapshot(f.r(), "music-hold.png");
    f.click("music.preview");  // Stop, then Try key.
    f.frame();
    f.click("music.preview");
    f.settle();
    CHECK(f.app->auditionStatus().seconds == doctest::Approx(5.25));
    CHECK(level() == doctest::Approx(original).epsilon(.001));
    f.click("music.hold");
    f.choose("8 s");
    f.click("music.hold");
    f.choose("0.05 s");
    f.settle();
    CHECK(f.app->auditionStatus().seconds == doctest::Approx(.3));
    CHECK(f.text("music.trace.title").find("300 ms") != std::string::npos);
    f.click("music.hold");
    f.choose("0.35 s");
    f.settle();
    CHECK(level() == doctest::Approx(original).epsilon(.001));
    CHECK(f.music->draftKey() == draft);
    CHECK(f.code().text() == source);
    CHECK(f.app->head().version == version);
}

TEST_CASE("music hold: a written chord keeps its timing and a pending word edit") {
    WordStudio f;
    if (!f.music) return;
    f.pane();
    const auto source = f.code().text();
    f.listen(.6f, 30, true);
    f.say("oh");
    REQUIRE(f.node("music.note.use").enabled);
    const auto offered = f.app->auditionStatus().path;
    const auto title = f.text("music.trace.title");
    const auto duration = f.app->auditionStatus().seconds;
    REQUIRE(duration < 2);
    f.click("music.hold");
    f.choose("5 s");
    f.settle();
    CHECK(f.text("music.hold") == "Hold 5 s");
    CHECK(f.app->auditionStatus().path == offered);
    CHECK(f.text("music.trace.title") == title);
    REQUIRE(f.node("music.note.use").enabled);
    CHECK(f.code().text() == source);
    f.click("music.note.use");
    f.settle();
    CHECK(f.code().text().find("[E4 B4]:q(oh)") != std::string::npos);
    f.listen(.6f, 30);
    CHECK(f.app->auditionStatus().seconds == duration);
    f.r().focus(&f.node("music.keys"));
    f.r().key(SDLK_SPACE, 0);
    f.settle();
    CHECK(f.app->auditionStatus().seconds >= 5);
}
TEST_CASE("music files: open a portable instrument from File or a drop into its own score") {
    Studio f(true);
    if (!f.music) return;
    // The recipient already has a recorded part. The new draft must be free
    // to use it but must not be an unwitting rewrite of it.
    const auto file = f.dir / "Blue glass.INSTRUMENT";
    f.exec("music.write", Value::object({{"source", "emit(sine(400),0,.5)"}, {"new_track", true}}));
    f.exec("music.instrument", Value::object({{"source", "instrument('Glass',sample(t))"},
                                              {"input", "it_1"},
                                              {"target", "file"},
                                              {"path", file.string()}}));
    const auto version = f.app->head().version;
    const auto old = f.app->head().items;
    f.music->range = [] { return std::pair{8., 6.}; };
    SUBCASE("File with no Music window") {
        f.music->chooseInstrument = [&](std::string name, auto done) {
            CHECK(name.empty());
            done(file.string());
        };
        f.actions->invoke("ui.music.open_instrument");
    }
    SUBCASE("a drop over an open score") {
        REQUIRE(f.music->open("it_1"));
        f.settle();
        REQUIRE(f.music->dropInstrument({file}));
    }
    REQUIRE(f.panel->isOpen());
    f.settle();
    CHECK(f.music->draftKey().empty());
    CHECK(f.text("music.target") == "New track…");
    CHECK(f.text("music.length") == "6");
    CHECK(f.text("music.material") == "Instrument file…");
    CHECK(f.text("music.inside") == "Inside key");
    CHECK(f.node("music.add-phrase").visible);
    CHECK(f.node("music.live").enabled);
    f.click("music.preview");
    f.settle();
    CHECK(f.app->auditionStatus().seconds > .3);
    CHECK(f.app->head().version == version);
    CHECK(f.app->head().fx.empty());
    f.click("music.add-phrase");
    f.settle();
    f.click("music.write");
    f.settle();
    CHECK(f.app->head().items.size() == 2);
    CHECK(f.app->head().takes.size() == 2);
    for (const auto& e : old) CHECK(f.app->head().items.find(e.id) == e.value.get());
    f.exec("history.undo");
    CHECK(f.app->head().version == version);
}

TEST_CASE("music files: check a drop before risking a draft and refuse mixed drops") {
    Studio f;
    if (!f.music) return;
    const auto file = f.dir / "Songbird.instrument";
    f.exec("music.instrument", Value::object({{"source", "instrument('Songbird',sine(pitch))"},
                                              {"target", "file"},
                                              {"path", file.string()}}));
    const auto version = f.app->head().version;
    f.create();
    const auto original = f.code().text();
    const std::string saved = "emit(sine(321),0,1)";
    f.type(saved);
    f.settle();
    auto draft = f.music->draftKey();
    REQUIRE_FALSE(draft.empty());
    std::string error;
    f.actions->onError = [&](std::string text) { error = std::move(text); };
    CHECK_FALSE(f.music->dropInstrument({}));
    CHECK_FALSE(f.music->dropInstrument({f.dir / "voice.wav"}));
    CHECK(f.music->dropInstrument({f.dir / "voice.wav", file}));
    CHECK(error.find("one instrument") != std::string::npos);
    CHECK(f.music->jobId().empty());
    CHECK(f.music->dropInstrument({f.dir / "missing.instrument"}));
    f.settle();
    CHECK_FALSE(f.r().find("music.confirm"));
    CHECK(f.code().text() == saved);
    CHECK(f.music->dropInstrument({file}));
    f.settle();
    REQUIRE(f.r().find("music.confirm"));
    SUBCASE("keep") {
        f.click("music.keep");
        f.settle();
        CHECK(f.code().text() == saved);
        CHECK(f.music->draftKey() == draft);
        f.r().focus(&f.code());
        f.r().key(SDLK_Z, ui::kCtrl);
        f.settle();
        CHECK(f.code().text() == original);
    }
    SUBCASE("accept") {
        f.click("music.discard");
        f.settle();
        CHECK(f.code().text().find("Songbird") != std::string::npos);
        CHECK(f.music->draftKey().empty());
    }
    SUBCASE("the song changes before confirmation") {
        f.exec("project.new");
        f.click("music.discard");
        f.settle();
        CHECK(f.code().text() == saved);
        CHECK(f.music->draftKey() == draft);
        return;
    }
    CHECK(f.app->head().version == version);
}

TEST_CASE("music files: a cancelled or late answer to the File dialog cannot start an import") {
    Studio f;
    if (!f.music) return;
    gui::MusicEditor::InstrumentPath answer;
    f.music->chooseInstrument = [&](std::string, auto done) { answer = std::move(done); };
    f.actions->invoke("ui.music.open_instrument");
    REQUIRE(answer);
    answer({});
    CHECK_FALSE(f.panel->isOpen());
    f.actions->invoke("ui.music.open_instrument");
    SUBCASE("the project was replaced") {
        f.exec("project.new");
        answer((f.dir / "orphan.instrument").string());
        CHECK_FALSE(f.panel->isOpen());
    }
    SUBCASE("the musician started a new draft") {
        f.create();
        f.type("note(0,60,1)");
        f.settle();
        answer((f.dir / "orphan.instrument").string());
        CHECK(f.code().text() == "note(0,60,1)");
    }
    CHECK(f.music->jobId().empty());
}

const std::string stageTune = R"lua(local colour=knob("Colour",.42,0,1)
local bow=sine(pitch)
local voice=lowpass(bow,500+colour*2400,2.2)*adsr(.01,0,.8,.12)
local a=instrument("String",voice,{words={open={Colour=.2}}})
local b=instrument("Echo",voice*.3)
play(a,phrase([[1: C4:q(open) E4:q G4:h]]))
play(b,2,"C3",1))lua";

struct InsideStudio : Studio {
    explicit InsideStudio(bool small = false, bool audio = true) : Studio(audio, small) {}
    void inspect(std::string source = stageTune) {
        create();
        type(source);
        settle();
        REQUIRE(node("music.inside").visible);
        click("music.inside");
        settle();
        REQUIRE(node("music.trace").visible);
    }
    void compare() {
        click("music.trace.change");
        frame();
        REQUIRE(node("music.trace.choices").visible);
        CHECK_FALSE(node("music.trace.use").enabled);
    }
    void bandpass() {
        click("music.trace.option.1");
        settle();
        INFO(diagnostic("music.status"));
        REQUIRE(node("music.trace.use").enabled);
    }
    void reach(std::string_view name) {
        r().focus(&node("music.trace.rows"));
        r().key(SDLK_HOME, 0);
        for (int i = 0; i < 20 && !text("music.trace.rows").starts_with(name); ++i)
            r().key(SDLK_DOWN, 0);
        REQUIRE(text("music.trace.rows").starts_with(name));
        frame();
    }
};

TEST_CASE("music stage: hear a filter change shared by two instruments and keep it in the draft") {
    InsideStudio f;
    if (!f.music) return;
    f.inspect();
    const auto head = f.app->head().version;
    const auto draft = f.music->draftKey();
    const auto before = f.text("music.trace.rows");
    REQUIRE(before.starts_with("Low-pass"));
    CHECK(f.text("music.trace.change") == "Try filter…");
    f.compare();
    CHECK(f.text("music.trace.option.0") == "Low-pass");
    CHECK(f.text("music.trace.option.1") == "Band-pass");
    CHECK(f.text("music.trace.option.2") == "High-pass");
    CHECK_FALSE(f.node("music.trace.option.3").visible);
    f.bandpass();
    CHECK(f.app->auditionStatus().playing);
    CHECK(f.text("music.trace.rows").starts_with("Band-pass"));
    CHECK(f.text("music.trace.info").find("4 notes") != std::string::npos);
    CHECK(f.text("music.trace.info").find("2 instruments") != std::string::npos);
    CHECK(f.text("music.trace.info").find("Echo, String") != std::string::npos);
    CHECK(f.text("music.trace.title").find("C4") != std::string::npos);
    CHECK(f.text("music.trace.title").find("(open)") != std::string::npos);
    CHECK(f.node("music.status").hint.name.find("bandpass") != std::string::npos);
    CHECK(f.text("music.status").find("Peak") != std::string::npos);
    gui::test::snapshot(f.r(), "music-stage-filter.png");
    f.click("music.trace.option.2");
    f.settle();
    CHECK(f.text("music.trace.rows").starts_with("High-pass"));
    CHECK(f.text("music.trace.info").find("Low-pass → High-pass") != std::string::npos);
    f.r().key(SDLK_D, 0);
    f.settle();
    CHECK_FALSE(f.node("music.trace.use").enabled);
    CHECK(f.text("music.trace.rows") == before);
    f.bandpass();
    CHECK(f.code().text() == stageTune);
    CHECK(f.app->head().version == head);
    CHECK(f.music->draftKey() == draft);
    f.click("music.trace.use");
    f.settle();
    REQUIRE(f.code().visible);
    auto after = stageTune;
    after.replace(after.find("lowpass"), 7, "bandpass");
    CHECK(f.code().text() == after);
    auto [start, end] = f.code().selection();
    CHECK(f.code().text().substr(start, end - start) == "bandpass");
    CHECK(f.music->draftKey() != draft);
    CHECK(f.r().focused() == &f.code());
    gui::test::snapshot(f.r(), "music-stage-used.png");
    for (int i = 0; i < 2; ++i) {
        f.r().key(SDLK_Z, ui::kCtrl);
        f.settle();
        CHECK(f.code().text() == stageTune);
        f.r().key(SDLK_Z, ui::kCtrl | ui::kShift);
        f.settle();
        CHECK(f.code().text() == after);
    }
    CHECK(f.app->head().version == head);
    f.click("music.inside");
    f.settle();
    CHECK(f.text("music.trace.rows").starts_with("Band-pass"));
}

TEST_CASE("music stage: compare waves from the small window with the keyboard alone") {
    InsideStudio f(true);
    if (!f.music) return;
    f.inspect();
    f.reach("Sine");
    CHECK(f.text("music.trace.change") == "Try wave…");
    f.r().key(SDLK_F, 0);
    f.frame();
    REQUIRE(f.node("music.trace.choices").visible);
    auto line = f.node("music.trace.choices").bounds();
    for (const auto* id : {"option.0", "option.1", "option.2", "option.3", "use", "back"}) {
        auto box = f.node(std::string("music.trace.") + id).bounds();
        CHECK(box.x >= line.x);
        CHECK(box.right() <= line.right() + 1);
        CHECK(box.w > 55);
    }
    f.r().key(SDLK_LEFT, 0);
    f.settle();
    CHECK(f.text("music.trace.info").find("Sine → Square") != std::string::npos);
    gui::test::snapshot(f.r(), "music-stage-wave.png");
    f.r().key(SDLK_ESCAPE, 0);
    f.frame();
    CHECK_FALSE(f.node("music.trace.choices").visible);
    CHECK(f.node("music.trace").visible);
    CHECK(f.code().text() == stageTune);
    f.r().key(SDLK_F, 0);
    f.r().key(SDLK_RIGHT, 0);
    f.settle();
    REQUIRE(f.node("music.trace.use").enabled);
    f.r().key(SDLK_RETURN, 0);
    f.settle();
    CHECK(f.code().text().find("triangle(pitch)") != std::string::npos);
    CHECK(f.code().text().find("lowpass(bow") != std::string::npos);
}

TEST_CASE("music stage: a loop that builds several filters is left alone") {
    InsideStudio f;
    if (!f.music) return;
    std::string src = "for i=1,2 do emit(lowpass(sine(i*150),500),i,.5) end";
    f.inspect(src);
    f.compare();
    f.click("music.trace.option.1");
    f.settle();
    CHECK_FALSE(f.node("music.trace.use").enabled);
    CHECK(f.text("music.trace.info").find("also change") != std::string::npos);
    CHECK(f.code().text() == src);
    f.click("music.trace.back");
    f.frame();
    CHECK(f.r().focused() == &f.node("music.trace.rows"));
    f.click("music.trace.dry");
    f.settle();
    CHECK(f.app->auditionStatus().playing);
}

TEST_CASE("music stage: a comparison never outlives its address or the job that replaced it") {
    InsideStudio f;
    if (!f.music) return;
    f.inspect();
    f.compare();
    f.bandpass();
    auto use = dynamic_cast<ui::Button&>(f.node("music.trace.use")).onClick;
    SUBCASE("another row") {
        f.r().key(SDLK_UP, 0);
        f.frame();
        CHECK_FALSE(f.node("music.trace.choices").visible);
    }
    SUBCASE("tempo change before a frame") {
        f.exec("tempo.set", requireValue(json::parse(R"({"points":[{"beat":0,"bpm":80}]})")));
    }
    SUBCASE("code") {
        f.click("music.inside");
        f.frame();
        CHECK(f.code().visible);
    }
    SUBCASE("leave during the next comparison") {
        f.click("music.trace.option.2");
        auto job = f.music->jobId();
        REQUIRE_FALSE(job.empty());
        CHECK_FALSE(f.node("music.trace.use").enabled);
        f.r().key(SDLK_ESCAPE, 0);
        f.settle();
        CHECK_FALSE(f.dispatcher->jobs().status(job));
        CHECK_FALSE(f.app->auditionStatus().playing);
    }
    SUBCASE("stop while the new choice is rendering") {
        f.click("music.trace.option.2");
        REQUIRE_FALSE(f.music->jobId().empty());
        f.click("music.preview");
        f.settle();
        CHECK_FALSE(f.node("music.trace.use").enabled);
    }
    SUBCASE("a newer comparison wins even before the first poll") {
        f.click("music.trace.option.2");
        f.click("music.trace.option.0");
        f.settle();
        CHECK_FALSE(f.node("music.trace.use").enabled);
        CHECK(f.text("music.trace.info").find("As written") != std::string::npos);
    }
    use();
    f.settle();
    CHECK(f.code().text() == stageTune);
}

TEST_CASE(
    "music stage: a changed wave reaches just this track with the same touch, hold and knob") {
    if (!std::filesystem::exists(kVoicePlayer)) return;
    VoiceStudio f(true);
    if (!f.music) return;
    auto fx = f.addVoice()["fx"], other = f.addVoice()["fx"];
    f.setRing(fx, .42);
    auto initial = f.read(fx), twin = f.read(other);
    const auto version = f.app->head().version;
    f.openVoice(fx);
    auto keys = f.node("music.keys").bounds();
    const ui::Point at{keys.x + keys.w * .55f, keys.y + keys.h * .72f};
    f.r().pointer({.type = ui::PointerEvent::Type::Down, .pos = at, .button = 1});
    f.r().pointer({.type = ui::PointerEvent::Type::Up, .pos = at, .button = 1});
    f.settle();
    f.click("music.hold");
    f.choose("2 s");
    f.settle();
    f.click("music.inside");
    f.settle();
    REQUIRE(f.text("music.trace.rows").starts_with("Sine"));
    f.click("music.trace.change");
    f.frame();
    f.click("music.trace.option.1");
    f.settle();
    REQUIRE(f.node("music.trace.use").enabled);
    CHECK(f.text("music.trace.info").find("Glass") != std::string::npos);
    CHECK(f.text("music.trace.info").find("0 notes") == std::string::npos);
    CHECK(f.app->auditionStatus().seconds == doctest::Approx(2.002));  // 2 ms release
    CHECK(f.node("music.status").hint.name.find("Velocity 0.81") != std::string::npos);
    auto sound = [&] {
        f.manualBackend->run(33);
        f.app->tick();
        f.frame();
        const auto end = f.manualBackend->cycles() * 256;
        const auto& samples = f.manualBackend->capture().channels[0];
        return std::vector<float>(samples.begin() + end - 1024, samples.begin() + end);
    };
    auto tried = sound();
    CHECK(*std::max_element(tried.begin(), tried.end()) > .01f);
    gui::test::snapshot(f.r(), "music-stage-player.png");
    f.click("music.trace.use");
    f.settle();
    CHECK(f.code().text().find("triangle(pitch)") != std::string::npos);
    CHECK(f.music->draftKey() != "");
    CHECK(f.text("music.ctrl.1.value") == "0.42");
    CHECK(f.read(fx) == initial);
    CHECK(f.app->head().version == version);
    f.click("music.preview");
    f.settle();
    CHECK(f.app->auditionStatus().seconds == doctest::Approx(2.002));  // 2 ms release
    CHECK(f.node("music.status").hint.name.find("Velocity 0.81") != std::string::npos);
    const auto applied = sound();
    float difference = 0;
    for (std::size_t i = 0; i < tried.size(); ++i)
        difference = std::max(difference, std::abs(applied[i] - tried[i]));
    CHECK(difference < 2.e-7f);  // compare at the device, including the running mixer

    f.click("music.write");
    f.settle();
    CHECK(f.app->head().version == version + 1);
    auto saved = f.read(fx);
    CHECK(saved["source"].asString() == f.code().text());
    CHECK(saved["fx_hash"] != initial["fx_hash"]);
    CHECK(saved["controls"] == initial["controls"]);
    CHECK(f.read(other) == twin);
    f.exec("history.undo");
    CHECK(f.read(fx) == initial);
}

TEST_CASE("music stage: changing a filter during a word audition only writes the filter") {
    InsideStudio f;
    if (!f.music) return;
    auto source = stageTune;
    source.replace(source.find("open={Colour=.2}"), std::string_view("open={Colour=.2}").size(),
                   "open={Colour=.2},shut={Colour=-.2}");
    f.inspect(source);
    f.click("music.note.next");
    f.settle();
    REQUIRE(f.text("music.trace.title").find("(shut)") != std::string::npos);
    REQUIRE(f.node("music.note.use").enabled);
    f.compare();
    f.bandpass();
    CHECK(f.text("music.trace.info").find("Sound only") != std::string::npos);
    CHECK(f.node("music.status").hint.name.find("(shut)") != std::string::npos);
    SUBCASE("return to the word comparison") {
        f.click("music.trace.back");
        f.settle();
        REQUIRE(f.node("music.note.use").enabled);
        f.click("music.note.use");
        source.replace(source.find("(open)"), 6, "(shut)");
    }
    SUBCASE("apply the sound") {
        f.click("music.trace.use");
        source.replace(source.find("lowpass"), 7, "bandpass");
    }
    f.settle();
    CHECK(f.code().text() == source);
}

TEST_CASE("music stage: with audio off the inspector never offers an unheard edit") {
    InsideStudio f(true, false);
    if (!f.music) return;
    f.inspect();
    f.compare();
    f.click("music.trace.option.1");
    f.settle();
    CHECK_FALSE(f.node("music.trace.use").enabled);
    CHECK(f.text("music.trace.info").find("Preparing") == std::string::npos);
    CHECK(f.code().text() == stageTune);
}

TEST_CASE(
    "music stage: close up the same three cycles during a trial without restarting the note") {
    for (bool small : {true, false}) {
        CAPTURE(small);
        InsideStudio f(small);
        if (!f.music) return;
        f.inspect();
        const auto key = f.music->draftKey();
        const auto head = f.app->head().version;
        f.reach("Sine");
        CHECK(f.text("music.trace.zoom") == "Zoom");
        f.click("music.trace.zoom");
        f.settle();
        CHECK(f.text("music.trace.zoom") == "Full note");
        const auto read = f.text("music.trace.rows");
        INFO(read);
        CHECK(read.starts_with("Sine"));
        CHECK(read.find("150 ms") != std::string::npos);
        if (!small) gui::test::snapshot(f.r(), "music-stage-sine.png");
        f.compare();
        f.click("music.trace.option.3");
        f.settle();
        REQUIRE(f.app->auditionStatus().playing);
        REQUIRE(f.node("music.trace.use").enabled);
        CHECK(f.text("music.trace.rows").starts_with("Square"));
        CHECK(f.text("music.trace.rows").find("150 ms") != std::string::npos);
        const auto scope = f.text("music.trace.info");
        if (small) gui::test::snapshot(f.r(), "music-stage-square.png");

        f.r().key(SDLK_RIGHTBRACKET, 0);
        f.settle();
        CHECK(f.app->auditionStatus().playing);
        const auto later = f.text("music.trace.rows");
        CHECK(later.starts_with("Square"));
        CHECK(later.find("161.") != std::string::npos);
        CHECK(f.text("music.trace.info") == scope);
        CHECK(f.node("music.trace.use").enabled);
        f.r().key(SDLK_LEFTBRACKET, 0);
        f.settle();
        CHECK(f.text("music.trace.rows").find("150 ms") != std::string::npos);

        // Zoom and audition can complete in either order.
        f.r().key(SDLK_Z, 0);
        f.r().key(SDLK_D, 0);
        f.settle();
        CHECK(f.text("music.trace.zoom") == "Zoom");
        CHECK_FALSE(f.node("music.trace.use").enabled);
        f.r().key(SDLK_RIGHT, 0);
        f.r().key(SDLK_Z, 0);
        f.settle();
        CHECK(f.text("music.trace.rows").starts_with("Triangle"));
        CHECK(f.text("music.trace.zoom") == "Full note");
        f.r().key(SDLK_D, 0);
        f.settle();
        CHECK(f.text("music.trace.rows").starts_with("Sine"));
        f.r().key(SDLK_Z, 0);
        f.r().key(SDLK_Z, 0);
        f.r().key(SDLK_LEFT, 0);
        f.settle();
        CHECK(f.music->draftKey() == key);
        CHECK(f.app->head().version == head);
        REQUIRE(f.text("music.trace.rows").starts_with("Square"));
        f.click("music.trace.use");
        f.settle();
        CHECK(f.code().text().find("square(pitch)") != std::string::npos);
        f.r().key(SDLK_Z, ui::kCtrl);
        f.settle();
        CHECK(f.code().text() == stageTune);
        CHECK(f.app->head().version == head);
    }
}

TEST_CASE("music stage: click anywhere on the ruler and keep that moment across the two paths") {
    InsideStudio f(true, false);
    if (!f.music) return;
    f.inspect("play(sine(pitch)*decay(.1),0,69,2)");
    f.reach("Sine");
    const auto b = f.node("music.trace.rows").bounds();
    const auto x = b.x + 195 + (b.w - 195 - 83) * .75f;
    const ui::Point point{x, b.y + 9};
    f.r().pointer({.type = ui::PointerEvent::Type::Down, .pos = point, .button = 1});
    f.r().pointer({.type = ui::PointerEvent::Type::Up, .pos = point, .button = 1});
    f.r().pointer({.type = ui::PointerEvent::Type::Move, .pos = {b.x + 10, b.y + 9}});
    f.settle();
    CHECK(f.text("music.trace.zoom") == "Full note");
    const auto read = f.text("music.trace.rows");
    INFO(read);
    CHECK(read.find("750 ms") != std::string::npos);
    f.click("music.trace.detail");
    f.settle();
    CHECK(f.text("music.trace.zoom") == "Full note");
    CHECK(f.text("music.trace.rows") == read);
    f.click("music.trace.zoom");
    f.settle();
    CHECK(f.text("music.trace.zoom") == "Zoom");
    CHECK(f.text("music.trace.rows").find("0 ms") != std::string::npos);
    CHECK_FALSE(f.app->auditionStatus().playing);
}
TEST_CASE("music wiring: follow the cutoff past a page of arithmetic and come back to the trial") {
    for (bool small : {false, true}) {
        CAPTURE(small);
        InsideStudio f(small);
        if (!f.music) return;
        const std::string source = R"lua(local bite = knob("Bite", .4, 0, 1)
local stroke = knob("Stroke", .6, .1, 1)
local colour = 420 + 2900*bite + 100*sine(stroke)
local string = square(pitch)
for i=1,83 do string=string*.998 end
local body = lowpass(string, colour, .8)
play((body + .06*string)*adsr(.005,0,1,.08),0,60,.75))lua";
        f.inspect(source);
        REQUIRE(f.text("music.trace.rows").starts_with("Low-pass"));
        const auto draft = f.music->draftKey();
        auto before = f.app->head().version;
        f.click("music.trace.zoom");
        f.settle();
        f.click("music.trace.wires");
        f.frame();
        REQUIRE(f.text("music.trace.wires") == "List");
        CHECK_FALSE(f.node("music.trace.previous").enabled);
        f.r().key(SDLK_LEFT, 0);
        f.r().key(SDLK_DOWN, 0);
        f.frame();
        INFO(f.diagnostic("music.trace.rows"));
        CHECK(f.text("music.trace.rows").find("Cutoff") != std::string::npos);
        CHECK(f.text("music.trace.rows").find("Bite · Stroke") != std::string::npos);
        // At 150 ms the .6 Hz oscillator has raised the cutoff by 53.6 Hz.
        CHECK(f.text("music.trace.rows").find("1634 Hz") != std::string::npos);
        gui::test::snapshot(f.r(), small ? "music-wires-small.png" : "music-wires.png");
        f.r().key(SDLK_RETURN, 0);
        f.settle();
        REQUIRE(f.text("music.trace.rows").starts_with("Sum"));
        CHECK(f.text("music.trace.zoom") == "Full note");
        CHECK(f.node("music.trace.previous").enabled);
        f.r().key(SDLK_RIGHT, 0);
        CHECK(f.text("music.trace.rows").find("Low-pass") != std::string::npos);
        f.r().key(SDLK_RETURN, 0);
        f.settle();
        CHECK(f.text("music.trace.rows").starts_with("Low-pass"));
        f.r().key(SDLK_BACKSPACE, 0);
        f.settle();
        CHECK(f.text("music.trace.rows").starts_with("Sum"));
        f.click("music.trace.previous");
        f.settle();
        CHECK(f.text("music.trace.rows").starts_with("Low-pass"));
        CHECK_FALSE(f.node("music.trace.previous").enabled);
        CHECK_FALSE(f.app->auditionStatus().playing);
        f.compare();
        f.bandpass();
        CHECK(f.text("music.trace.rows").starts_with("Band-pass"));
        f.r().key(SDLK_W, 0);
        f.frame();
        CHECK(f.text("music.trace.wires") == "Wires");
        CHECK(f.node("music.trace.use").enabled);
        f.r().key(SDLK_W, 0);
        f.frame();
        REQUIRE(f.text("music.trace.wires") == "List");
        CHECK(f.text("music.trace.rows").starts_with("Band-pass"));

        // Click a trial's cutoff. The map must follow its original wire.
        const auto b = f.node("music.trace.rows").bounds();
        const ui::Point p{b.x + 72, b.y + b.h * .5f + 8};
        f.r().pointer({.type = ui::PointerEvent::Type::Down, .pos = p, .button = 1});
        f.r().pointer({.type = ui::PointerEvent::Type::Up, .pos = p, .button = 1});
        f.settle();
        CHECK_FALSE(f.node("music.trace.choices").visible);
        CHECK(f.text("music.trace.rows").starts_with("Sum"));
        f.r().key(SDLK_BACKSPACE, 0);
        f.settle();
        CHECK(f.text("music.trace.rows").starts_with("Low-pass"));
        f.r().key(SDLK_ESCAPE, 0);
        f.frame();
        CHECK(f.text("music.trace.wires") == "Wires");
        CHECK(f.text("music.trace.rows").starts_with("Low-pass"));
        CHECK(f.node("music.trace.prev").enabled);
        CHECK(f.code().text() == source);
        CHECK(f.music->draftKey() == draft);
        CHECK(f.app->head().version == before);
    }
}

TEST_CASE("music wiring: distinguish the channels and follow the last use of a shared signal") {
    InsideStudio f(true, false);
    if (!f.music) return;
    f.inspect(R"lua(local left=knob("Rise",.25,0,1)
local right=knob("Lean",.5,0,1)
local pair=300+stereo(left,right)*1000
local tone=saw(pitch)
local air=tone
for i=1,200 do air=air+tone end
play(lowpass(air*.001,pair,.7),0,60,.6))lua");
    f.reach("Saw");
    f.r().key(SDLK_W, 0);
    f.r().key(SDLK_RIGHT, 0);
    f.r().key(SDLK_END, 0);
    CHECK(f.text("music.trace.rows").find("Sum") != std::string::npos);
    f.frame();
    gui::test::snapshot(f.r(), "music-wires-many.png");
    f.r().key(SDLK_RETURN, 0);
    f.settle();
    CHECK(f.text("music.trace.rows").starts_with("Sum"));
    f.r().key(SDLK_RIGHT, 0);
    f.r().key(SDLK_RETURN, 0);
    f.settle();
    REQUIRE(f.text("music.trace.rows").starts_with("Multiply"));
    f.r().key(SDLK_RIGHT, 0);
    f.r().key(SDLK_RETURN, 0);
    f.settle();
    REQUIRE(f.text("music.trace.rows").starts_with("Low-pass"));
    f.r().key(SDLK_LEFT, 0);
    f.r().key(SDLK_DOWN, 0);
    const auto first = f.text("music.trace.rows");
    CHECK(first.find("Cutoff L") != std::string::npos);
    CHECK(first.find("Rise") != std::string::npos);
    CHECK(first.find("Lean") == std::string::npos);
    f.r().key(SDLK_DOWN, 0);
    const auto second = f.text("music.trace.rows");
    CHECK(second.find("Cutoff R") != std::string::npos);
    CHECK(second.find("Lean") != std::string::npos);
    CHECK(second.find("Rise") == std::string::npos);
    f.frame();
    gui::test::snapshot(f.r(), "music-wires-stereo.png");
    CHECK_FALSE(f.app->auditionStatus().playing);
}
TEST_CASE("music wiring: find an offscreen knob on this inlet and watch it move the cutoff") {
    InsideStudio f(true);
    if (!f.music) return;
    f.inspect(R"lua(for i=1,8 do knob("Other "..i,.3,0,1) end
local edge=knob("Edge",.25,0,1)
local air=knob("Air",.04,0,1)
play(lowpass(sine(pitch)+noise()*air,500+edge*2000,1),0,60,1))lua");
    auto head = f.app->head().version;
    const auto code = f.code().text();
    f.click("music.trace.zoom");
    f.settle();
    f.click("music.trace.wires");
    f.frame();
    f.click("music.trace.knobs");
    CHECK(ui::menuItems(f.node("music.menu")).size() == 2);
    f.r().closePopup();
    f.r().focus(&f.node("music.trace.rows"));
    f.r().key(SDLK_LEFT);
    CHECK(f.text("music.trace.rows").find("Signal") != std::string::npos);
    // Moving onto Cutoff highlights it. K must now offer Edge, not Air.
    const auto b = f.node("music.trace.rows").bounds();
    f.r().pointer({.type = ui::PointerEvent::Type::Move, .pos = {b.x + 72, b.y + b.h * .5f + 8}});
    auto before = f.text("music.trace.rows");
    REQUIRE(before.find("Cutoff  1000 Hz") != std::string::npos);
    f.r().key(SDLK_K);
    f.frame();
    REQUIRE(ui::menuItems(f.node("music.menu")).size() == 1);
    f.choose("Edge");
    REQUIRE(f.r().focused() == &f.node("music.ctrl.9"));
    const auto visible = f.node("music.controls").bounds();
    auto slider = f.node("music.ctrl.9").bounds();
    CHECK(slider.y >= visible.y - 1);
    CHECK(slider.bottom() <= visible.bottom() + 1);
    f.r().key(SDLK_RIGHT);
    f.settle();
    CHECK(f.text("music.trace.rows") != before);
    CHECK(f.text("music.trace.rows").find("Cutoff") != std::string::npos);
    CHECK(f.text("music.trace.zoom") == "Full note");
    CHECK(f.code().text() == code);
    CHECK(f.app->head().version == head);
    CHECK(f.app->auditionStatus().playing);
    f.r().key(SDLK_Z, ui::kCtrl);
    f.settle();
    REQUIRE(f.text("music.ctrl.9.value") == "0.25");
    CHECK(f.app->head().version == head);
}

TEST_CASE("music wiring: shortening this note beyond the cursor returns to its full waveform") {
    InsideStudio f(true, false);
    if (!f.music) return;
    f.inspect("local len=control('Hold',2,.01,4)\nplay(saw(pitch),0,69,len)");
    f.click("music.trace.zoom");
    f.settle();
    REQUIRE(f.text("music.trace.zoom") == "Full note");
    f.fill("music.ctrl.1.value", "0.1");
    f.r().key(SDLK_RETURN, 0);
    f.settle();
    INFO(f.diagnostic("music.status"));
    INFO(f.diagnostic("music.trace.info"));
    CHECK(f.text("music.trace.zoom") == "Zoom");
    CHECK(f.text("music.trace.rows").starts_with("Saw"));
    CHECK(f.text("music.trace.title").find("50 ms") != std::string::npos);
    CHECK_FALSE(f.app->auditionStatus().playing);
}

struct DrawingStudio : InsideStudio {
    using InsideStudio::InsideStudio;
    static constexpr auto chart = "music.trace.harmonics";
    void openTable(int entry = 1) {
        r().focus(&node("music.trace.rows"));
        r().key(SDLK_HOME, 0);
        for (int i = 0; i < 64; ++i) {
            if (text("music.trace.rows").starts_with("Harmonics") && --entry == 0) break;
            r().key(SDLK_DOWN, 0);
        }
        frame();
        REQUIRE(entry == 0);
        REQUIRE(text("music.trace.change") == "Harmonics…");
        if (text("music.trace.title").starts_with("Ovation"))
            gui::test::snapshot(r(), "music-harmonics-path.png");
        compare();
        REQUIRE(node(chart).visible);
        REQUIRE(r().focused() == &node(chart));
    }
    void ovation() {
        const auto file = std::filesystem::path(SUPPLE_SKILL_DIR).parent_path() /
                          "docs/demos/show-of-hands/ovation.instrument";
        REQUIRE(music->dropInstrument({file}));
        settle();
        REQUIRE(panel->isOpen());
        r().focus(&node("music.keys"));
        for (int i = 0; i < 3; ++i) r().key(SDLK_LEFT, 0);
        settle();
        click("music.inside");
        settle();
        openTable(2);
    }
    void ready() {
        settle();
        INFO(diagnostic("music.status"));
        INFO(diagnostic("music.trace.info"));
        REQUIRE(node("music.trace.use").enabled);
    }
};

TEST_CASE("music harmonics: draw one weight of an exported clap, compare, undo and redo") {
    DrawingStudio f;
    if (!f.music) return;
    const auto version = f.app->head().version;
    f.ovation();
    const auto original = f.code().text();
    const auto title = f.text("music.trace.title");
    const auto draft = f.music->draftKey();
    CHECK(title.find("A3") != std::string::npos);
    CHECK(f.text("music.trace.count") == "34 harmonics    ·    Line 43");
    f.r().key(SDLK_RIGHT, 0);
    CHECK(f.text(f.chart).starts_with("Harmonic 2 "));
    f.r().key(SDLK_0, 0);
    f.ready();
    const auto sound = [&] {
        // Auditions have distinct tickets. Compare the samples reaching
        // the manual device after the short switch between voices.
        f.manualBackend->run(38);
        f.app->tick();
        f.frame();
        const auto end = f.manualBackend->cycles() * 256;
        const auto& samples = f.manualBackend->capture().channels[0];
        REQUIRE(end <= samples.size());
        return std::vector<float>(samples.begin() + end - 6144, samples.begin() + end);
    };
    const auto trial = sound();
    auto difference = [&] {
        const auto replay = sound();
        float distance = 0;
        for (std::size_t i = 0; i < trial.size(); ++i)
            distance = std::max(distance, std::abs(trial[i] - replay[i]));
        return distance;
    };
    CHECK(f.text("music.trace.info").find("Ovation") != std::string::npos);
    CHECK(f.text(f.chart).ends_with("→ 0"));
    CHECK(f.music->draftKey() == draft);
    CHECK(f.code().text() == original);
    f.r().key(SDLK_D, 0);
    f.settle();
    CHECK_FALSE(f.node("music.trace.use").enabled);
    CHECK(difference() > .005f);
    f.r().key(SDLK_SPACE, 0);
    f.ready();
    CHECK(difference() < 2.e-7f);
    CHECK(f.text("music.trace.title") == title);
    gui::test::snapshot(f.r(), "music-harmonics.png");
    f.r().key(SDLK_RETURN, 0);
    f.settle();
    const auto edited = f.code().text();
    REQUIRE(edited != original);
    const auto at = original.find("harmonics", original.find("harmonics") + 1);
    const auto next = original.find("harmonics", at + 1);
    CHECK(edited.starts_with(original.substr(0, at)));
    CHECK(edited.ends_with(original.substr(next)));
    f.click("music.preview");
    f.settle();
    CHECK(difference() < 2.e-7f);
    f.r().key(SDLK_Z, ui::kCtrl);
    f.settle();
    CHECK(f.code().text() == original);
    f.r().key(SDLK_Z, ui::kCtrl | ui::kShift);
    f.settle();
    CHECK(f.code().text() == edited);
    CHECK(f.app->head().version == version);
}

TEST_CASE("music harmonics: a calculated series can be read without replacing the calculation") {
    DrawingStudio f(true);
    if (!f.music) return;
    const std::string source = R"(local h={.6,0,.12}
h[2] = h[1]/2
play(harmonics(pitch, h)*decay(.4),0,60,1))";
    f.inspect(source);
    f.openTable();
    f.r().key(SDLK_RIGHT, 0);
    CHECK(f.text(f.chart).ends_with("0.3"));
    CHECK_FALSE(f.node("music.trace.use").visible);
    CHECK(f.text("music.trace.info").find("Calculated") != std::string::npos);
    f.r().key(SDLK_UP, 0);
    f.r().key(SDLK_0, 0);
    f.r().key(SDLK_RETURN, 0);
    CHECK(f.music->jobId().empty());
    CHECK(f.text(f.chart).ends_with("0.3"));
    gui::test::snapshot(f.r(), "music-harmonics-calculated.png");
    f.click("music.trace.option.2");
    f.settle();
    CHECK(f.code().visible);
    CHECK(f.code().text() == source);
}

TEST_CASE(
    "music harmonics: small window keeps every stop reachable and the old levels recoverable") {
    DrawingStudio f(true);
    if (!f.music) return;
    std::string source = "local s=harmonics(pitch,{.1";
    for (int i = 1; i < 64; ++i) source += ", .0" + std::to_string(1 + (i * 3) % 8);
    source += "})\nplay(s*.2,0,60,1) play(s,1,71,1)";
    f.inspect(source);
    f.openTable();
    f.r().key(SDLK_END, 0);
    f.r().key(SDLK_UP, ui::kShift);
    f.r().key(SDLK_DOWN, ui::kShift);
    f.settle();
    CHECK_FALSE(f.node("music.trace.use").enabled);
    CHECK_FALSE(f.node("music.trace.option.1").enabled);
    f.r().key(SDLK_UP, ui::kShift);
    f.ready();
    CHECK(f.text(f.chart).starts_with("Harmonic 64 "));
    f.r().key(SDLK_BACKSPACE, 0);
    f.settle();
    CHECK_FALSE(f.node("music.trace.use").enabled);
    auto b = f.node(f.chart).bounds();
    using Type = ui::PointerEvent::Type;
    const ui::Point first{b.x + 50, b.y + 40}, last{b.right() - 13, b.bottom() - 25};
    f.r().pointer({Type::Down, first, 1});
    f.r().pointer({Type::Move, last});
    f.frame();
    CHECK(f.music->jobId().empty());
    CHECK_FALSE(f.node("music.trace.use").enabled);
    f.r().pointer({Type::Up, last, 1});
    f.ready();
    CHECK(f.text("music.trace.info").find("2 notes") != std::string::npos);
    CHECK(f.text(f.chart).ends_with("→ 0"));
    CHECK(f.code().text() == source);
    gui::test::snapshot(f.r(), "music-harmonics-small.png");
    f.click("music.trace.option.2");
    f.settle();
    CHECK_FALSE(f.node("music.trace.use").enabled);
    f.r().key(SDLK_ESCAPE, 0);
    f.frame();
    CHECK(f.r().focused() == &f.node("music.trace.rows"));
    CHECK(f.code().text() == source);
}

TEST_CASE("music harmonics: a new stroke retires even a completed but undisplayed trial") {
    DrawingStudio f;
    if (!f.music) return;
    const std::string source = "play(harmonics(pitch,{.5,.2,.1}),0,57,1)";
    f.inspect(source);
    f.openTable();
    const auto b = f.node(f.chart).bounds();
    const ui::Point point{b.x + b.w * .51f, b.y + b.h * .55f};
    f.r().key(SDLK_0, 0);
    auto job = f.music->jobId();
    REQUIRE_FALSE(job.empty());
    f.exec("job.wait", Value::object({{"job", job}}));
    using Type = ui::PointerEvent::Type;
    f.r().pointer({Type::Down, point, 1});
    f.frame();
    CHECK_FALSE(f.dispatcher->jobs().status(job));
    CHECK(f.music->jobId().empty());
    CHECK_FALSE(f.node("music.trace.use").enabled);
    CHECK_FALSE(f.app->auditionStatus().playing);
    SUBCASE("Escape keeps only the first drawing, and it must be heard again") {
        f.r().key(SDLK_ESCAPE, 0);
        f.r().pointer({Type::Up, point, 1});
        f.frame();
        CHECK(f.node(f.chart).visible);
        CHECK_FALSE(f.node("music.trace.use").enabled);
        f.r().key(SDLK_SPACE, 0);
        f.ready();
        CHECK(f.text("music.trace.info").starts_with("1 harmonic changed"));
        f.click("music.trace.use");
        f.settle();
        CHECK(f.code().text() == "play(harmonics(pitch,{0,.2,.1}),0,57,1)");
    }
    SUBCASE("the second trial includes the first, in one undo") {
        f.r().pointer({Type::Up, point, 1});
        f.ready();
        CHECK(f.text("music.trace.info").starts_with("2 harmonics changed"));
        f.click("music.trace.use");
        f.settle();
        CHECK(f.code().text().starts_with("play(harmonics(pitch,{0,0."));
        CHECK(f.code().text().ends_with(",.1}),0,57,1)"));
        f.r().key(SDLK_Z, ui::kCtrl);
        f.settle();
        CHECK(f.code().text() == source);
    }
    SUBCASE("a previous drawing cannot be applied after leaving the chart") {
        f.r().pointer({Type::Up, point, 1});
        f.ready();
        f.click("music.trace.back");
        f.frame();
        CHECK_FALSE(f.node(f.chart).visible);
        CHECK_FALSE(f.node("music.trace.use").enabled);
        f.openTable();
        CHECK_FALSE(f.node("music.trace.option.1").enabled);
        f.r().key(SDLK_RETURN, 0);
        f.settle();
        CHECK(f.code().text() == source);
    }
}

TEST_CASE("music harmonics: shaping a shared literal stops at the same proof as a typed edit") {
    DrawingStudio f;
    if (!f.music) return;
    const std::string score = R"(for i=1,2 do
    play(harmonics(pitch,{.55,.2}),i-1,53+i,1)
end)";
    f.inspect(score);
    f.openTable();
    f.r().key(SDLK_DOWN, 0);
    f.settle();
    CHECK_FALSE(f.node("music.trace.use").enabled);
    CHECK(f.text("music.trace.info").find("also change") != std::string::npos);
    f.r().key(SDLK_RETURN, 0);
    f.frame();
    CHECK(f.code().text() == score);
    f.r().key(SDLK_ESCAPE, 0);
    f.frame();
    CHECK(f.node("music.trace.rows").visible);
    CHECK(f.r().focused() == &f.node("music.trace.rows"));
}

TEST_CASE("music harmonics: the original signal is still selected on the way back to Wires") {
    DrawingStudio f;
    if (!f.music) return;
    f.inspect("play(lowpass(harmonics(pitch,{.5,0,.2}),500),0,60,1)");
    f.reach("Harmonics");
    f.r().key(SDLK_W, 0);
    f.settle();
    const auto original = f.text("music.trace.rows");
    f.r().key(SDLK_F, 0);
    f.frame();
    REQUIRE(f.node(f.chart).visible);
    f.r().key(SDLK_RIGHT, 0);
    f.r().key(SDLK_UP, 0);
    f.ready();
    f.r().key(SDLK_ESCAPE, 0);
    f.settle();
    CHECK_FALSE(f.node(f.chart).visible);
    CHECK(f.text("music.trace.wires") == "List");
    CHECK(f.text("music.trace.rows") == original);
    f.r().key(SDLK_W, 0);
    f.settle();
    f.reach("Low-pass");
    f.compare();
    CHECK(f.text("music.trace.option.1") == "High-pass");
    CHECK(f.node("music.trace.option.1").enabled);
    CHECK(f.node("music.trace.use").visible);
    f.click("music.trace.option.1");
    f.ready();
}

TEST_CASE("music harmonics: changing the musical context retires the drawing") {
    DrawingStudio f;
    if (!f.music) return;
    f.ovation();
    const auto original = f.code().text();
    f.r().key(SDLK_UP, 0);
    f.ready();
    SUBCASE("play the next key") {
        f.r().focus(&f.node("music.keys"));
        f.r().key(SDLK_RIGHT, 0);
        f.settle();
        CHECK(f.text("music.trace.title").find("A3") == std::string::npos);
    }
    SUBCASE("turn Palm") {
        f.fill("music.ctrl.2.value", "1");
        f.r().key(SDLK_RETURN, 0);
        f.settle();
        CHECK(f.text("music.ctrl.2.value") == "1");
    }
    SUBCASE("change the hold time") {
        f.click("music.hold");
        f.choose("2 s");
        f.settle();
        CHECK(f.text("music.hold") == "Hold 2 s");
    }
    CHECK_FALSE(f.node("music.trace.use").enabled);
    CHECK_FALSE(f.node(f.chart).visible);
    CHECK(f.code().text() == original);
}

TEST_CASE("music harmonics: a multi-line gesture preserves a nearby comment and a word") {
    DrawingStudio f;
    if (!f.music) return;
    const std::string source = R"(local h=harmonics(pitch,{
  {.3,.4}, -- the left hand
  .012, .08
})
local v=instrument("Pluck",h*knob("Open",.3,0,1),{words={on={Open=.3},tap={Open=.12}}})
play(v,phrase([[1: A4:q(on) G4:q B4:h]])))";
    f.inspect(source);
    f.reach("Harmonics");
    f.r().key(SDLK_F, 0);
    f.frame();
    f.r().key(SDLK_0, 0);
    f.r().key(SDLK_RIGHT, 0);
    f.r().key(SDLK_0, 0);
    f.ready();
    CHECK(f.text("music.trace.info").find("2 harmonics changed") != std::string::npos);
    CHECK(f.text("music.trace.info").find("3 notes") != std::string::npos);
    f.r().key(SDLK_RETURN, 0);
    f.settle();
    const auto edited = f.code().text();
    CHECK(edited.find("{0,0}, -- the left hand\n  0, .08") != std::string::npos);
    CHECK(edited.ends_with("1: A4:q(on) G4:q B4:h]]))"));
    const auto [a, b] = f.code().selection();
    CHECK(edited.substr(a, b - a) == "0,0}, -- the left hand\n  0");
    f.r().key(SDLK_Z, ui::kCtrl);
    f.settle();
    CHECK(f.code().text() == source);
}

}  // namespace

TEST_CASE("music pressure: compare the same touch, hold and word and hear the chosen key") {
    Studio f(true, true);
    if (!f.music) return;
    f.create();
    f.type(R"(local air=knob("Air",.1,0,1)
local level=air + pressure*.8
instrument("Willow",sine(pitch)*level*adsr(.001,0,1,.1),
           {gain=.35,words={oh={Air=.1}}}))");
    f.settle();
    const auto source = f.code().text(), draft = f.music->draftKey();
    const auto version = f.app->head().version;
    REQUIRE(f.node("music.pressure").visibleInTree());
    CHECK(f.text("music.pressure") == "Pressure 0");
    CHECK(f.node("music.voice").bounds().right() < f.node("music.pressure").bounds().x);
    const auto keys = f.node("music.keys").bounds();
    const ui::Point p{keys.x + keys.w * .55f, keys.y + keys.h * .72f};
    f.r().pointer({.type = ui::PointerEvent::Type::Down, .pos = p, .button = 1});
    f.r().pointer({.type = ui::PointerEvent::Type::Up, .pos = p, .button = 1});
    f.settle();
    f.click("music.word.next");
    f.settle();
    f.click("music.hold");
    f.choose("2 s");
    f.settle();
    const auto level = [&] {
        f.manualBackend->run(24);
        f.app->tick();
        f.frame();
        const auto end = f.manualBackend->cycles() * 256;
        const auto& a = f.manualBackend->capture().channels.front();
        REQUIRE(end <= a.size());
        float peak = 0;
        for (auto i = end - 2048; i < end; i++) peak = std::max(peak, std::abs(a[i]));
        return static_cast<double>(peak);
    };
    const auto base = level();
    REQUIRE(base > .01);
    f.click("music.inside");
    f.settle();
    f.click("music.pressure");
    f.frame();
    auto options = ui::menuItems(f.node("music.menu"));
    REQUIRE(options.size() == 9);
    CHECK(options.front().checked);
    f.choose("64");
    f.settle();
    CHECK(f.text("music.pressure") == "Pressure 64");
    CHECK(f.text("music.status").find("C4    Velocity 0.81") != std::string::npos);
    CHECK(f.text("music.status").find("Pressure 64") != std::string::npos);
    CHECK(f.text("music.status").find("(oh)") != std::string::npos);
    CHECK(f.text("music.trace.title").find("2.1 s") != std::string::npos);
    CHECK(level() / base == doctest::Approx(1. + 4. * 64 / 127).epsilon(.002));
    f.r().focus(&f.node("music.trace.rows"));
    f.r().key(SDLK_HOME);
    for (int i = 0; i < 16 && !f.text("music.trace.rows").starts_with("Pressure"); ++i)
        f.r().key(SDLK_DOWN);
    CHECK(f.text("music.trace.rows").starts_with("Pressure"));
    gui::test::snapshot(f.r(), "music-pressure.png");
    f.r().focus(&f.node("music.pressure"));
    f.r().key(SDLK_LEFT);
    f.settle();
    CHECK(f.text("music.pressure") == "Pressure 63");
    CHECK(level() / base == doctest::Approx(1. + 4. * 63 / 127).epsilon(.002));
    f.click("music.pressure");
    f.choose("127");
    f.settle();
    CHECK(level() / base == doctest::Approx(5).epsilon(.002));
    f.click("music.pressure");
    f.choose("0");
    f.settle();
    CHECK(level() == doctest::Approx(base).epsilon(.002));
    CHECK(f.code().text() == source);
    CHECK(f.music->draftKey() == draft);
    CHECK(f.app->head().version == version);
}

TEST_CASE("music pressure: an ordinary voice never gets a previous player's pressure") {
    Studio f(true);
    if (!f.music) return;
    f.create();
    f.type(R"(instrument("Air",sine(pitch)*(.1+pressure))
instrument("Bow",sine(pitch)*.5))");
    f.settle();
    f.click("music.voice");
    f.choose("Air");
    f.click("music.pressure");
    f.choose("96");
    f.settle();
    REQUIRE(f.text("music.pressure") == "Pressure 96");
    f.click("music.voice");
    f.choose("Bow");
    f.settle();
    CHECK_FALSE(f.node("music.pressure").visibleInTree());
    const auto old = f.app->auditionStatus().path;
    f.r().pointer({.type = ui::PointerEvent::Type::Move, .pos = {2, 2}});
    f.r().focus(&f.node("music.keys"));
    f.r().key(SDLK_SPACE);
    f.settle();
    CHECK(f.text("music.status").find("Pressure") == std::string::npos);
    INFO(f.text("music.status"));
    CHECK(f.text("music.status").find("Bow") != std::string::npos);
    CHECK(f.app->auditionStatus().path != old);
    CHECK(f.app->auditionStatus().playing);
    f.click("music.voice");
    f.choose("Air");
    f.settle();
    CHECK(f.text("music.pressure") == "Pressure 96");
}

TEST_CASE("music pressure: a written attack and pending word edit stay untouched") {
    WordStudio f;
    if (!f.music) return;
    f.create();
    f.type(R"(local k=knob("Air",.1,0,1)
local v=instrument("Willow",sine(pitch)*(.1+pressure+k),{words={oh={Air=.1},ah={Air=.2}}})
play(v,phrase([[1: C4:w(oh)]])))");
    f.settle();
    f.click("music.inside");
    f.settle();
    INFO(f.text("music.status"));
    REQUIRE(f.node("music.note.word").visibleInTree());
    f.say("ah");
    REQUIRE(f.node("music.note.use").enabled);
    auto before = f.app->auditionStatus().path;
    auto title = f.text("music.trace.title");
    f.click("music.pressure");
    f.choose("80");
    f.settle();
    CHECK(f.text("music.pressure") == "Pressure 80");
    CHECK(f.app->auditionStatus().path == before);
    CHECK(f.text("music.trace.title") == title);
    REQUIRE(f.node("music.note.use").enabled);
    f.click("music.note.use");
    f.settle();
    CHECK(f.code().text().find("C4:w(ah)") != std::string::npos);
    f.r().pointer({.type = ui::PointerEvent::Type::Move, .pos = {2, 2}});
    f.r().focus(&f.node("music.keys"));
    f.r().key(SDLK_SPACE);
    f.settle();
    CHECK(f.text("music.status").find("Pressure 80") != std::string::npos);
}

// The music.trace component contract, ahead of the engine: an ordinary stage
// with op "component" whose `component` carries the C++ name, input names,
// state count, cost and canonical source. Synthetic results keep the panel's
// behaviour independent of the compiler.
namespace component_trace {
const std::string kPole =
    "struct OnePole : Processor {\n    double y = 0;\n    double process(double in, double "
    "amount) { y += amount * (in - y); return y; } // " +
    std::string(260, '~') + "\n};";
const std::string kFold =
    "struct Fold : Processor {\n    double process(double in) { return in "
    "> 1 ? 2 - in : in; }\n};";

std::string row(const std::string& id, const char* op, const char* label, int line, int step,
                bool sound, bool output, const std::string& extra) {
    return R"({"id":")" + id + R"(","op":")" + op + R"(","label":")" + label + R"(","line":)" +
           std::to_string(line) + R"(,"uses":1,"sound":)" + (sound ? "true" : "false") +
           R"(,"listen":)" + (sound ? "true" : "false") + R"(,"bypass":false,"output":)" +
           (output ? "true" : "false") +
           R"(,"stereo":false,"peak":0.5,"rms":0.25,"mean":0,"value":0.1,"step":)" +
           std::to_string(step) + R"(,"bins":[[-0.5,0.5,0],[-0.4,0.4,0.2]])" + extra + "}";
}
std::string source(int step, const char* op, const char* label, int line) {
    return R"({"step":)" + std::to_string(step) + R"(,"op":")" + op + R"(","label":")" + label +
           R"(","line":)" + std::to_string(line) + "}";
}
std::string component(const char* name, const char* inputs, int states, int cost,
                      const std::string& text) {
    return R"(,"component":{"name":")" + std::string(name) + R"(","inputs":)" + inputs +
           R"(,"states":)" + std::to_string(states) + R"(,"instructions":7,"cost":)" +
           std::to_string(cost) + R"(,"source":)" + json::writeCompact(Value(text)) + "}";
}
Value trace(const std::string& poleSource = kPole, const std::string& pole = "s2") {
    const auto feedsTo = [](const char* id, int step, const char* op, const char* label, int line,
                            const char* input) {
        return std::string(R"(,"feeds":[{"id":")") + id + R"(","step":)" + std::to_string(step) +
               R"(,"op":")" + op + R"(","label":")" + label + R"(","line":)" +
               std::to_string(line) + R"(,"input":")" + input + R"("}])";
    };
    std::vector<std::string> rows = {
        row("s1", "saw", "saw", 2, 1, true, false,
            feedsTo(pole.c_str(), 2, "component", "OnePole", 2, "in") +
                R"(,"inputs":[{"id":"p","name":"frequency","unit":"Hz","value":261.6,"source":)" +
                source(0, "pitch", "pitch", 2) + "}]"),
        row(pole, "component", "OnePole", 2, 2, true, false,
            feedsTo("s4", 4, "mul", "mul", 3, "input") +
                R"(,"inputs":[{"id":"s1","name":"in","value":0.1,"source":)" +
                source(1, "saw", "saw", 2) + R"(},{"id":"n1","name":"amount","value":0.15}])" +
                component("OnePole", R"(["in","amount"])", 1, 9, poleSource)),
        row("s3", "adsr", "adsr", 3, 3, false, false,
            feedsTo("s4", 4, "mul", "mul", 3, "other") + R"(,"inputs":[])"),
        row("s4", "mul", "mul", 3, 4, true, true,
            R"(,"feeds":[],"inputs":[{"id":")" + pole +
                R"(","name":"input","value":0.1,"source":)" + source(2, "component", "OnePole", 2) +
                R"(},{"id":"s3","name":"other","value":0.7,"source":)" +
                source(3, "adsr", "adsr", 3) + "}]"),
        row("s5", "component", "Fold", 4, 5, true, false,
            R"(,"feeds":[],"inputs":[{"id":"s4","name":"in","value":0.07,"source":)" +
                source(4, "mul", "mul", 3) + "}]" + component("Fold", R"(["in"])", 0, 4, kFold)),
    };
    std::string text =
        R"({"instrument":"Lead","key":60,"seconds":0.5,"sample_rate":48000,"cursor":0,)"
        R"("frames":24000,"peak":0.5,"total":5,"first":1,"stages":[)";
    for (std::size_t i = 0; i < rows.size(); ++i) text += (i ? "," : "") + rows[i];
    text += R"json(],"lines":{"2":"local s = saw(pitch)"}})json";
    auto v = json::parse(text);
    INFO(text);
    REQUIRE(v);
    return *v;
}

struct Pane : gui::test::OffscreenWindow {
    std::unique_ptr<ui::Root> root;
    gui::MusicInside* inside = nullptr;
    std::vector<std::pair<gui::MusicInside::Listen, std::string>> heard;
    std::vector<int> lines;
    Pane(int width, int height) {
        if (!openWindow("inside", width, height)) return;
        root = std::make_unique<ui::Root>(*window, fonts, ui::Theme::dark());
        auto content = std::make_unique<ui::Node>("window");
        content->layout.dir = ui::Layout::Dir::Column;
        inside = &content->emplace<gui::MusicInside>();
        inside->visible = true;
        inside->onListen = [this](gui::MusicInside::Listen how, std::string at) {
            heard.emplace_back(how, std::move(at));
        };
        inside->onSource = [this](int line) { lines.push_back(line); };
        root->setContent(std::move(content));
        inside->display(trace());
        root->focus(inside->list());
        root->frame(false);
    }
    ui::Node& node(std::string_view id) {
        auto* n = root->find(id);
        INFO(id);
        REQUIRE(n);
        return *n;
    }
    std::string text(std::string_view id) { return node(id).valueText(); }
    ui::TextArea& code() {
        return dynamic_cast<ui::TextArea&>(node("music.trace.component.source"));
    }
    void key(int k, unsigned mods = 0) {
        root->key(k, mods);
        root->frame(false);
    }
    void reach(std::string_view name) {
        root->focus(&node("music.trace.rows"));
        key(SDLK_HOME);
        for (int i = 0; i < 8 && !text("music.trace.rows").starts_with(name); ++i) key(SDLK_DOWN);
        REQUIRE(text("music.trace.rows").starts_with(name));
    }
    // Every visible control in a row stays inside the window.
    void fits(std::string_view id) {
        const auto width = window->width();
        for (const auto& child : node(id).children())
            if (child->visible) {
                INFO(child->id());
                CHECK(child->bounds().right() <= width + .5f);
            }
    }
};
}  // namespace component_trace

TEST_CASE("music inside: a measurement missing a member fails instead of drawing") {
    component_trace::Pane f(1100, 620);
    if (!f.inside) return;
    auto broken = component_trace::trace();
    broken.asObject().erase("stages");
    f.inside->display(broken);
    f.root->frame(false);
    CHECK(f.text("music.trace.rows").starts_with("Unexpected measurement"));
    // A strike with neither an event nor a key has no pitch to draw against.
    auto unnamed = component_trace::trace();
    unnamed.asObject().erase("key");
    f.inside->display(unnamed);
    f.root->frame(false);
    CHECK(f.text("music.trace.rows") == "The measurement names no strike");
    f.inside->display(component_trace::trace());
    f.root->frame(false);
    CHECK(f.text("music.trace.rows").starts_with("Saw"));
}

TEST_CASE("music component: picking a C++ stage shows its contract and exact source") {
    component_trace::Pane f(1100, 620);
    if (!f.inside) return;
    CHECK(f.text("music.trace.rows").starts_with("Saw"));
    CHECK_FALSE(f.node("music.trace.source").visible);
    f.reach("OnePole");
    const auto info = f.text("music.trace.info");
    CHECK(info.find("C++    ·    1 state    ·    7 instructions    ·    Cost 9") !=
          std::string::npos);
    REQUIRE(f.node("music.trace.source").visible);
    CHECK(f.node("music.trace.source").enabled);
    CHECK(f.text("music.trace.source") == "C++ source");
    f.key(SDLK_C);
    REQUIRE(f.inside->readingSource());
    CHECK_FALSE(f.node("music.trace.rows").visible);
    CHECK(f.root->focused() == &f.code());
    CHECK(f.inside->list() == &f.code());
    CHECK(f.code().readOnly);
    CHECK(f.code().text() == component_trace::kPole);
    CHECK(f.code().lineCount() == 4);
    CHECK(f.text("music.trace.component.title") ==
          "OnePole    ·    C++ component    ·    Called on line 2");
    CHECK(f.text("music.trace.component.stats") == "1 state    ·    7 instructions    ·    Cost 9");
    CHECK(f.text("music.trace.component.inputs") == "in  0.1  ← Saw L2    ·    amount  0.15");
    CHECK(f.text("music.trace.source") == "Signals");
    CHECK(f.node("music.trace.wires").visible);
    CHECK_FALSE(f.node("music.trace.zoom").visible);
    gui::test::snapshot(*f.root, "music-component-source.png");

    // A viewer: the caret moves and the long line scrolls, nothing edits.
    f.key(SDLK_DOWN);
    f.key(SDLK_DOWN);
    f.key(SDLK_END);
    CHECK(f.code().caretLineColumn().first == 3);
    f.root->text("x");
    f.key(SDLK_BACKSPACE);
    f.key(SDLK_RETURN);
    CHECK(f.code().text() == component_trace::kPole);
    const auto caret = f.code().caret();

    // The strike's listening keys still reach the stage.
    f.key(SDLK_SPACE);
    f.key(SDLK_D);
    REQUIRE(f.heard.size() == 2);
    CHECK(f.heard[0].first == gui::MusicInside::Listen::Tap);
    CHECK(f.heard[0].second == "s2");
    CHECK(f.heard[1].first == gui::MusicInside::Listen::Dry);
    REQUIRE(f.root->click("music.trace.line"));
    CHECK(f.lines == std::vector<int>{2});

    SUBCASE("measuring again shows no text until the same source returns") {
        f.inside->pending(true);
        f.root->frame(false);
        CHECK(f.inside->readingSource());
        CHECK(f.code().text().empty());
        CHECK(f.text("music.trace.component.inputs").empty());
        f.inside->display(component_trace::trace());
        CHECK(f.code().text() == component_trace::kPole);
        CHECK(f.code().caret() == caret);
        f.inside->pending(true);
        f.inside->display(component_trace::trace(component_trace::kFold));
        CHECK(f.code().text() == component_trace::kFold);
        CHECK(f.code().caret() == 0);
    }
    SUBCASE("a strike without that stage closes the reader") {
        f.root->focus(&f.code());
        f.inside->pending();
        f.inside->display(component_trace::trace(component_trace::kPole, "other"));
        f.root->frame(false);
        CHECK_FALSE(f.inside->readingSource());
        CHECK(f.code().text().empty());
        CHECK(f.node("music.trace.rows").visible);
        CHECK(f.text("music.trace.rows").starts_with("Saw"));
        CHECK(f.root->focused() == &f.node("music.trace.rows"));
    }
    SUBCASE("moving the selection follows another component or closes") {
        f.root->focus(&f.node("music.trace.source"));
        f.key(SDLK_END);
        REQUIRE(f.inside->readingSource());
        CHECK(f.code().text() == component_trace::kFold);
        CHECK(f.code().caret() == 0);
        CHECK(f.text("music.trace.component.inputs") == "in  0.07  ← Multiply L3");
        CHECK(f.text("music.trace.component.stats").starts_with("0 states"));
        f.key(SDLK_UP);
        CHECK_FALSE(f.inside->readingSource());
        CHECK(f.code().text().empty());
        CHECK(f.text("music.trace.rows").starts_with("Multiply"));
    }
    SUBCASE("W follows its wires and Escape returns to the list") {
        f.key(SDLK_W);
        CHECK_FALSE(f.inside->readingSource());
        CHECK(f.text("music.trace.wires") == "List");
        CHECK(f.text("music.trace.rows").starts_with("OnePole"));
        CHECK(f.text("music.trace.rows").find("1 input    ·    1 use") != std::string::npos);
        f.key(SDLK_C);
        REQUIRE(f.inside->readingSource());
        f.key(SDLK_ESCAPE);
        CHECK_FALSE(f.inside->readingSource());
        CHECK(f.text("music.trace.wires") == "List");
        CHECK(f.root->focused() == &f.node("music.trace.rows"));
        CHECK(f.lines == std::vector<int>{2});
    }
}

TEST_CASE("music component: the source reader stays usable in a small window") {
    component_trace::Pane f(520, 300);
    if (!f.inside) return;
    f.reach("OnePole");
    f.fits("music.trace.controls");
    f.key(SDLK_C);
    REQUIRE(f.inside->readingSource());
    CHECK(f.code().bounds().h >= 40);
    CHECK(f.code().bounds().w > 200);
    f.fits("music.trace.controls");
    f.fits("music.trace.header");
    CHECK(f.node("music.trace.source").enabled);
    gui::test::snapshot(*f.root, "music-component-small.png");
    f.root->click("music.trace.source");
    f.root->frame(false);
    CHECK_FALSE(f.inside->readingSource());
}

TEST_CASE("music component: a Lua component inside an instrument is readable and audible") {
    InsideStudio f;
    if (!f.music) return;
    const std::string pole =
        "struct OnePole : Processor { double y = 0; double process(double in, double amount) "
        "{ y += amount * (in - y); return y; } };";
    const std::string source = "local soft=component [[" + pole + R"(]]
local v=instrument("Soft",soft(saw(pitch),.15)*adsr(.01,.1,.7,.2))
play(v,0,"C4",1))";
    f.inspect(source);
    INFO(f.diagnostic("music.status"));
    f.reach("OnePole");
    CHECK(f.text("music.trace.info").find("C++") != std::string::npos);
    REQUIRE(f.node("music.trace.source").visible);
    f.r().key(SDLK_C);
    f.frame();
    REQUIRE(f.node("music.trace.component").visible);
    const auto& viewer = dynamic_cast<ui::TextArea&>(f.node("music.trace.component.source"));
    CHECK(viewer.text().find("struct OnePole") != std::string::npos);
    CHECK(f.text("music.trace.component.inputs").find("← Saw") != std::string::npos);
    CHECK(f.text("music.trace.component.stats").starts_with("1 state"));
    gui::test::snapshot(f.r(), "music-component-lua.png");
    f.r().key(SDLK_SPACE);
    f.settle();
    CHECK(f.node("music.status").hint.name.find("Tap") != std::string::npos);
    f.click("music.trace.line");
    f.frame();
    CHECK(f.code().visible);
    CHECK(f.code().caretLineColumn().first == 2);
    CHECK(f.code().text() == source);
}

// A score past the interactive Lua budget (music-profile-editor.md): about
// eight million instructions, well within Background's 200 million.
const std::string kLargeScore =
    "local x = 0\nfor i = 1, 4000000 do x = x + i end\nplay(sine(pitch), 0, 'C4', .5)";
constexpr const char* kBackground = "Limits: Background (more code and render work)";
constexpr const char* kInteractive = "Limits: Interactive (the usual limits)";

TEST_CASE("music editor: a larger score is checked, written and reopened under its own limits") {
    Studio f;
    if (!f.music) return;
    f.create();
    f.click("music.mix");
    f.frame();
    REQUIRE(dynamic_cast<ui::Toggle&>(f.node("music.mix")).on());
    f.type(kLargeScore);
    f.settle();
    INFO(f.diagnostic("music.status"));
    // Interactive limits refuse it and point at the choice.
    CHECK(f.text("music.status").find("Larger limits are in Draft…") != std::string::npos);
    const auto version = f.app->head().version;
    f.click("music.draft");
    f.choose(kBackground);
    // Choosing limits changes nothing in the song, and says what it pauses.
    CHECK(f.app->head().version == version);
    CHECK(f.text("music.status").find("In mix is paused") != std::string::npos);
    f.settle();
    CHECK(f.text("music.status").find("Background limits write this score") != std::string::npos);
    CHECK(f.text("music.place").find("Background limits") != std::string::npos);
    CHECK(f.text("music.cost").find("of Background budget") != std::string::npos);
    CHECK_FALSE(dynamic_cast<ui::Toggle&>(f.node("music.mix")).on());
    CHECK_FALSE(f.node("music.mix").enabled);
    f.click("music.write");
    f.settle();
    REQUIRE(f.app->head().items.size() == 1);
    auto first = f.item();
    CHECK(first["recipe"]["profile"] == "background");

    // Reopening the take keeps its limits for checks, previews and writes.
    REQUIRE(f.music->open("it_1"));
    f.settle();
    CHECK(f.text("music.place").find("Background limits") != std::string::npos);
    CHECK(f.text("music.status").find("Background limits write this score") != std::string::npos);
    f.click("music.write");
    f.settle();
    auto second = f.item();
    CHECK(second["take"] != first["take"]);
    CHECK(second["recipe"]["profile"] == "background");

    // Going back to interactive limits is an explicit choice, and the
    // engine's refusal leaves the take as it was.
    f.click("music.draft");
    f.choose(kInteractive);
    CHECK(f.text("music.place").find("Interactive limits (saved Background)") != std::string::npos);
    CHECK(f.text("music.status").find("the active take keeps Background") != std::string::npos);
    CHECK(f.node("music.mix").enabled);
    CHECK(dynamic_cast<ui::Toggle&>(f.node("music.mix")).on());
    f.settle();
    f.click("music.write");
    f.settle();
    CHECK(f.item()["take"] == second["take"]);
    CHECK(f.item()["recipe"]["profile"] == "background");
}

TEST_CASE("music editor: a new score offers three limits and starts interactive") {
    Studio f;
    if (!f.music) return;
    f.create();
    f.click("music.draft");
    f.frame();
    int limits = 0;
    for (const auto& entry : ui::menuItems(f.node("music.menu")))
        if (entry.label.starts_with("Limits: ")) {
            ++limits;
            CHECK(entry.checked == (entry.label == kInteractive));
        }
    CHECK(limits == 3);
    f.r().closePopup();
    f.frame();
    // An interactive score sends no profile, so its status says nothing new.
    CHECK(f.text("music.place").find("limits") == std::string::npos);
}
