// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// MIDI learn for the app's actions: binding, takeover and what a press runs.
#include <SDL3/SDL.h>
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <cmath>
#include <memory>
#include <string>
#include <utility>

#include "app_rig.h"
#include "panels/actions_list.h"
#include "panels/floating_panel.h"
#include "plugins/learn_dialog.h"
#include "plugins/param_menu.h"
#include "product_fixture.h"
#include "settings/control_map.h"
#include "supple/base/files.h"
#include "supple/engine/app.h"
#include "supple/json/parse.h"
#include "supple/ui/controls.h"
#include "supple/ui/root.h"
#include "supple/ui/widgets.h"

using namespace supple;
using gui::test::App;
using gui::test::ids;

namespace {
engine::EngineApp::ControlEvent controlEvent(std::uint8_t status, std::uint8_t a, std::uint8_t b,
                                             std::string device = "nanoKONTROL2") {
    engine::EngineApp::ControlEvent e;
    e.midi.bytes[0] = status;
    e.midi.bytes[1] = a;
    e.midi.bytes[2] = b;
    e.device = std::move(device);
    return e;
}

// An action bound to a CC on channel 1, from any input.
gui::ActionControl actionControl(std::string action, int cc,
                                 model::ControlMode mode = model::ControlMode::Absolute,
                                 bool softTakeover = false) {
    gui::ActionControl a;
    a.action = std::move(action);
    a.control = {model::ControlKind::Cc, 1, cc, ""};
    a.mode = mode;
    a.softTakeover = softTakeover;
    return a;
}
}  // namespace

TEST_CASE("MIDI learn: the actions list binds a controller to an action, saved; a press runs it") {
    App a;
    if (!a.ok) return;
    const auto controlsFile = a.dir / "config" / "controls.json";
    a.actions = std::make_unique<gui::AppActions>(a.registry, *a.commands, a.selection,
                                                  actions::Keymap::defaultFile(gui::test::slug()),
                                                  controlsFile);
    gui::openActionsList(*a.root, *a.actions);
    a.type("add master");
    a.key("Ctrl+L");
    REQUIRE(a.root->find("learn"));
    CHECK(a.app->learning());
    a.root->frame(false);
    CHECK_FALSE(a.root->click("learn.ok"));  // nothing heard yet: OK is off
    REQUIRE(a.root->find("learn"));
    // The control moved last is the one shown.
    a.actions->controls().hear({controlEvent(0xb0, 40, 127), controlEvent(0xb0, 41, 127)});
    a.root->frame(false);
    CHECK(a.root->find("learn.control.value")->valueText() == "CC 41 · ch 1 · nanoKONTROL2");
    CHECK(a.root->find("learn.device.set")->valueText() == "Any MIDI input");
    REQUIRE(a.root->click("learn.device.set"));
    CHECK(a.root->find("learn.device.set")->valueText() == "Only nanoKONTROL2");
    a.snapshot("actions-midi-learn-dialog.png");
    REQUIRE(a.root->click("learn.ok"));
    CHECK_FALSE(a.root->find("learn"));
    CHECK_FALSE(a.app->learning());
    CHECK_FALSE(a.actions->controls().learning());
    CHECK(a.actions->controls().describe("track.add:master") == "CC 41 · ch 1");
    a.snapshot("actions-midi-learn.png");
    auto saved = gui::ControlMap::load(controlsFile);
    REQUIRE(saved);
    REQUIRE(saved->bindings().size() == 1);
    CHECK(saved->bindings()[0].action == "track.add:master");
    CHECK(saved->bindings()[0].control.device == "nanoKONTROL2");
    a.root->closePopups();

    // A press runs it once; the release, another input or another CC do not.
    const std::size_t masters = a.tracks("master");
    a.actions->controls().hear({controlEvent(0xb0, 41, 127)});
    CHECK(a.tracks("master") == masters + 1);
    a.actions->controls().hear({controlEvent(0xb0, 41, 0)});
    a.actions->controls().hear({controlEvent(0xb0, 41, 127, "USB Keyboard")});
    a.actions->controls().hear({controlEvent(0xb0, 42, 127)});
    CHECK(a.tracks("master") == masters + 1);

    // Learning the same control for another action moves it there.
    gui::openActionsList(*a.root, *a.actions);
    a.type("add buss");
    a.key("Ctrl+L");
    a.actions->controls().hear({controlEvent(0xb0, 41, 127)});
    a.root->frame(false);
    REQUIRE(a.root->click("learn.device.set"));
    REQUIRE(a.root->click("learn.ok"));
    CHECK(a.actions->controls().describe("track.add:master").empty());
    CHECK(a.actions->controls().describe("track.add:buss") == "CC 41 · ch 1");
    // Remove takes it off again.
    a.key("Ctrl+L");
    a.root->frame(false);
    CHECK(a.root->find("learn.control.value")->valueText() == "CC 41 · ch 1 · nanoKONTROL2");
    REQUIRE(a.root->click("learn.remove"));
    CHECK(a.actions->controls().describe("track.add:buss").empty());
    saved = gui::ControlMap::load(controlsFile);
    REQUIRE(saved);
    CHECK(saved->empty());
    // Cancel leaves everything as it was, and stops listening.
    a.key("Ctrl+L");
    a.actions->controls().hear({controlEvent(0xb0, 50, 127)});
    a.root->frame(false);
    REQUIRE(a.root->click("learn.cancel"));
    CHECK(a.actions->controls().describe("track.add:buss").empty());
    CHECK_FALSE(a.actions->controls().learning());
}

TEST_CASE("MIDI learn: knobs drive the selected tracks' volume and pan, a step per movement") {
    App a;
    if (!a.ok) return;
    a.app->setFixedClock(1'000'000);
    for (const char* name : {"A", "B"})
        REQUIRE(a.dispatcher->execute({"track.add",
                                       *json::parse(std::string(R"({"name":")") + name + R"("})"),
                                       cmd::Origin{cmd::Origin::Type::Test, "t", {}}}));
    a.selection.selectTracks(ids({"tr_1", "tr_2"}));
    a.actions->controls().map().bind(actionControl("control.track.volume", 7));
    a.actions->controls().map().bind(
        actionControl("control.track.pan", 10, model::ControlMode::Relative2));
    auto track = [&](const char* id) { return *a.app->head().tracks.find(*model::Id::parse(id)); };
    const std::size_t before = a.app->versions().history(1000).size();
    a.actions->controls().hear({controlEvent(0xb0, 7, 127)});
    CHECK(track("tr_1").volumeDb == doctest::Approx(12.0));
    CHECK(track("tr_2").volumeDb == doctest::Approx(12.0));
    a.actions->controls().hear({controlEvent(0xb0, 7, 0)});
    CHECK(track("tr_1").volumeDb <= model::kSilenceDb);
    a.actions->controls().hear({controlEvent(0xb0, 7, 90)});
    CHECK(track("tr_2").volumeDb == doctest::Approx(ui::faderDb(90.0 / 127)).epsilon(0.001));
    CHECK(a.app->versions().history(1000).size() == before + 1);  // one movement, one step
    // An encoder nudges the pan.
    a.actions->controls().hear({controlEvent(0xb0, 10, 65), controlEvent(0xb0, 10, 65)});
    CHECK(track("tr_1").pan == doctest::Approx(2.0));
    a.actions->controls().hear({controlEvent(0xb0, 10, 63)});
    CHECK(track("tr_1").pan == doctest::Approx(1.0));
    // A pause starts a new undo step.
    a.app->setFixedClock(1'010'000);
    a.actions->controls().hear({controlEvent(0xb0, 7, 127)});
    CHECK(a.app->versions().history(1000).size() == before + 3);
    // Run from the list, it says what it needs.
    std::string error;
    a.notices.onError = [&](const std::string& message) { error = message; };
    (void)a.actions->run("control.track.volume");
    CHECK(error.find("follows a MIDI controller") != std::string::npos);
}

TEST_CASE("MIDI learn: the actions list offers soft takeover for a knob's action, saved") {
    App a;
    if (!a.ok) return;
    const auto controlsFile = a.dir / "config" / "controls.json";
    a.actions = std::make_unique<gui::AppActions>(a.registry, *a.commands, a.selection,
                                                  actions::Keymap::defaultFile(gui::test::slug()),
                                                  controlsFile);
    // A press-only action has nothing to take over.
    gui::openActionsList(*a.root, *a.actions);
    a.type("add master");
    a.key("Ctrl+L");
    a.root->frame(false);
    REQUIRE(a.root->find("learn"));
    CHECK_FALSE(a.root->find("learn.soft"));
    REQUIRE(a.root->click("learn.cancel"));
    a.root->closePopups();

    gui::openActionsList(*a.root, *a.actions);
    a.type("control.track.volume");
    a.key("Ctrl+L");
    a.root->frame(false);
    REQUIRE(a.root->find("learn"));
    CHECK(a.root->find("learn.title")->valueText() ==
          "MIDI learn: Track: volume of selected tracks (MIDI CC)");
    REQUIRE(a.root->find("learn.soft.set"));
    CHECK(a.root->find("learn.soft.set")->valueText() == "Off");
    a.actions->controls().hear({controlEvent(0xb0, 7, 20)});
    a.root->frame(false);
    REQUIRE(a.root->click("learn.soft.set"));
    CHECK(a.root->find("learn.soft.set")->valueText() == "On");
    a.snapshot("actions-midi-learn-takeover.png");
    REQUIRE(a.root->click("learn.ok"));
    auto saved = gui::ControlMap::load(controlsFile);
    REQUIRE(saved);
    REQUIRE(saved->bindings().size() == 1);
    CHECK(saved->bindings()[0].action == "control.track.volume");
    CHECK(saved->bindings()[0].softTakeover);
    // Opened again, the dialog shows it on; turned off, the file leaves it out.
    a.key("Ctrl+L");
    a.root->frame(false);
    CHECK(a.root->find("learn.soft.set")->valueText() == "On");
    REQUIRE(a.root->click("learn.soft.set"));
    REQUIRE(a.root->click("learn.ok"));
    saved = gui::ControlMap::load(controlsFile);
    REQUIRE(saved);
    REQUIRE(saved->bindings().size() == 1);
    CHECK_FALSE(saved->bindings()[0].softTakeover);
    CHECK(readTextFile(controlsFile)->find("soft_takeover") == std::string::npos);

    // A binding with soft_takeover of the wrong type is skipped, naming the field.
    REQUIRE(writeFileAtomic(controlsFile,
                            R"({"schema":"supple.controls/1.0","bindings":[{"action":"x",)"
                            R"("midi":{"kind":"cc","channel":1,"number":7},)"
                            R"("soft_takeover":1}]})"));
    const auto bad = gui::ControlMap::load(controlsFile);
    REQUIRE_FALSE(bad);
    CHECK(bad.error().path == "/bindings/0/soft_takeover");
    CHECK(bad->empty());
    // A binding needs its action; members the app does not know are left alone.
    REQUIRE(writeFileAtomic(controlsFile,
                            R"({"schema":"supple.controls/1.0","bindings":[)"
                            R"({"action":"x","midi":{"kind":"cc","channel":1,"number":7},"n":1},)"
                            R"({"midi":{"kind":"cc","channel":1,"number":8}}]})"));
    const auto unnamed = gui::ControlMap::load(controlsFile);
    REQUIRE(unnamed.problems.size() == 1);
    CHECK(unnamed.error().path == "/bindings/1/action");
    CHECK(unnamed.error().code == "schema.required");
    CHECK(unnamed->bindingsFor("x").size() == 1);
}

TEST_CASE(
    "MIDI learn: with soft takeover, a knob takes the tracks' volume and pan on reaching it") {
    App a;
    if (!a.ok) return;
    a.app->setFixedClock(1'000'000);
    for (const char* name : {"A", "B"})
        REQUIRE(a.dispatcher->execute({"track.add",
                                       *json::parse(std::string(R"({"name":")") + name + R"("})"),
                                       cmd::Origin{cmd::Origin::Type::Test, "t", {}}}));
    a.selection.selectTracks(ids({"tr_1", "tr_2"}));
    gui::ActionControl volume =
        actionControl("control.track.volume", 7, model::ControlMode::Absolute, true);
    a.actions->controls().map().bind(volume);
    a.actions->controls().map().bind(
        actionControl("control.track.pan", 10, model::ControlMode::Absolute, true));
    auto track = [&](const char* id) { return *a.app->head().tracks.find(*model::Id::parse(id)); };
    REQUIRE(a.dispatcher->execute({"track.set", *json::parse(R"({"track":"tr_2","volume_db":-12})"),
                                   cmd::Origin{cmd::Origin::Type::Test, "t", {}}}));
    const double db1 = track("tr_1").volumeDb, db2 = track("tr_2").volumeDb;
    const auto cc = [](double position) {
        return static_cast<std::uint8_t>(std::lround(position * 127));
    };
    const std::uint8_t at1 = cc(ui::faderPosition(db1)), at2 = cc(ui::faderPosition(db2));
    REQUIRE(at2 + 10 < at1);
    // Far below both: nothing moves.
    a.actions->controls().hear({controlEvent(0xb0, 7, 0)});
    a.actions->controls().hear({controlEvent(0xb0, 7, 3)});
    CHECK(track("tr_1").volumeDb == db1);
    CHECK(track("tr_2").volumeDb == db2);
    // Reaching the lower track takes it alone; it follows from there.
    a.actions->controls().hear({controlEvent(0xb0, 7, at2)});
    CHECK(track("tr_1").volumeDb == db1);
    CHECK(track("tr_2").volumeDb == doctest::Approx(ui::faderDb(at2 / 127.0)).epsilon(0.001));
    a.actions->controls().hear({controlEvent(0xb0, 7, static_cast<std::uint8_t>(at2 + 5))});
    CHECK(track("tr_1").volumeDb == db1);
    CHECK(track("tr_2").volumeDb == doctest::Approx(ui::faderDb((at2 + 5) / 127.0)).epsilon(0.001));
    // Passing the higher one takes it too.
    a.actions->controls().hear({controlEvent(0xb0, 7, static_cast<std::uint8_t>(at1 + 3))});
    CHECK(track("tr_1").volumeDb == doctest::Approx(ui::faderDb((at1 + 3) / 127.0)).epsilon(0.001));
    CHECK(track("tr_2").volumeDb == track("tr_1").volumeDb);
    // Pan waits for the knob to reach the centre.
    a.actions->controls().hear({controlEvent(0xb0, 10, 127)});
    CHECK(track("tr_1").pan == 0.0);
    a.actions->controls().hear({controlEvent(0xb0, 10, 64)});
    a.actions->controls().hear({controlEvent(0xb0, 10, 127)});
    CHECK(track("tr_1").pan == doctest::Approx(100.0));
    // Without it, the knob jumps the value at once.
    volume.softTakeover = false;
    a.actions->controls().map().bind(volume);
    a.actions->controls().hear({controlEvent(0xb0, 7, 0)});
    CHECK(track("tr_1").volumeDb <= model::kSilenceDb);
}

TEST_CASE("MIDI learn: a knob drives the master playrate along the transport knob's travel") {
    App a;
    if (!a.ok) return;
    a.app->setFixedClock(1'000'000);
    a.actions->controls().map().bind(actionControl("control.transport.playrate", 20));
    a.actions->controls().map().bind(
        actionControl("control.transport.playrate", 21, model::ControlMode::Relative2));
    auto rate = [&] { return a.app->head().project->playrate.rate; };
    const std::size_t before = a.app->versions().history(1000).size();
    a.actions->controls().hear({controlEvent(0xb0, 20, 127)});
    CHECK(rate() == doctest::Approx(4.0));
    a.actions->controls().hear({controlEvent(0xb0, 20, 0)});
    CHECK(rate() == doctest::Approx(0.25));
    a.actions->controls().hear({controlEvent(0xb0, 20, 64)});
    CHECK(rate() == 1.0);  // the middle of the travel is exactly 1.0
    CHECK(a.app->versions().history(1000).size() == before + 1);  // one movement, one step
    // The range chosen for the transport knob applies.
    a.actions->controls().playrateRange = 2;  // 0.75-1.5
    a.actions->controls().hear({controlEvent(0xb0, 20, 127)});
    CHECK(rate() == doctest::Approx(1.5));
    // An encoder moves it ten cents a step.
    a.actions->controls().hear({controlEvent(0xb0, 21, 63)});
    CHECK(rate() == doctest::Approx(1.5 * std::exp2(-10 / 1200.0)));
    // With soft takeover the knob waits until it reaches the rate, then follows.
    a.actions->controls().map().bind(
        actionControl("control.transport.playrate", 20, model::ControlMode::Absolute, true));
    const double held = rate();
    a.actions->controls().hear({controlEvent(0xb0, 20, 0)});
    a.actions->controls().hear({controlEvent(0xb0, 20, 10)});
    CHECK(rate() == held);
    a.actions->controls().hear({controlEvent(0xb0, 20, 127)});  // crossing it takes over
    CHECK(rate() == doctest::Approx(1.5));
    a.actions->controls().hear({controlEvent(0xb0, 20, 64)});
    CHECK(rate() == 1.0);
}

TEST_CASE("MIDI learn: a knob learned for a press-only action gets a warning") {
    App a;
    if (!a.ok) return;
    gui::openActionsList(*a.root, *a.actions);
    a.type("transport.playrate.set");
    a.key("Ctrl+L");
    a.root->frame(false);
    REQUIRE(a.root->find("learn"));
    CHECK(a.root->find("learn.title")->valueText() == "MIDI learn: Transport: playrate set");
    auto warning = [&] { return a.root->find("learn.warning"); };
    // A button sends 127 and 0: no warning.
    a.actions->controls().hear({controlEvent(0xb0, 30, 127)});
    a.actions->controls().hear({controlEvent(0xb0, 30, 0)});
    a.root->frame(false);
    CHECK_FALSE(warning()->visibleInTree());
    // A knob sends many values: the dialog names the action that follows it.
    a.actions->controls().hear({controlEvent(0xb0, 31, 10), controlEvent(0xb0, 31, 11)});
    a.actions->controls().hear({controlEvent(0xb0, 31, 12)});
    a.root->frame(false);
    REQUIRE(warning()->visibleInTree());
    CHECK(warning()->valueText().find("Transport: playrate (MIDI CC)") != std::string::npos);
    a.snapshot("actions-midi-learn-warning.png");
    a.root->closePopups();
}

TEST_CASE("MIDI learn has one owner across roots, including deferred destruction") {
    App f;
    if (!f.ok) return;
    gui::FloatingPanel panel(*f.platform, *f.window, *f.root, SUPPLE_GUI_FONTS_DIR, "FX", 840, 560,
                             640, 360);
    REQUIRE(panel.ensure());
    panel.open(std::make_unique<ui::Node>("panel"), [] {});
    gui::LearnRequest first;
    first.title = "First parameter";
    gui::openLearnDialog(panel.root(), *f.actions, *f.app, std::move(first));
    auto* old = panel.root().find("learn");
    REQUIRE(old);
    // Replacing from an input callback defers destruction of the old dialog
    // until after the new dialog has registered its app-wide listener.
    auto& replace = old->emplace<ui::Button>("learn.replace", "Replace", [&] {
        gui::LearnRequest second;
        second.title = "Second action";
        gui::openLearnDialog(*f.root, *f.actions, *f.app, std::move(second));
    });
    panel.root().focus(&replace);
    panel.root().key(SDLK_RETURN);
    CHECK_FALSE(panel.root().find("learn"));
    REQUIRE(f.root->find("learn"));
    CHECK(f.app->learning());
    REQUIRE(f.actions->controls().learning());
    panel.close();  // closing the old window must not disable the surviving learn
    f.actions->controls().hear({controlEvent(0xb0, 21, 64)});
    CHECK(f.root->find("learn.control.value")->valueText().find("CC 21") == 0);
    f.root->closePopup();
    CHECK_FALSE(f.app->learning());
    CHECK_FALSE(f.actions->controls().learning());
}
