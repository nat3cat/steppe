// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Portable instrument files: opening, dropping, finding and saving them.
#include "music_studio.h"

namespace {
using namespace supple;
using namespace supple::gui::test;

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
    CHECK(f.app->audition().status().playing);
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
    CHECK(f.app->audition().status().playing);
    CHECK(f.app->head().version == previous);
    f.r().key(SDLK_Z, ui::kCtrl);
    f.settle();
    CHECK(f.code().text() == voice);
    CHECK(f.node("music.add-phrase").visible);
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
    CHECK(f.app->audition().status().seconds > .3);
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
    f.notices.onError = [&](std::string text) { error = std::move(text); };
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
}  // namespace
