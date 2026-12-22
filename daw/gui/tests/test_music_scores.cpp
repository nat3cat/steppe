// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The Scores page: finding written scores and updating several at once.
#include "music_studio.h"

namespace {
using namespace supple;
using namespace supple::gui::test;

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
        selection.selectItems(ids({"it_1"}));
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
    f.selection.selectTracks(ids({"tr_1"}));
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
    gui::MidiEditor roll(*f.root, *f.actions);
    auto frame = std::make_unique<ui::Node>("window");
    frame->layout.dir = ui::Layout::Dir::Column;
    frame->emplace<ui::Node>("arrange").layout.height = ui::SizeRule::fraction();
    frame->add(roll.build());
    f.root->setContent(std::move(frame));
    f.selection.selectItems(ids({"it_2"}));  // the wrong item is selected outside the roll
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
    CHECK(f.app->audition().status().path.empty());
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
    CHECK(f.app->audition().status().path.empty());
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
}  // namespace
