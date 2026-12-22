// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Scores over the piano roll: the edits a take keeps and the MIDI part it reads.
#include "music_studio.h"

namespace {
using namespace supple;
using namespace supple::gui::test;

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
    CHECK(f.app->audition().status().seconds == doctest::Approx(.3));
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
    f.selection.selectItems(ids({"it_1"}));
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
    REQUIRE(f.app->audition().status().playing);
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
}  // namespace
