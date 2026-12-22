// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Changing a stage inside a note: other sounds, wires and drawn harmonics.
#include "music_studio.h"

namespace {
using namespace supple;
using namespace supple::gui::test;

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
    CHECK(f.app->audition().status().playing);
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
    CHECK(f.app->audition().status().playing);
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
        CHECK_FALSE(f.app->audition().status().playing);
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
    CHECK(f.app->audition().status().seconds == doctest::Approx(2.002));  // 2 ms release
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
    CHECK(f.app->audition().status().seconds == doctest::Approx(2.002));  // 2 ms release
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
        REQUIRE(f.app->audition().status().playing);
        REQUIRE(f.node("music.trace.use").enabled);
        CHECK(f.text("music.trace.rows").starts_with("Square"));
        CHECK(f.text("music.trace.rows").find("150 ms") != std::string::npos);
        const auto scope = f.text("music.trace.info");
        if (small) gui::test::snapshot(f.r(), "music-stage-square.png");

        f.r().key(SDLK_RIGHTBRACKET, 0);
        f.settle();
        CHECK(f.app->audition().status().playing);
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
    CHECK_FALSE(f.app->audition().status().playing);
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
        CHECK_FALSE(f.app->audition().status().playing);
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
    CHECK_FALSE(f.app->audition().status().playing);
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
    CHECK(f.app->audition().status().playing);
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
    CHECK_FALSE(f.app->audition().status().playing);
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
    CHECK_FALSE(f.app->audition().status().playing);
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
