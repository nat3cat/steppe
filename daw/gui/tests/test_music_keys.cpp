// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The test keyboard: which keys play, how hard, how long and with what pressure.
#include "music_studio.h"

namespace {
using namespace supple;
using namespace supple::gui::test;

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
    const auto first = f.app->audition().status();
    REQUIRE(first.playing);
    CHECK(first.seconds == doctest::Approx(.45));
    CHECK_FALSE(first.scoreBeat.has_value());
    gui::test::snapshot(f.r(), "music-keys-light.png");
    click({sharp.x + 4, b.bottom() - 6});  // D2 has no sample
    CHECK(f.app->audition().status().path == first.path);
    CHECK(keyboard.valueText() == "C#2");
    f.r().focus(&keyboard);
    f.r().key(SDLK_RIGHT, 0);
    f.settle();
    CHECK(keyboard.valueText() == "E2");
    CHECK(f.app->audition().status().path != first.path);
    f.r().key(SDLK_RIGHT, 0);
    f.settle();
    CHECK(keyboard.valueText() == "G9");
    f.click("music.preview");
    CHECK_FALSE(f.app->audition().status().playing);
    f.click("music.preview");
    f.settle();
    CHECK(f.app->audition().status().playing);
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
    REQUIRE(f.app->audition().status().playing);
    CHECK_FALSE(f.app->audition().status().scoreBeat.has_value());
    gui::test::snapshot(f.r(), "music-keys.png");
    f.manualBackend->run(128);
    f.app->tick();
    f.frame();
    CHECK_FALSE(f.app->audition().status().playing);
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
        REQUIRE(f.app->audition().status().playing);
        CHECK_FALSE(f.app->audition().status().scoreBeat.has_value());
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
            REQUIRE(f.app->audition().status().playing);
            CHECK(f.app->audition().status().scoreBeat.has_value() == phrase);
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
        CHECK(f.app->audition().status().playing);
    }
    SUBCASE("a later audition takes priority while the check is running") {
        f.r().key(SDLK_RETURN, ui::kCtrl);
        f.exec("music.preview", Value::object({{"source", "note(0,60,1)"}, {"play", true}}));
        const auto other = f.app->audition().status().path;
        f.settle();
        REQUIRE(!other.empty());
        CHECK(f.app->audition().status().path == other);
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
        const auto label = f.app->audition().status().path;
        f.r().pointer({.type = Type::Move, .pos = g});
        f.settle();
        CHECK(f.text("music.keys") == "C3");
        CHECK(f.app->audition().status().path == label);
    }
    SUBCASE("a key click takes the value in the field") {
        f.fill("music.ctrl.1.value", "0.7");
        f.r().pointer({.type = Type::Down, .pos = g, .button = 1});
        f.r().pointer({.type = Type::Up, .pos = g, .button = 1});
        f.settle();
        CHECK(f.text("music.ctrl.1.value") == "0.7");
        CHECK(f.text("music.keys") == "G3");
        const auto info = f.app->audition().status();
        REQUIRE(info.playing);
        CHECK_FALSE(info.scoreBeat.has_value());
        f.click("music.loop");
        f.click("music.mix");
        f.settle();
        CHECK(f.app->audition().status().path == info.path);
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
    CHECK(f.app->audition().status().playing);
    CHECK(f.app->audition().status().seconds == doctest::Approx(.5));
    f.type("local v = phrase([[\n1: C4:w\n2: Q2:w\n]])\nnote(v)");
    f.settle();
    REQUIRE_FALSE(f.code().marks().empty());
    CHECK(f.code().marks().front().line == 3);
    CHECK(f.code().marks().front().column == 4);
    CHECK(f.app->head().items.empty());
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
    REQUIRE(f.app->audition().status().seconds == doctest::Approx(.6));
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
    CHECK(f.app->audition().status().seconds == doctest::Approx(5.25));
    CHECK(f.text("music.trace.title").find("5.25 s") != std::string::npos);
    CHECK(f.text("music.status").find("C4    Velocity 0.81") != std::string::npos);
    CHECK(f.text("music.status").find("(sing)") != std::string::npos);
    CHECK(level() == doctest::Approx(original).epsilon(.001));
    gui::test::snapshot(f.r(), "music-hold.png");
    f.click("music.preview");  // Stop, then Try key.
    f.frame();
    f.click("music.preview");
    f.settle();
    CHECK(f.app->audition().status().seconds == doctest::Approx(5.25));
    CHECK(level() == doctest::Approx(original).epsilon(.001));
    f.click("music.hold");
    f.choose("8 s");
    f.click("music.hold");
    f.choose("0.05 s");
    f.settle();
    CHECK(f.app->audition().status().seconds == doctest::Approx(.3));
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
    const auto offered = f.app->audition().status().path;
    const auto title = f.text("music.trace.title");
    const auto duration = f.app->audition().status().seconds;
    REQUIRE(duration < 2);
    f.click("music.hold");
    f.choose("5 s");
    f.settle();
    CHECK(f.text("music.hold") == "Hold 5 s");
    CHECK(f.app->audition().status().path == offered);
    CHECK(f.text("music.trace.title") == title);
    REQUIRE(f.node("music.note.use").enabled);
    CHECK(f.code().text() == source);
    f.click("music.note.use");
    f.settle();
    CHECK(f.code().text().find("[E4 B4]:q(oh)") != std::string::npos);
    f.listen(.6f, 30);
    CHECK(f.app->audition().status().seconds == duration);
    f.r().focus(&f.node("music.keys"));
    f.r().key(SDLK_SPACE, 0);
    f.settle();
    CHECK(f.app->audition().status().seconds >= 5);
}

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
    const auto old = f.app->audition().status().path;
    f.r().pointer({.type = ui::PointerEvent::Type::Move, .pos = {2, 2}});
    f.r().focus(&f.node("music.keys"));
    f.r().key(SDLK_SPACE);
    f.settle();
    CHECK(f.text("music.status").find("Pressure") == std::string::npos);
    INFO(f.text("music.status"));
    CHECK(f.text("music.status").find("Bow") != std::string::npos);
    CHECK(f.app->audition().status().path != old);
    CHECK(f.app->audition().status().playing);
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
    auto before = f.app->audition().status().path;
    auto title = f.text("music.trace.title");
    f.click("music.pressure");
    f.choose("80");
    f.settle();
    CHECK(f.text("music.pressure") == "Pressure 80");
    CHECK(f.app->audition().status().path == before);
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
}  // namespace
