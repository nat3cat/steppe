// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Words: trying one on a key or a written note and keeping it in the code.
#include "music_studio.h"

namespace {
using namespace supple;
using namespace supple::gui::test;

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
    REQUIRE(f.app->audition().status().playing);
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
        CHECK(f.app->audition().status().path.empty());
        CHECK(f.text("music.status").find("Dry note") == std::string::npos);
        return;
    }
    SUBCASE("done before the editor polls the device") {
        f.exec("job.wait", Value::object({{"job", f.music->jobId()}}));
        f.click("music.note.done");
        f.settle();
        CHECK_FALSE(f.node("music.note.words").visible);
        CHECK(f.app->audition().status().path.empty());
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
}  // namespace
