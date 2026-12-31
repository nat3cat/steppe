// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The transport bar: transport, tempo, playrate and the engine readout.
#include <SDL3/SDL.h>
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <chrono>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "app_rig.h"
#include "plugins/param_menu.h"
#include "settings/preferences.h"
#include "shell/edit_runner.h"
#include "shell/ui_persistence.h"
#include "supple/audio/audio_file.h"
#include "supple/base/files.h"
#include "supple/base/sleep.h"
#include "supple/engine/app.h"
#include "supple/engine/dummy_backend.h"
#include "supple/json/parse.h"
#include "supple/ui/controls.h"
#include "supple/ui/forms.h"
#include "supple/ui/list.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"
#include "supple/ui/text_field.h"
#include "supple/views/envelope_lane.h"
#include "transport/tap_tempo_button.h"
#include "transport/transport_bar.h"

using namespace supple;
using gui::test::App;
using gui::test::AppShell;
using gui::test::pressAt;

namespace {

struct RateApp : App {
    std::unique_ptr<gui::TransportBar> bar;
    std::vector<std::string> errors;
    RateApp() {
        REQUIRE(ok);
        notices.onError = [this](const std::string& error) { errors.push_back(error); };
        bar = std::make_unique<gui::TransportBar>(*actions, *root);
        auto frame = std::make_unique<ui::Node>("rate.test");
        frame->layout.dir = ui::Layout::Dir::Column;
        frame->add(bar->build());
        root->setContent(std::move(frame));
        bar->sync();
        root->frame(false);
    }
    json::Value exec(const char* command, json::Value args = json::Value::object()) {
        auto result = requireValue(
            dispatcher->execute({command, std::move(args), {cmd::Origin::Type::Ui, "test", {}}}));
        bar->sync();
        return result;
    }
    void rate(double value) {
        auto args = json::Value::object({{"rate", value}});
        exec("transport.playrate.set", std::move(args));
    }
    double rate() const { return app->head().project->playrate.rate; }
    ui::Knob& knob() { return *dynamic_cast<ui::Knob*>(root->find("transport.rate")); }
    void menu(std::size_t row, const char* control = "transport.rate") {
        REQUIRE(root->click(control, 3));
        root->frame(false);
        auto* list = root->find("transport.rate.menu");
        REQUIRE(list);
        const ui::Point p = ui::menuRowCentre(*list, static_cast<std::size_t>(row));
        root->pointer({ui::PointerEvent::Type::Move, p});
        root->pointer({ui::PointerEvent::Type::Down, p, 1});
        root->pointer({ui::PointerEvent::Type::Up, p, 1});
        root->frame(false);
        CHECK_FALSE(root->find("transport.rate.menu"));
    }
};

}  // namespace

TEST_CASE("the metronome button's right click sets how loud it is, and the app keeps it") {
    RateApp a;
    gui::test::ScratchDir scratch("click-level");
    const auto file = scratch.path / "preferences.json";
    gui::PreferencesStore preferences(*a.app, {}, file);
    int kept = 0;
    a.bar->onClickLevel = [&](double db) {
        ++kept;
        REQUIRE(preferences.change([&](gui::Preferences& p) { p.clickVolumeDb = db; }));
    };
    const auto level = [&] { return a.app->transport().metronome().volumeDb; };
    REQUIRE(level() == -6);
    REQUIRE(a.root->click("transport.metronome", 3));
    a.root->frame(false);
    CHECK_FALSE(a.app->transport().metronome().enabled);  // only the left click switches it
    auto* slider = dynamic_cast<ui::Slider*>(a.root->find("transport.metronome.level"));
    REQUIRE(slider);
    CHECK(slider->value() == doctest::Approx(54.0 / 66));
    CHECK(a.root->find("transport.metronome.level.value")->valueText() == "-6.0 dB");
    a.snapshot("click-level.png");
    // A drag is heard at once and kept when it ends.
    const ui::Rect r = slider->bounds();
    const ui::Point from{r.x + r.w / 2, r.y + r.h / 2};
    a.root->pointer({ui::PointerEvent::Type::Move, from});
    a.root->pointer({ui::PointerEvent::Type::Down, from, 1});
    a.root->pointer({ui::PointerEvent::Type::Move, {from.x - 30, from.y}, 1});
    a.root->flushMotion();
    const double dragged = level();
    CHECK(dragged < -7);
    CHECK(kept == 0);
    a.root->pointer({ui::PointerEvent::Type::Up, {from.x - 30, from.y}, 1});
    CHECK(kept == 1);
    CHECK(preferences.values().clickVolumeDb == dragged);
    // To the bottom of it, and back to the default by a double click.
    a.root->key(SDLK_HOME, 0);
    CHECK(level() == -60);
    a.root->pointer({ui::PointerEvent::Type::Down, from, 1, 2});
    a.root->pointer({ui::PointerEvent::Type::Up, from, 1, 2});
    CHECK(level() == -6);
    a.root->key(SDLK_END, 0);
    CHECK(level() == 6);
    a.root->key(SDLK_ESCAPE, 0);
    a.root->frame(false);
    CHECK_FALSE(a.root->find("transport.metronome.level"));
    // The next start has it, and an engine started later plays it.
    App next;
    REQUIRE(next.ok);
    const auto loaded = gui::Preferences::load(file);
    REQUIRE(loaded);
    gui::PreferencesStore again(*next.app, *loaded, file);
    CHECK(next.app->transport().metronome().volumeDb == 6);
    CHECK_FALSE(next.app->transport().metronome().enabled);
}

TEST_CASE("tap tempo fills the tempo form and applies only on Set or Enter") {
    App a;
    REQUIRE_MESSAGE(a.ok, "tap tempo needs an offscreen GL context");
    gui::TransportBar bar(*a.actions, *a.root);
    a.root->setContent(bar.build());
    a.root->frame(false);
    REQUIRE(a.root->click("transport.tempo"));
    a.root->frame(false);
    auto* field = dynamic_cast<ui::TextField*>(a.root->find("tempo.field"));
    auto* tap = dynamic_cast<gui::TapTempoButton*>(a.root->find("tempo.tap"));
    REQUIRE(field);
    REQUIRE(tap);
    // A supplied clock exercises actual pointer clicks without sleeps or
    // wall-clock assertions. The UI toolkit does not carry event timestamps.
    gui::TapTempo::TimePoint now{};
    tap->now = [&] { return now; };
    field->setText("90");
    REQUIRE(a.root->click("tempo.tap"));
    CHECK(field->text() == "90");
    now += std::chrono::milliseconds(500);
    REQUIRE(a.root->click("tempo.tap"));
    CHECK(field->text() == "120");
    now += std::chrono::milliseconds(498);
    REQUIRE(a.root->click("tempo.tap"));
    CHECK(field->text() == "120.2");
    CHECK(a.app->head().timeMap->bpmAt(0) == 120);
    CHECK(a.root->focused() == field);
    a.snapshot("tap-tempo.png");
    SUBCASE("Set applies the tapped value") { REQUIRE(a.root->click("tempo.set")); }
    SUBCASE("Enter applies the tapped value") { a.root->key(SDLK_RETURN, 0); }
    SUBCASE("Cancel discards the tapped value") {
        REQUIRE(a.root->click("tempo.cancel"));
        CHECK(a.app->head().timeMap->bpmAt(0) == 120);
        return;
    }
    CHECK(a.app->head().timeMap->bpmAt(0) == doctest::Approx(120.2));
    CHECK(a.root->find("tempo.form") == nullptr);
}

TEST_CASE("the tempo form stretches audio with the tempo unless it is told not to") {
    App a;
    REQUIRE(a.ok);
    REQUIRE(a.exec("track.add", "{}").isObject());
    audio::AudioData tone;
    tone.sampleRate = 48000;
    tone.channels.assign(1, std::vector<float>(96000, .1f));
    const auto file = a.dir / "tone.wav";
    REQUIRE(audio::writeWav(file, tone));
    REQUIRE(a.exec("item.add",
                   R"({"track":"tr_1","position":0,"audio_file":")" + file.generic_string() + "\"}")
                .isObject());
    std::vector<std::string> said;
    a.notices.onSay = [&](const std::string& text) { said.push_back(text); };
    gui::TransportBar bar(*a.actions, *a.root);
    a.root->setContent(bar.build());
    a.root->frame(false);
    const auto set = [&](const std::string& bpm, bool stretch) {
        REQUIRE(a.root->click("transport.tempo"));
        a.root->frame(false);
        auto* box = dynamic_cast<ui::Checkbox*>(a.root->find("tempo.stretch"));
        REQUIRE(box);
        CHECK(box->checked());
        if (!stretch) REQUIRE(a.root->click("tempo.stretch"));
        dynamic_cast<ui::TextField*>(a.root->find("tempo.field"))->setText(bpm);
        a.root->frame(false);
        a.snapshot("tempo-form.png");
        REQUIRE(a.root->click("tempo.set"));
    };
    const auto rate = [&] { return a.app->head().takes.begin()->value->playrate; };
    set("100", true);
    CHECK(rate() == doctest::Approx(100. / 120));
    CHECK(said.empty());
    set("120", false);
    CHECK(rate() == doctest::Approx(100. / 120));
    REQUIRE(said.size() == 1);
    CHECK(said[0].starts_with("Audio plays at the speed it had"));
    // The playrate that becomes the tempo takes the audio along.
    REQUIRE(a.exec("transport.playrate.set", R"({"rate":1.2})").isObject());
    REQUIRE(a.actions->run("transport.playrate.apply-to-tempo:stretch"));
    CHECK(rate() == doctest::Approx(1));
}

TEST_CASE("the tempo form keeps the exact tempo and refuses what is not one") {
    App a;
    REQUIRE(a.ok);
    REQUIRE(a.exec("tempo.set", R"({"points":[{"beat":0,"bpm":128.256}]})").isObject());
    std::string error;
    a.notices.onError = [&](const std::string& e) { error = e; };
    gui::TransportBar bar(*a.actions, *a.root);
    a.root->setContent(bar.build());
    a.root->frame(false);
    REQUIRE(a.root->click("transport.tempo"));
    a.root->frame(false);
    auto* field = dynamic_cast<ui::TextField*>(a.root->find("tempo.field"));
    REQUIRE(field);
    CHECK(field->text() == "128.256");
    field->setText("90 or so");
    a.root->key(SDLK_RETURN, 0);
    CHECK(error == "Tempo: enter 1 to 1000 BPM");
    CHECK(a.app->head().timeMap->bpmAt(0) == 128.256);
    field->setText("128.256");
    a.root->key(SDLK_RETURN, 0);
    CHECK(a.root->find("tempo.form") == nullptr);
    CHECK(a.app->head().timeMap->bpmAt(0) == 128.256);
}

TEST_CASE("transport: the engine readout is in words and warns only of what happened") {
    engine::EngineStatus st;
    // Stopped: one warning, no format.
    CHECK(gui::engineReadout(st).problems == "Audio stopped");
    CHECK(gui::engineReadout(st).format.empty());
    // Running and well: the rate and the device's period, nothing else.
    st.running = true;
    st.sampleRate = 48000;
    st.block = 64;
    st.period = 256;
    CHECK(gui::engineReadout(st).format == "48 kHz \xc2\xb7 256 samples");
    CHECK(gui::engineReadout(st).problems.empty());
    st.sampleRate = 44100;
    st.period = 0;  // a backend without a period runs in blocks
    CHECK(gui::engineReadout(st).format == "44.1 kHz \xc2\xb7 64 samples");
    st.block = 1;
    CHECK(gui::engineReadout(st).format == "44.1 kHz \xc2\xb7 1 sample");
    // Only the counts that are not zero, each with its noun.
    st.xruns = 1;
    CHECK(gui::engineReadout(st).problems == "1 dropout");
    st.xruns = 3;
    st.processErrors = 1;
    CHECK(gui::engineReadout(st).problems == "3 dropouts \xc2\xb7 1 processing error");
    st.anticipationMisses = 2;
    CHECK(gui::engineReadout(st).problems ==
          "3 dropouts \xc2\xb7 2 render gaps \xc2\xb7 1 processing error");
    st.anticipationMisses = 0;
    st.diskMisses = 1;
    CHECK(gui::engineReadout(st).problems ==
          "3 dropouts \xc2\xb7 1 disk gap \xc2\xb7 1 processing error");

    // The bar reads the same and hands it on (the top bar shows it, not the
    // transport bar); its buttons and readouts share a centre line.
    RateApp a;
    const gui::EngineReadout now = gui::engineReadout(a.app->engineStatus());
    std::optional<gui::EngineReadout> handed;
    a.bar->onEngineReadout = [&](const gui::EngineReadout& r) { handed = r; };
    a.bar->sync();  // stopped: an event pass reads it again
    REQUIRE(handed);
    CHECK(handed->format == now.format);
    CHECK(handed->problems == now.problems);
    CHECK_FALSE(a.root->find("transport.engine"));
    CHECK_FALSE(a.root->find("transport.engine.problems"));
    auto middle = [&](const char* id) {
        const ui::Rect r = a.root->find(id)->bounds();
        return r.y + r.h / 2;
    };
    const float line = middle("transport.play");
    for (const char* id : {"transport.start", "transport.position", "transport.time",
                           "transport.meter", "transport.tempo", "transport.rate"})
        CHECK(std::abs(middle(id) - line) <= 0.5f);
}

// The engine readout is in the top bar, right-aligned just left of the Sidebar
// button, and outlives the bar's rebuilds.
TEST_CASE("playrate transport: drag coalesces undo, readback and double-click reset") {
    RateApp a;
    CHECK(a.root->find("transport.meter")->bounds().x <
          a.root->find("transport.tempo")->bounds().x);
    CHECK(a.root->find("transport.tempo")->bounds().x < a.knob().bounds().x);
    CHECK(a.knob().bounds().x < a.root->find("transport.rate.readout")->bounds().x);
    const auto steps = a.exec("history.list")["versions"].size();
    const auto b = a.knob().bounds();
    const ui::Point p{b.x + b.w / 2, b.y + b.h / 2};
    a.root->pointer({ui::PointerEvent::Type::Down, p, 1});
    a.root->pointer({ui::PointerEvent::Type::Move, {p.x, p.y - 15}, 1});
    a.root->pointer({ui::PointerEvent::Type::Move, {p.x, p.y - 30}, 1});
    a.bar->sync();
    CHECK(a.knob().value() == doctest::Approx(0.7));
    a.root->pointer({ui::PointerEvent::Type::Up, p, 1});
    CHECK(a.rate() == doctest::Approx(std::pow(4.0, 0.4)));
    CHECK(a.exec("history.list")["versions"].size() == steps + 1);
    a.exec("history.undo");
    CHECK(a.rate() == 1);
    a.rate(2);
    a.root->pointer({ui::PointerEvent::Type::Down, p, 1, 2});
    a.root->pointer({ui::PointerEvent::Type::Up, p, 1});
    CHECK(a.rate() == 1);
    CHECK(a.knob().value() == 0.5);
    CHECK(a.errors.empty());
}

TEST_CASE("transport: a stop leaves the player's track alone, stop and end every sound resets it") {
    RateApp a;
    gui::test::installScanned(*a.app, {FIXTURE_CLAP_PATH});
    a.exec("track.add", *json::parse(R"({"name": "Guitar"})"));
    a.exec(
        "track.set",
        *json::parse(R"({"track": "tr_1", "armed": true, "monitor": "on", "record_input": [1]})"));
    a.exec("fx.add", *json::parse(R"({"track": "tr_1", "plugin": "com.suppleaudio.test.gain"})"));
    REQUIRE(a.app->head().fx.size() == 1);
    engine::DummyBackend backend({.mode = engine::DummyBackend::Mode::Manual});
    gui::test::EngineStop stop{*a.app};
    REQUIRE(a.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256, .inputs = 1},
                               engine::EngineOptions{.anticipative = false}));
    const auto cycles = [&] { backend.run(4); };
    cycles();
    const model::Id fx = a.app->head().fx.begin()->id;
    REQUIRE(a.app->instanceOf(fx));
    const auto resets = [&] { return a.app->instanceOf(fx)->resets(); };
    const auto before = resets();
    REQUIRE(a.actions->run("transport.toggle"));
    cycles();
    REQUIRE(a.exec("transport.get")["playing"].asBool());
    REQUIRE(a.actions->run("transport.toggle"));
    cycles();
    CHECK_FALSE(a.exec("transport.get")["playing"].asBool());
    CHECK(resets() == before);
    REQUIRE(a.actions->run("transport.toggle"));
    cycles();
    CHECK(a.actions->keymap().bindingsFor("transport.silence").size() == 1);
    REQUIRE(a.actions->run("transport.silence"));
    cycles();
    CHECK_FALSE(a.exec("transport.get")["playing"].asBool());
    CHECK(resets() > before);
}

TEST_CASE("playrate transport: context menu actions, errors and key-bindable actions") {
    RateApp a;
    a.rate(2);
    a.menu(0);
    CHECK(a.rate() == 1);
    a.menu(1);
    CHECK(a.rate() == doctest::Approx(std::exp2(1.0 / 12)));
    a.menu(2);
    CHECK(a.rate() == doctest::Approx(1));
    a.menu(3);
    CHECK(a.rate() == doctest::Approx(std::exp2(1.0 / 120)));
    a.menu(4);
    CHECK(a.rate() == doctest::Approx(1));
    a.menu(7, "transport.rate.readout");
    CHECK(a.app->head().project->playrate.preservePitch);
    a.menu(7);
    CHECK_FALSE(a.app->head().project->playrate.preservePitch);
    a.rate(1.5);
    a.menu(5);
    CHECK(a.rate() == 1);
    CHECK(a.app->head().timeMap->bpmAt(0) == 180);
    a.rate(4);
    REQUIRE(a.actions->run("transport.playrate.semitone-up"));
    CHECK(a.rate() == 4);
    a.rate(0.25);
    REQUIRE(a.actions->run("transport.playrate.ten-cents-down"));
    CHECK(a.rate() == 0.25);
    a.rate(2);
    auto args = json::Value::object({{"track", "tr_0"}, {"param", "playrate"}});
    json::Value points = json::Value::array(), point = json::Value::object();
    point["beat"] = 0;
    point["value"] = 1.5;
    points.push_back(std::move(point));
    args["points"] = std::move(points);
    a.exec("env.add", std::move(args));
    // The project's own rate is 2x, the drawn level 1.5x, and that is what will play.
    CHECK(a.app->transport().playrate().envelopeValue == 1.5);
    CHECK(a.root->find("transport.rate.value")->valueText() == "1.5");
    const auto records = a.app->records().size();
    a.bar->sync();
    a.bar->sync();
    CHECK(a.app->records().size() == records);  // readback never dispatches/logs a command
    a.menu(5);
    REQUIRE(a.errors.size() == 1);
    CHECK(a.rate() == 2);
    CHECK(a.app->head().timeMap->bpmAt(0) == 180);
    // Even with an active curve, readback must not fight the pointer.
    const auto b = a.knob().bounds();
    const ui::Point p{b.x + 12, b.y + 12};
    const double envelopePosition = a.knob().value();
    a.root->pointer({ui::PointerEvent::Type::Down, p, 1});
    a.root->pointer({ui::PointerEvent::Type::Move, {p.x, p.y - 15}, 1});
    a.bar->sync();
    CHECK(a.knob().value() == doctest::Approx(envelopePosition + 0.1));
    a.root->pointer({ui::PointerEvent::Type::Up, p, 1});
    // The hand has moved the level, so the control stays where it was left.
    CHECK(a.knob().value() == doctest::Approx(envelopePosition + 0.1));
    CHECK(a.app->transport().playrate().envelopeValue == doctest::Approx(a.rate()));
    a.root->pointer({ui::PointerEvent::Type::Down, p, 1, 2});
    a.root->pointer({ui::PointerEvent::Type::Up, p, 1});
    CHECK(a.rate() == 1);
    CHECK(a.root->find("transport.rate.value")->valueText() == "1.0");
    REQUIRE(a.root->click("transport.rate", 3));
    a.root->frame(false);
    a.snapshot("playrate-menu.png");
}

TEST_CASE("playrate transport: the control shows the drawn rate, while it plays the one heard") {
    engine::DummyBackend backend({.mode = engine::DummyBackend::Mode::Manual});
    RateApp a;
    const auto shown = [&] { return a.root->find("transport.rate.value")->valueText(); };
    a.rate(1.137);
    CHECK(shown() == "1.137");
    const auto added = a.exec(
        "env.add",
        *json::parse(
            R"({"track":"tr_0","param":"playrate","points":[{"beat":0,"value":1},{"beat":4,"value":2}]})"));
    const auto id = added.find("env")->asString();
    const auto stands = [&] {
        a.exec("transport.seek", *json::parse(R"({"beat":2})"));
        CHECK(shown() == "1.5");
        CHECK(a.knob().value() > 0.5);
    };
    stands();
    REQUIRE(a.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 480},
                               {.anticipative = false}));
    stands();
    a.exec("transport.play");
    backend.run(40);
    a.app->tick();
    // By what the callback has played, and asking for it is no command.
    const auto records = a.app->records().size();
    for (int i = 0; i < 4; ++i) a.bar->sync(false);
    CHECK(a.app->records().size() == records);
    const double heard = a.app->transport().playrate().effectiveRate;
    CHECK(heard > 1.6);
    CHECK(std::stod(shown()) == doctest::Approx(heard).epsilon(1e-3));
    a.exec("transport.stop");
    backend.run(1);
    stands();
    json::Value args = *json::parse(
        R"({"position":0,"length":4,"points":[{"beat":0,"value":2},{"beat":4,"value":4}]})");
    args["env"] = id;
    a.exec("autoitem.add", std::move(args));
    CHECK(shown() == "3.0");
    args = json::Value::object();
    args["env"] = id;
    args["active"] = false;
    a.exec("env.set", std::move(args));
    CHECK(shown() == "1.137");
    a.app->stopEngine();
}

TEST_CASE("playrate transport: all display ranges center unity and persist outside history") {
    RateApp a;
    const char* ranges[] = {"0.25-4.0", "0.5-2.0", "0.75-1.5", "0.9-1.1"};
    const auto version = a.app->head().version;
    for (std::size_t i = 0; i < 4; ++i) {
        a.menu(9 + i);
        CHECK(a.bar->saveLayout()["playrate_range"].asString() == ranges[i]);
        CHECK(a.knob().value() == 0.5);
        CHECK(a.app->head().version == version);
    }
    a.rate(4);
    CHECK(a.knob().value() == 1);
    CHECK(a.root->find("transport.rate.value")->valueText() == "4.0");
    gui::UiPersistence persistence;
    // Defaults are captured at registration, as they are in main.
    a.bar->loadLayout(json::Value::object());
    persistence.add(
        "transport", [&] { return a.bar->saveLayout(); },
        [&](const json::Value& v) { a.bar->loadLayout(v); });
    const auto path = a.dir / "rate.project";
    persistence.tick(path, 1);
    a.menu(12);
    REQUIRE(persistence.flush(path));
    const auto bytes = requireValue(readFile(gui::UiPersistence::fileFor(path)));
    CHECK(std::string(bytes.begin(), bytes.end()).find("0.9-1.1") != std::string::npos);
    persistence.prepareProjectSwitch();
    a.menu(9);
    persistence.tick(path, 2);
    CHECK(a.bar->saveLayout()["playrate_range"].asString() == "0.9-1.1");
    CHECK(a.rate() == 4);
    persistence.tick(a.dir / "other.project", 3);
    CHECK(a.bar->saveLayout()["playrate_range"].asString() == "0.25-4.0");
    auto bad = json::Value::object({{"playrate_range", "unknown"}});
    a.bar->loadLayout(bad);
    CHECK(a.bar->saveLayout()["playrate_range"].asString() == "0.25-4.0");
    CHECK(a.rate() == 4);
}

TEST_CASE("the transport bar drives the transport, the tempo and the meter") {
    App a;
    if (!a.ok) return;
    const cmd::Origin ui{cmd::Origin::Type::Ui, "gui", {}};
    json::Value start = json::Value::object();
    start["backend"] = "dummy";  // no device: the transport still moves
    start["block"] = 256;
    REQUIRE(a.dispatcher->execute({"engine.start", std::move(start), ui}));
    auto bar = std::make_unique<gui::TransportBar>(*a.actions, *a.root);
    auto frame = std::make_unique<ui::Node>("frame");
    frame->layout.dir = ui::Layout::Dir::Column;
    frame->add(bar->build());
    frame->emplace<ui::Node>("below").layout.height = ui::SizeRule::fixed(40);  // a rule below
    a.root->setContent(std::move(frame));
    bar->sync();
    a.root->frame(false);
    auto get = [&] {
        return requireValue(a.dispatcher->execute({"transport.get", json::Value::object(), ui}));
    };
    CHECK_FALSE(get()["playing"].asBool());
    CHECK_FALSE(bar->nextDeadline());
    bar->sync();
    a.root->frame(false);
    CHECK(a.root->find("transport.position")->valueText() == "1.1.000");
    a.root->click("transport.play");
    CHECK(get()["playing"].asBool());
    const auto statusAt = std::chrono::steady_clock::time_point(std::chrono::seconds(10));
    bar->sync(false, statusAt);
    REQUIRE(bar->nextDeadline());
    CHECK(*bar->nextDeadline() == statusAt + std::chrono::milliseconds(250));
    bar->sync(true, statusAt + std::chrono::milliseconds(100));
    CHECK(*bar->nextDeadline() == statusAt + std::chrono::milliseconds(250));
    bar->sync(false, statusAt + std::chrono::milliseconds(249));
    CHECK(*bar->nextDeadline() == statusAt + std::chrono::milliseconds(250));
    bar->sync(false, statusAt + std::chrono::milliseconds(250));
    CHECK(*bar->nextDeadline() == statusAt + std::chrono::milliseconds(500));
    CHECK(a.root->find("transport.play")->valueText() == "stop");  // drawn as ■
    // Recording needs an armed track with an input.
    auto add = json::Value::object({{"name", "Rec"}});
    auto added = requireValue(a.dispatcher->execute({"track.add", std::move(add), ui}));
    const std::string track = added["track"].asString();
    auto arm = json::Value::object({{"track", track}, {"armed", true}});
    json::Value input = json::Value::array();
    input.push_back(1);
    input.push_back(2);
    arm["record_input"] = std::move(input);
    REQUIRE(a.dispatcher->execute({"track.set", std::move(arm), ui}));
    // The count-in button cycles none, 1, 2, 4 bars (transport.metronome).
    CHECK(a.root->find("transport.count")->valueText() == "count");
    a.root->click("transport.count");
    CHECK(a.app->transport().metronome().countInBars == 1);
    CHECK(a.root->find("transport.count")->valueText() == "count 1");
    for (int expected : {2, 4, 0}) {
        a.root->click("transport.count");
        CHECK(a.app->transport().metronome().countInBars == expected);
    }
    a.root->click("transport.record");
    CHECK(get()["recording"].asBool());
    // Loop and punch need a range before they can be switched on (the bar only
    // toggles them; a ruler drag sets a range).
    auto loopRange = json::Value::object({{"start_seconds", 0}, {"end_seconds", 4}});
    REQUIRE(a.dispatcher->execute({"transport.loop", std::move(loopRange), ui}));
    const bool loopBefore = get()["loop"]["enabled"].asBool();
    a.root->click("transport.loop");
    CHECK(get()["loop"]["enabled"].asBool() != loopBefore);  // the button toggles
    auto punchRange = json::Value::object({{"start_seconds", 0}, {"end_seconds", 2}});
    REQUIRE(a.dispatcher->execute({"transport.punch", std::move(punchRange), ui}));
    const bool punchBefore = get()["punch"]["enabled"].asBool();
    a.root->click("transport.punch");
    CHECK(get()["punch"]["enabled"].asBool() != punchBefore);
    bar->sync();
    a.root->frame(false);
    // The tempo form: click the button, type, Set (the popup closes).
    a.root->click("transport.tempo");
    a.root->frame(false);  // the popup is arranged before anything in it is hit
    auto* field = static_cast<ui::TextField*>(a.root->find("tempo.field"));
    REQUIRE(field);
    field->setText("90");
    a.root->click("tempo.set");
    REQUIRE(a.app->head().timeMap->tempo().size() == 1);
    CHECK(a.app->head().timeMap->tempo()[0].bpm == doctest::Approx(90.0));
    CHECK(a.root->find("tempo.field") == nullptr);  // closed
    // The meter form, the same way.
    a.root->click("transport.meter");
    a.root->frame(false);
    auto* mfield = static_cast<ui::TextField*>(a.root->find("meter.field"));
    REQUIRE(mfield);
    REQUIRE(a.root->click("meter.preset.6/8"));
    CHECK(mfield->text() == "6/8");
    CHECK(a.root->focused() == mfield);
    CHECK(a.app->head().timeMap->meterAt(1).numerator == 4);
    a.snapshot("transport-signature.png");
    mfield->setText("3/4");
    a.root->click("meter.set");
    CHECK(a.app->head().timeMap->meterAt(1).numerator == 3);
    bar->sync();
    a.root->frame(false);
    // Stop and disarm: the golden must not show this run's temporary folder.
    a.root->click("transport.play");
    CHECK_FALSE(get()["recording"].asBool());
    bar->sync();
    CHECK_FALSE(bar->nextDeadline());
    if (auto stopped = a.dispatcher->execute({"engine.stop", json::Value::object(), ui}); !stopped)
        MESSAGE("engine.stop: " << stopped.error().message);
}

TEST_CASE("the transport bar's follow button cycles how the view follows the playhead") {
    App a;
    REQUIRE(a.ok);
    AppShell rig(a);
    gui::Shell& shell = rig.shell;
    a.root->setContent(shell.build(*a.root, *a.actions));
    shell.sync();
    a.root->frame(false);
    views::ArrangeView& arrange = *shell.arrange();
    ui::Node* button = a.root->find("transport.follow");
    REQUIRE(button);
    // After count-in, the last of the transport's buttons.
    CHECK(button->bounds().x > a.root->find("transport.count")->bounds().right());
    CHECK(button->bounds().right() < a.root->find("transport.meter")->bounds().x);
    // Page (the default), off, smooth, and round again.
    CHECK(arrange.follow() == views::Follow::Page);
    CHECK(button->valueText() == "follow page");
    for (auto [mode, text] : {std::pair{views::Follow::Off, "follow off"},
                              {views::Follow::Continuous, "follow smooth"},
                              {views::Follow::Page, "follow page"}}) {
        a.root->click("transport.follow");
        CHECK(arrange.follow() == mode);
        CHECK(button->valueText() == text);
    }
    // The actions set a mode (a key can be bound to each); the button shows it
    // on the next pass, and the per-project UI file keeps it.
    REQUIRE(a.actions->run("ui.follow.continuous"));
    shell.sync();
    CHECK(button->valueText() == "follow smooth");
    CHECK(arrange.saveLayout()["follow"].asString() == "continuous");
    REQUIRE(a.actions->run("ui.follow.off"));
    shell.sync();
    CHECK(button->valueText() == "follow off");
    json::Value layout = arrange.saveLayout();
    layout["follow"] = "page";
    arrange.loadLayout(layout);
    shell.sync();
    CHECK(button->valueText() == "follow page");
    a.root->frame(false);
    a.snapshot("transport-follow.png");
}

TEST_CASE("playrate envelope: main-master menu creates, edits and hides its ratio lane") {
    App a;
    REQUIRE(a.ok);
    AppShell rig(a);
    gui::Shell& shell = rig.shell;
    struct Detach {
        ui::Root& root;
        ~Detach() {
            root.closePopups();
            root.setContent(std::make_unique<ui::Node>("detached"));
        }
    } detach{*a.root};
    auto exec = [&](const char* command, json::Value args) {
        return requireValue(
            a.dispatcher->execute({command, std::move(args), {cmd::Origin::Type::Ui, "test", {}}}));
    };
    auto args = json::Value::object({{"rate", 1.5}});
    exec("transport.playrate.set", std::move(args));
    args = json::Value::object();
    args["type"] = "channel";
    const auto channel = *model::Id::parse(exec("track.add", args)["track"].asString());
    a.root->setContent(shell.build(*a.root, *a.actions));
    shell.installOverlay(*a.root);
    shell.arrange()->gestures().run = [&](const std::string& label,
                                          const std::vector<views::EditStep>& steps) {
        return gui::runEditSteps(*a.commands, label, steps);
    };
    shell.arrange()->gestures().onError = [](const Error& error) { FAIL_CHECK(error.toString()); };
    auto sync = [&] {
        shell.sync();
        a.root->frame(false);
    };
    sync();
    auto menu = [&](model::Id track) -> ui::List* {
        if (track == model::kMaster) {
            REQUIRE(a.actions->run("ui.master.envelopes"));
        } else {
            auto* button = shell.arrange()->tcpPanel().controlNode(track, "env");
            REQUIRE(button);
            pressAt(*a.root, *button);
        }
        a.root->frame(false);
        auto* list = dynamic_cast<ui::List*>(a.root->find("tcp.env." + track.str()));
        REQUIRE(list);
        return list;
    };
    auto* channelMenu = menu(channel);
    CHECK(channelMenu->count() == 7);
    // The channel has all pan controls, even while its saved mode is pan.
    const auto panItems = ui::menuItems(*channelMenu);
    CHECK(panItems[3].label == "Width envelope");
    CHECK(panItems[4].label == "Pan left envelope");
    CHECK(panItems[5].label == "Pan right envelope");
    CHECK(panItems[6].label == "Gain compensation envelope");
    a.root->closePopup();
    auto* list = menu(model::kMaster);
    REQUIRE(list->count() == 4);
    // The master's menu opens under the playrate (its menu leads here), not
    // in the window's corner.
    const ui::Rect rate = a.root->find("transport.rate.readout")->bounds();
    CHECK(list->bounds().y >= rate.bottom() - 1);
    CHECK(list->bounds().x < rate.right());
    CHECK(list->bounds().right() > rate.x);
    list->onActivate(3);
    sync();
    REQUIRE(a.app->head().envelopes.size() == 1);
    const model::Id id = a.app->head().envelopes.begin()->id;
    auto env = [&]() -> const model::Envelope& { return *a.app->head().envelopes.find(id); };
    CHECK(env().target.object == model::kMaster);
    CHECK(env().target.param == "playrate");
    REQUIRE(env().points.size() == 1);
    CHECK(env().points.front().value == 1.5);
    auto* view = shell.arrange();
    const auto row = view->trackLayout().indexOfEnv(id);
    REQUIRE(row);
    CHECK(*row == 0);
    CHECK_FALSE(view->trackLayout().indexOf(model::kMaster));
    CHECK(view->tcpPanel().envControl(id, "title")->valueText() == "Playrate");
    const auto scale = views::envScale(env());
    REQUIRE(scale);
    const ui::Rect area = views::Lanes::envArea(view->rowRect(*row));
    const float x = view->xAt(a.app->head().timeMap->secondsAt(8));
    // Add a point at 2x, then drag it down to unity through normal lane input.
    const ui::Point point{x, area.bottom() - static_cast<float>(scale->toNorm(2)) * area.h};
    a.root->pointer({ui::PointerEvent::Type::Down, point, 1});
    a.root->pointer({ui::PointerEvent::Type::Up, point, 1});
    sync();
    REQUIRE(env().points.size() == 2);
    CHECK(env().points.back().value == doctest::Approx(2));
    const ui::Point unity{x, area.bottom() - area.h / 2};
    a.root->pointer({ui::PointerEvent::Type::Down, point, 1});
    a.root->pointer({ui::PointerEvent::Type::Move, unity, 1});
    a.root->pointer({ui::PointerEvent::Type::Up, unity, 1});
    sync();
    CHECK(env().points.back().value == doctest::Approx(1));
    a.snapshot("playrate-envelope.png");
    REQUIRE(a.root->click("transport.rate", 3));
    a.root->frame(false);
    a.snapshot("playrate-shell-menu.png");
    a.root->closePopup();
    menu(model::kMaster)->onActivate(3);
    sync();
    CHECK_FALSE(env().visible);
    CHECK_FALSE(view->trackLayout().indexOfEnv(id));
    menu(model::kMaster)->onActivate(3);
    sync();
    CHECK(env().visible);
    // Empty lanes track changes to the project scalar without changing Track.
    args = json::Value::object();
    args["env"] = id.str();
    args["points"] = json::Value::array();
    exec("env.points.set", std::move(args));
    sync();
    args = json::Value::object();
    args["rate"] = 2.0;
    exec("transport.playrate.set", std::move(args));
    sync();
    const auto partial = a.root->readBack();
    a.root->damageAll();
    a.root->frame(false);
    CHECK(partial.rgba == a.root->readBack().rgba);
    a.snapshot("playrate-envelope-empty.png");
}

TEST_CASE("the record key and button punch in and out while the song plays") {
    engine::DummyBackend backend(
        {.mode = engine::DummyBackend::Mode::Manual,
         .input = [](float* const*, std::uint32_t, std::uint32_t, std::int64_t) {}});
    App a;
    REQUIRE(a.ok);
    gui::TransportBar bar(*a.actions, *a.root);
    a.root->setContent(bar.build());
    a.exec("track.add", R"({"name": "Voice"})");
    a.exec("track.set", R"({"track": "tr_1", "armed": true, "record_input": [1]})");
    REQUIRE(a.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256, .inputs = 2},
                               {.anticipative = false}));
    auto* record = a.root->find("transport.record");
    REQUIRE(record);
    auto state = [&] {
        bar.sync();
        a.root->frame(false);
        return *a.app->transport().state();
    };
    state();
    REQUIRE(a.root->click("transport.play"));
    backend.run(100);
    const ui::Hint usual = record->hint;
    for (const std::size_t takes : {1u, 2u}) {
        CAPTURE(takes);
        REQUIRE(a.root->click("transport.record"));
        backend.run(100);
        CHECK(state().playing);
        CHECK(state().recording);
        CHECK(record->hint.name.find("play on") != std::string::npos);
        REQUIRE(a.actions->run("transport.record"));  // the key
        backend.run(20);
        CHECK(state().playing);
        CHECK_FALSE(state().recording);
        CHECK(record->hint == usual);
        CHECK(a.app->head().items.size() == takes);
    }
    a.root->setContent(std::make_unique<ui::Node>("detached"));
    a.app->stopEngine();
}

TEST_CASE("the record button shows that a recording waits for a new tempo's audio") {
    engine::DummyBackend backend(
        {.mode = engine::DummyBackend::Mode::Manual,
         .input = [](float* const*, std::uint32_t, std::uint32_t, std::int64_t) {}});
    App a;
    REQUIRE(a.ok);
    gui::TransportBar bar(*a.actions, *a.root);
    a.root->setContent(bar.build());
    a.exec("track.add", R"({"name": "Voice"})");
    a.exec("track.set", R"({"track": "tr_1", "armed": true, "record_input": [1]})");
    a.exec("track.add", R"({"name": "Loop"})");
    audio::AudioData tone;
    tone.sampleRate = 48000;
    tone.channels.assign(1, std::vector<float>(96000, .1f));
    const auto file = a.dir / "tone.wav";
    REQUIRE(audio::writeWav(file, tone));
    REQUIRE(a.exec("item.add",
                   R"({"track":"tr_2","position":0,"audio_file":")" + file.generic_string() + "\"}")
                .isObject());
    REQUIRE(a.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256, .inputs = 2},
                               {.anticipative = false}));
    const auto audioArrives = [&] {
        while (a.app->preparingAudio()) {
            a.app->tick();
            sleepFor(std::chrono::milliseconds(1));
        }
    };
    audioArrives();
    auto* record = a.root->find("transport.record");
    REQUIRE(record);
    auto state = [&] {
        bar.sync();
        a.root->frame(false);
        return *a.app->transport().state();
    };
    state();
    const ui::Hint usual = record->hint;
    double bpm = 60;
    const auto waits = [&] {
        REQUIRE(a.exec("tempo.set", R"({"audio": "stretch", "points": [{"beat": 0, "bpm": )" +
                                        std::to_string(bpm += 10) + "}]}")
                    .isObject());
        REQUIRE(a.root->click("transport.record"));
        CHECK(state().waitingForAudio);
        CHECK(record->valueText() == "wait");
        CHECK(record->hint.name.find("audio is ready") != std::string::npos);
    };
    waits();
    REQUIRE(a.root->click("transport.record"));  // given up
    CHECK_FALSE(state().recording);
    CHECK(record->valueText() == "rec");
    CHECK(record->hint == usual);
    audioArrives();
    CHECK_FALSE(state().recording);
    waits();
    audioArrives();
    CHECK(state().recording);
    CHECK_FALSE(state().waitingForAudio);
    CHECK(record->valueText() == "rec");
    a.root->setContent(std::make_unique<ui::Node>("detached"));
    a.app->stopEngine();
}
