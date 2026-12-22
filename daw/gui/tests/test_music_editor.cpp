// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The draft itself: writing, takes, undo, the library, tuning and its limits.
#include "music_studio.h"

namespace {
using namespace supple;
using namespace supple::gui::test;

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
    REQUIRE(f.app->audition().status().playing);
    CHECK(f.app->audition().status().seconds == doctest::Approx(.5));
    CHECK(f.text("music.preview") == "Stop");
    f.manualBackend->run(4);
    f.app->tick();
    f.frame();
    CHECK(f.app->audition().status().position > 0);
    CHECK(f.music->nextDeadline().has_value());
    f.click("music.preview");
    f.frame();
    CHECK_FALSE(f.app->audition().status().playing);
    f.r().focus(&f.code());
    f.r().key(SDLK_RETURN, ui::kCtrl);
    f.settle();
    CHECK(f.app->audition().status().seconds == doctest::Approx(2));
    CHECK(f.app->head().items.empty());
    CHECK_FALSE(std::filesystem::exists(f.app->rendersDir() / "auditions"));
    // The editor must never stop another owner's audition.
    f.exec("music.preview", Value::object({{"source", "note(0,60,1)"}, {"play", true}}));
    const auto other = f.app->audition().status().path;
    f.panel->close();
    CHECK(f.app->audition().status().path == other);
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
    f.selection.selectTracks(ids({tr}));
    f.create();
    f.selection.selectTracks(ids({f.exec("track.add")["track"].asString()}));
    f.click("music.write");
    f.settle();
    CHECK(f.item()["track"].asString() == tr);
    f.panel->close();
    f.selection.selectItems(ids({"it_1"}));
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
    REQUIRE(f.app->audition().status().playing);
    CHECK(f.text("music.seed") == "2");
    CHECK_FALSE(f.music->draftKey().empty());
    f.click("music.write");
    f.settle();
    CHECK(f.item()["recipe"]["seed"].asInt() == 2);
    CHECK_FALSE(f.app->audition().status().playing);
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
    f.notices.onError = [&](const std::string& e) { error = e; };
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
    CHECK(f.app->audition().status().playing);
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
    f.selection.selectItems(ids({made["item"].asString()}));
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
    f.selection.selectItems(ids({input["item"].asString()}));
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
    REQUIRE(f.app->audition().status().playing);
    f.click("music.write");
    f.settle();
    CHECK_FALSE(f.app->audition().status().playing);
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
        CHECK_FALSE(f.app->audition().status().playing);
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
    REQUIRE(f.app->audition().status().playing);
    const auto first = f.app->audition().status().path;
    f.manualBackend->run(28);
    f.app->tick();
    f.frame();
    CHECK(f.app->audition().status().path == first);
    f.type("emit(sine(230),0,.125)");
    f.settle();
    CHECK(f.app->audition().status().path == first);
    f.r().key(SDLK_RETURN, ui::kCtrl);
    f.settle();
    CHECK(f.app->audition().status().playing);
    CHECK(f.app->audition().status().path != first);
    f.click("music.preview");
    CHECK_FALSE(f.app->audition().status().playing);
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
        CHECK_FALSE(f.app->audition().status().playing);
    }
    SUBCASE("release, hear and undo in one step") {
        auto pos = f.digit(0, 15);
        pos.x += 72;
        f.r().pointer({ui::PointerEvent::Type::Up, pos, 1, 1, ui::kCtrl});
        f.settle();
        CHECK(f.app->audition().status().playing);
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
        CHECK(f.app->audition().status().seconds == doctest::Approx(.75));
        CHECK(f.node("music.status").hint.name.starts_with("Dry note    Line 4"));
    }
    f.r().key(SDLK_RETURN, ui::kCtrl);
    f.settle();
    CHECK(f.app->audition().status().seconds == doctest::Approx(2));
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
    REQUIRE(f.app->audition().status().seconds == doctest::Approx(.75));
    const auto before = f.code().text();
    const int digit = static_cast<int>(before.find(".1)") - before.find('\n'));
    SUBCASE("compare with undo and redo") {
        f.dragDigit(1, digit, 1);
        f.settle();
        auto take = f.app->audition().status().path;
        f.r().key(SDLK_Z, ui::kCtrl);
        f.settle();
        CHECK(f.code().text() == before);
        CHECK(f.app->audition().status().path != take);
        CHECK(f.app->audition().status().seconds == doctest::Approx(.75));
        f.r().key(SDLK_Y, ui::kCtrl);
        f.settle();
        CHECK(f.app->audition().status().seconds == doctest::Approx(.75));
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
        CHECK(f.app->audition().status().seconds == doctest::Approx(2));
        CHECK(f.node("music.status").hint.name.starts_with("Full score"));
        return;
    }
    f.settle();
    CHECK(f.app->audition().status().seconds == doctest::Approx(.75));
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

TEST_CASE("music editor: a score too large for a direct call is checked, heard and written") {
    Studio f;
    if (!f.music) return;
    f.create();
    f.click("music.mix");
    // About eight million Lua instructions.
    f.type("local x = 0\nfor i = 1, 4000000 do x = x + i end\nplay(sine(pitch), 0, 'C4', .5)");
    f.settle();
    INFO(f.diagnostic("music.status"));
    CHECK(f.text("music.summary").starts_with("Audio"));
    CHECK(f.text("music.cost").find("of render budget") != std::string::npos);
    CHECK(f.node("music.mix").enabled);
    f.click("music.write");
    f.settle();
    REQUIRE(f.app->head().items.size() == 1);
    REQUIRE(f.music->open("it_1"));
    f.settle();
    auto first = f.item();
    f.click("music.write");
    f.settle();
    CHECK(f.item()["take"] != first["take"]);
}

TEST_CASE("music editor: the cost menu shares a score's cost among its voices") {
    Studio f;
    if (!f.music) return;
    f.create();
    f.type(
        "play(sine(pitch), 0, 'C4', 1)\n"
        "play(sine(pitch) + sine(pitch * 2) * decay(.2), 1, 'C4', 1)");
    f.settle();
    CHECK(f.text("music.cost") == "Under 1% of render budget");
    f.click("music.cost");
    f.frame();
    double sum = 0;
    const auto rows = ui::menuItems(f.node("music.menu"));
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].label.find("Line 2") != std::string::npos);  // the most expensive first
    for (const auto& row : rows) {
        REQUIRE(row.shortcut.ends_with("%"));
        sum += std::stod(row.shortcut.substr(row.shortcut.rfind(' ') + 1));
    }
    CHECK(sum == doctest::Approx(100).epsilon(.01));
}
}  // namespace
