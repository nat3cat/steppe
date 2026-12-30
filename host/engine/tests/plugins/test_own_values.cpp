// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A plug-in keeps the last value it was sent. Once nothing automates a parameter any more, it is
// back at its own value: what the project has for it, a render plays and a hand last set
// (session-plugins.md#state-it-changes-by-itself).
#include <doctest/doctest.h>
#include <supple/base/sleep.h>
#include <supple/test/result.h>

#include "../../../clap-host/tests/gain_control.h"
#include "playback/playing_rig.h"
#include "plugins/bridge_patience.h"
#include "plugins/fx_presets.h"
#include "project/saved_song.h"
#include "rack/rack_app.h"

#include <chrono>
#include <fstream>
#include <set>
#include <span>
#include <sstream>

using namespace app_test;

namespace {

struct Plugin {
    const char *name, *param, *own, *moved;
    const char *other = nullptr, *value = nullptr;  // another parameter, which is not heard
};
// A patch, an opaque CLAP state, a VST3 whose controller doesn't follow automation, and one whose
// processor doesn't follow its controller either.
constexpr Plugin kPlugins[] = {{"com.suppleaudio.test.gain", "gain", "-12", "-3"},
                               {"com.suppleaudio.test.fixed-gain", "0", "0.6", "0.9"},
                               {"Test VST3 Gain", "1", "0.3", "0.8"},
                               {"Test VST3 Separate Gain", "1", "0.3", "0.8"}};
// The same whose own value nobody set: it is the plug-in's.
constexpr Plugin kUnset[] = {{"com.suppleaudio.test.fixed-gain", "0", nullptr, "0.95", "1", "0"},
                             {"Test VST3 Bank", "1", nullptr, "0.95", "5", "0.25"}};
constexpr model::Id kFx{model::Kind::Fx, 1};

// A rack whose Out is 1 while the song plays, and the plug-in on its track.
struct Rig : RackApp {
    const Plugin& plugin;
    std::unique_ptr<DummyBackend> backend;
    bool anticipative = false;

    explicit Rig(const Plugin& p, const char* isolation = "in_process") : plugin(p) {
        host::setBridgeExecutable(BRIDGE_PATH);
        run("project.set", R"({"console9":false})");
        run("rack.add");
        run("module.add", R"({"rack":"rk_1","type":"transport"})");
        run("cable.add", R"({"from":"mo_2.playing","to":"mo_1.l"})");
        run("fx.add", R"({"track":"tr_1","plugin":")" + std::string(p.name) + R"("})");
        run("fx.set", R"({"fx":"fx_1","isolation":")" + std::string(isolation) + "\"}");
        if (p.own) run("fx.param.set", values(p.own));
    }
    ~Rig() { app->stopEngine(); }
    std::string values(const char* value) const {
        return R"({"fx":"fx_1","values":{")" + std::string(plugin.param) + "\":" + value + "}}";
    }
    void automate() {
        run("env.add", R"({"fx":"fx_1","param":")" + std::string(plugin.param) +
                           R"(","points":[{"beat":0,"value":)" + plugin.moved + "}]}");
    }
    void start(bool ahead = false) {
        anticipative = ahead;
        backend = std::make_unique<DummyBackend>(
            DummyBackend::Options{.mode = DummyBackend::Mode::Manual, .captureFrames = 192000});
        REQUIRE(
            app->startEngine(*backend, {.sampleRate = 48000, .blockSize = 128},
                             engine::test::patient(
                                 {.anticipative = ahead, .workers = 0, .smoothTransport = false})));
    }
    // Counted from the last edit's plan. Threads of their own prepare its media and render ahead
    // from it, and these cycles take no time that they could do it in.
    void cycles(int n) {
        // The first save gives the project another folder, and the next edit is loaded once a job
        // has looked for its audio there.
        while (app->preparingAudio()) {
            supple::sleepFor(std::chrono::milliseconds(1));
            app->tick();
        }
        REQUIRE(app->engine()->awaitPlan());
        for (int i = 0; i < n; ++i) {
            if (anticipative) REQUIRE(app->engine()->awaitRendered(128));
            backend->run(1);
            app->tick();
        }
    }
    // The level it plays at now. (The rack is silent while the song stands.)
    double heard() {
        if (!app->engine()->transport().playing) {
            REQUIRE(app->transport().play());
            cycles(40);
        }
        const auto last = static_cast<std::size_t>(backend->cycles()) * 128 - 1;
        return double(backend->capture().channels[0].at(last));
    }
    void stand() {
        REQUIRE(app->transport().stop());
        cycles(40);
    }
    // While the song stands, the renderer comes to a new plan at a pace of its own, and only then
    // is the value given back.
    void awaitReturned() {
        while (!app->instances().automatedKeys(kFx).empty()) {
            supple::sleepFor(std::chrono::milliseconds(1));
            cycles(1);
        }
    }
    double rendered() { return double(render(app->head(), 0.1).audio.channels[0].back()); }
    // Plays with an envelope at the other value and saves the project.
    fs::path saveMoved() {
        start();
        automate();
        cycles(4);
        CHECK(heard() > 0);
        const fs::path file = dir / "song.supple";
        REQUIRE(call("project.save", json::Value::object({{"path", file.string()}})));
        return file;
    }
};

}  // namespace

TEST_CASE("a parameter is back at its own value when its envelope goes" *
          doctest::description("rt")) {
    for (const Plugin& plugin : kPlugins)
        for (const bool ahead : {false, true})
            for (const bool playing : {false, true})
                for (const char* how : {"env.remove", "env.set", "history.undo"}) {
                    CAPTURE(std::string(plugin.name));
                    CAPTURE(ahead);
                    CAPTURE(playing);
                    CAPTURE(std::string(how));
                    Rig rig(plugin);
                    const double own = rig.rendered();
                    rig.start(ahead);
                    rig.automate();
                    rig.cycles(4);
                    const double moved = rig.heard();
                    CHECK(moved == rig.rendered());
                    CHECK(moved > 1.2 * own);
                    if (!playing) {
                        rig.stand();
                    }
                    const std::string args = std::string(how) == "env.remove" ? R"({"env":"en_1"})"
                                             : std::string(how) == "env.set"
                                                 ? R"({"env":"en_1","active":false})"
                                                 : "{}";
                    rig.run(how, args);
                    if (!playing) rig.awaitReturned();
                    rig.cycles(ahead ? 200 : 60);  // the renderer is that far ahead
                    CHECK(rig.heard() == own);
                    CHECK(rig.rendered() == own);
                    CHECK(rig.app->instances().automatedKeys(kFx).empty());
                }
}

TEST_CASE("the plan without an envelope sends the parameter's own value at its first frame" *
          doctest::description("rt")) {
    for (const auto& options : playing_rig::kExecutors) {
        CAPTURE(options.anticipative);
        CAPTURE(options.workers);
        playing_rig::Playing rig;
        rig.run("track.add");
        rig.add("tr_1", 0);
        rig.run("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.gain"})");
        rig.run("env.add", R"({"fx": "fx_1", "param": "gain",
            "points": [{"beat": 0, "value": -20}, {"beat": 1, "value": -20}]})");
        rig.play(options);
        const std::int64_t second = playing_rig::kSecond;
        rig.to(second);
        rig.run("env.remove", R"({"env": "en_1"})");
        rig.settle();
        // The song is rendered ahead from here at once, before the main thread is there again.
        rig.run("transport.seek", R"({"seconds": 0.25})");
        rig.to(second + 6000);
        const auto heard = rig.stop();
        double most = 0;
        for (std::int64_t i = 1500; i < 6000; ++i)  // behind the seek's fade
            most = std::max(most, std::fabs(double(heard[std::size_t(second + i)]) -
                                            playing_rig::wave(0.25 + double(i) / 48000)));
        CHECK(std::fabs(heard[std::size_t(second - 1)]) < 0.05f);
        CHECK(most < 1e-3);
    }
}

TEST_CASE("a parameter is back at its own value though its state was saved at another" *
          doctest::description("rt")) {
    for (const Plugin& plugin : kPlugins)
        for (const bool reopened : {false, true}) {
            CAPTURE(std::string(plugin.name));
            CAPTURE(reopened);
            Rig rig(plugin);
            const double own = rig.rendered();
            rig.start();
            rig.automate();
            rig.cycles(4);
            CHECK(rig.heard() > 1.2 * own);
            const auto file = (rig.dir / "song.supple").string();
            REQUIRE(rig.call("project.save", json::Value::object({{"path", file}})));
            if (reopened) {
                rig.stand();
                REQUIRE(rig.call("project.open", json::Value::object({{"path", file}})));
                rig.cycles(40);
                CHECK(rig.heard() > 1.2 * own);
            }
            rig.run("env.remove", R"({"env":"en_1"})");
            rig.cycles(60);
            CHECK(rig.heard() == own);
            CHECK(rig.rendered() == own);
        }
}

TEST_CASE("a parameter's own value is what a hand made it while an envelope moved it" *
          doctest::description("rt")) {
    Rig rig(kPlugins[1]);
    rig.start();
    rig.automate();
    rig.cycles(4);
    CHECK(rig.heard() > 0);
    const auto* plugin = rig.app->instanceOf(kFx)->raw();
    const auto* control = supple::test::gainControlOf(plugin);
    REQUIRE(control);
    control->edit(plugin, -30, 0);
    rig.cycles(60);
    const double hand = rig.app->head().fx.find(kFx)->params.at(0);
    CHECK(hand == doctest::Approx(30.0 / 72));
    rig.run("env.remove", R"({"env":"en_1"})");
    rig.cycles(60);
    CHECK(rig.heard() == doctest::Approx(std::pow(10.0, -30.0 / 20)));
    CHECK(rig.heard() == rig.rendered());
    CHECK(rig.app->head().fx.find(kFx)->params.at(0) == hand);
}

TEST_CASE("a plug-in that comes back with an undo still knows its own value" *
          doctest::description("rt")) {
    for (const Plugin& plugin : kPlugins) {
        CAPTURE(std::string(plugin.name));
        Rig rig(plugin);
        const double own = rig.rendered();
        rig.start();
        rig.automate();
        rig.cycles(4);
        const double moved = rig.heard();
        rig.run("fx.remove", R"({"fx":"fx_1"})");
        rig.cycles(20);
        rig.run("history.undo");
        rig.cycles(40);
        CHECK(rig.heard() == moved);
        rig.run("env.remove", R"({"env":"en_1"})");
        rig.cycles(60);
        CHECK(rig.heard() == own);
        CHECK(rig.rendered() == own);
    }
}

TEST_CASE("a copy of an automated plug-in has its own values, not those of the moment" *
          doctest::description("rt")) {
    for (const Plugin& plugin : kPlugins) {
        CAPTURE(std::string(plugin.name));
        Rig rig(plugin);
        const double own = rig.rendered();
        rig.start();
        rig.automate();
        rig.cycles(4);
        CHECK(rig.heard() > 1.2 * own);
        rig.run("fx.copy", R"({"fx":"fx_1","track":"tr_1"})");
        rig.run("fx.remove", R"({"fx":"fx_1"})");
        std::vector<std::string> left;
        for (const auto& e : rig.app->head().envelopes) left.push_back(e.id.str());
        for (const auto& id : left) rig.run("env.remove", R"({"env":")" + id + "\"}");
        rig.cycles(80);
        CHECK(rig.heard() == own);
        CHECK(rig.rendered() == own);
    }
}

TEST_CASE("an envelope for a parameter whose last one just went starts at its own value") {
    Rig rig(kPlugins[1]);
    rig.start();
    rig.automate();
    rig.cycles(4);
    CHECK(rig.heard() > 0);
    rig.run("env.remove", R"({"env":"en_1"})");  // and no service comes between
    rig.run("modulate", R"({"target":{"fx":"fx_1","param":"0"},"source":"lfo","depth":0.1})");
    REQUIRE(rig.app->head().envelopes.size() == 1);
    CHECK(rig.app->head().envelopes.begin()->value->points.begin()->value == 0.6);
}

TEST_CASE("the envelope that carries modulation starts at a VST3 parameter's plain value") {
    RackApp rig;
    rig.run("rack.add");
    rig.run("module.add", R"({"rack":"rk_1","plugin":"Test VST3 Stepped Echo"})");
    rig.run("module.add", R"({"rack":"rk_1","type":"lfo"})");
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    for (const bool running : {false, true}) {
        CAPTURE(running);
        if (running)
            REQUIRE(rig.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 128},
                                         {.anticipative = false, .workers = 0}));
        rig.run("cable.add", R"({"from":"mo_3.out","to":"fx_1.4","amount":0.1})");
        REQUIRE(rig.app->head().envelopes.size() == 1);
        CHECK(rig.app->head().envelopes.begin()->value->points.begin()->value ==
              doctest::Approx(6.0));
        rig.run("history.undo");
    }
    rig.app->stopEngine();
}

TEST_CASE("setting another parameter leaves an automated one its own value" *
          doctest::description("rt")) {
    for (const Plugin& plugin : kUnset)
        for (const char* isolation : {"in_process", "shared_bridge"})
            for (const bool playing : {false, true}) {
                CAPTURE(std::string(plugin.name));
                CAPTURE(std::string(isolation));
                CAPTURE(playing);
                Rig rig(plugin, isolation);
                const double own = rig.rendered();
                rig.start();
                rig.automate();
                rig.cycles(4);
                CHECK(rig.heard() > 1.05 * own);
                if (!playing) rig.stand();
                rig.run("fx.param.set", R"({"fx":"fx_1","values":{")" + std::string(plugin.other) +
                                            "\":" + plugin.value + "}}");
                rig.cycles(60);
                CHECK(rig.heard() > 1.05 * own);
                rig.run("env.remove", R"({"env":"en_1"})");
                rig.cycles(60);
                CHECK(rig.heard() == own);
                CHECK(rig.rendered() == own);
            }
}

TEST_CASE("a project saved while an envelope moved a parameter still has its own value") {
    for (const auto& plugins : {std::span<const Plugin>(kPlugins), std::span<const Plugin>(kUnset)})
        for (const Plugin& plugin : plugins)
            for (const char* isolation : {"in_process", "shared_bridge"}) {
                CAPTURE(std::string(plugin.name));
                CAPTURE(std::string(isolation));
                Rig rig(plugin, isolation);
                const double own = rig.rendered();
                const auto file = rig.saveMoved();
                // Where no plug-in ran while the envelope was there.
                RackApp later;
                const auto open = json::Value::object({{"path", file.string()}});
                REQUIRE(later.call("project.open", open));
                const auto rendered = [&] {
                    return double(later.render(later.app->head(), 0.1).audio.channels[0].back());
                };
                CHECK(rendered() > 1.05 * own);
                later.run("env.remove", R"({"env":"en_1"})");
                CHECK(rendered() == own);
                // Another edit of the plug-in, and a second save and opening, keep it.
                if (plugin.other)
                    later.run("fx.param.set", R"({"fx":"fx_1","values":{")" +
                                                  std::string(plugin.other) + "\":" + plugin.value +
                                                  "}}");
                CHECK(rendered() == own);
                later.run("project.save");
                REQUIRE(later.call("project.open", open));
                CHECK(rendered() == own);
            }
}

TEST_CASE("a save while the song moves a plug-in is no edit, and what was undone can be redone" *
          doctest::description("rt")) {
    for (const Plugin* plugin : {&kPlugins[1], &kPlugins[2]}) {
        CAPTURE(std::string(plugin->name));
        Rig rig(*plugin);
        EngineApp& app = *rig.app;
        const double own = rig.rendered();
        rig.start();
        rig.automate();
        const auto name = [&] {
            return app.head().tracks.find(model::Id{model::Kind::Track, 1})->name;
        };
        for (const char* to : {"One", "Two", "Three"})
            rig.run("track.set", R"({"track":"tr_1","name":")" + std::string(to) + "\"}");
        for (int i = 0; i < 3; ++i) rig.run("history.undo");
        rig.cycles(4);
        CHECK(rig.heard() > 1.05 * own);
        const auto version = app.head().version;
        const auto project = app.head().fx.find(kFx)->state;
        // In place, under another name, as a template and by itself.
        rig.run("project.save", R"({"path":"song.supple"})");
        rig.run("project.save");
        rig.run("project.save", R"({"path":"other/song.supple"})");
        rig.run("project.template.save", R"({"name":"T"})");
        rig.cycles(4);
        CHECK(app.head().version == version);
        CHECK(app.head().fx.find(kFx)->state == project);
        for (const char* to : {"One", "Two", "Three"}) {
            REQUIRE(rig.call("history.redo"));
            CHECK(name() == to);
            app.setFixedClock(app.serviceClockMs() + 60'000);
            engine_fixture::tickAndAutosave(app);
        }
        rig.cycles(4);
        CHECK(rig.heard() > 1.05 * own);
        // The files have what it held then, and its own values beside that.
        REQUIRE(fs::exists(app.autosaveDir() / "autosave-3.json"));
        for (const fs::path& file :
             {rig.dir / "song.supple", app.projectPath(), app.autosaveDir() / "autosave-3.json"}) {
            CAPTURE(file.string());
            RackApp later;
            REQUIRE(later.app->open(file));
            const auto& fx = *later.app->head().fx.find(kFx);
            CHECK(fx.state != project);
            CHECK(fx.displaced.size() == 1);
            later.run("env.remove", R"({"env":"en_1"})");
            CHECK(double(later.render(later.app->head(), 0.1).audio.channels[0].back()) == own);
        }
    }
}

TEST_CASE("a bypassed plug-in is given its own values before anything copies them" *
          doctest::description("rt")) {
    for (const auto& plugins : {std::span<const Plugin>(kPlugins), std::span<const Plugin>(kUnset)})
        for (const Plugin& plugin : plugins)
            for (const char* isolation : {"in_process", "shared_bridge"}) {
                CAPTURE(std::string(plugin.name));
                CAPTURE(std::string(isolation));
                Rig rig(plugin, isolation);
                const double own = rig.rendered();
                const auto open = json::Value::object({{"path", rig.saveMoved().string()}});
                // The envelope goes and the bypass is switched where nothing plays.
                RackApp later;
                REQUIRE(later.call("project.open", open));
                later.run("env.remove", R"({"env":"en_1"})");
                later.run("fx.set", R"({"fx":"fx_1","bypass":true})");
                later.run("project.save");
                rig.stand();
                REQUIRE(rig.call("project.open", open));
                rig.cycles(40);
                rig.run("fx.preset.save", R"({"fx":"fx_1","name":"P"})");
                const auto copy =
                    rig.run("fx.copy", R"({"fx":"fx_1","track":"tr_1"})").find("fx")->asString();
                rig.run("fx.set", R"({"fx":")" + copy + R"(","bypass":false})");
                rig.cycles(60);
                CHECK(rig.heard() == own);
                CHECK(rig.rendered() == own);
                rig.run("fx.set", R"({"fx":"fx_1","bypass":false})");
                rig.run("fx.remove", R"({"fx":")" + copy + "\"}");
                rig.cycles(60);
                CHECK(rig.heard() == own);
                rig.run("fx.preset.load", R"({"fx":"fx_1","name":"P"})");
                rig.cycles(60);
                CHECK(rig.heard() == own);
                CHECK(rig.rendered() == own);
            }
}

TEST_CASE("a preset says when it has a plug-in's values of the moment instead of its own") {
    Rig rig(kPlugins[1], "inherit");
    rig.run("plugin.override", R"({"plugin":"com.suppleaudio.test.fixed-gain","mode":"bridge"})");
    const double own = rig.rendered();
    rig.start();
    rig.automate();
    rig.cycles(4);
    CHECK(rig.heard() > 1.2 * own);
    const auto warnings = [&](const char* name) {
        std::vector<std::string> codes;
        const auto saved =
            rig.run("fx.preset.save", R"({"fx":"fx_1","name":")" + std::string(name) + "\"}");
        if (const auto* all = saved.find("warnings"))
            for (const auto& w : all->asArray()) codes.push_back(w.find("code")->asString());
        return codes;
    };
    CHECK(warnings("Own").empty());
    // Its values are settled in a second one of it, which can't be made now.
    host::setBridgeExecutable(rig.dir / "no-bridge");
    CHECK(warnings("Moment") == std::vector<std::string>{"fx.state"});
    host::setBridgeExecutable(BRIDGE_PATH);
}

TEST_CASE("an older branch's plug-in state is merged with the plug-in's own value" *
          doctest::description("rt")) {
    Rig rig(kPlugins[1]);
    const double own = rig.rendered();
    rig.run("branch.create", R"({"name":"idea","switch":true})");
    const auto path = json::Value::object({{"path", rig.saveMoved().string()}});
    // An older build made a step of what a save read while the envelope moved the plug-in.
    model::FxInstance moved = *rig.app->head().fx.find(kFx);
    auto state = requireValue(rig.app->instances().currentState(kFx, moved));
    REQUIRE(state);
    const auto step = requireValue(rig.app->beginTransaction(kTest, "Plug-in state"));
    rig.app->history().record("fx.state.capture", detail::stateCaptureArgs(kFx, moved));
    rig.app->txn().putBlob(*moved.state, std::move(state));
    rig.app->txn().put<model::FxInstance>(kFx, moved);
    REQUIRE(rig.app->commitTransaction(step));
    rig.run("branch.switch", R"({"name":"main"})");
    rig.run("track.set", R"({"track":"tr_1","name":"Main went on"})");
    REQUIRE(rig.call("project.save", path));
    const auto file = path.find("path")->asString();
    // An older build's: it did not say what the envelope had moved.
    std::stringstream text;
    text << std::ifstream(file).rdbuf();
    auto song = requireValue(json::parse(text.str()));
    song["schema"] = "supple.project/2.32";
    saved_song::forEachObject(song, [](json::Value& v) { v.asObject().erase("displaced"); });
    saved_song::signMain(song);
    std::ofstream(file) << json::writeCompact(song);
    RackApp later;
    REQUIRE(later.call("project.open", path));
    later.run("branch.merge", R"({"from":"idea"})");
    const auto level = [&] {
        return double(later.render(later.app->head(), 0.1).audio.channels[0].back());
    };
    CHECK(level() > 1.2 * own);
    CHECK(later.app->head().fx.find(kFx)->displaced == std::set<std::uint32_t>{0});
    later.run("env.remove", R"({"env":"en_1"})");
    CHECK(level() == own);
}

TEST_CASE("undo and redo across the end of an envelope only walk through history" *
          doctest::description("rt")) {
    for (const auto& plugins : {std::span<const Plugin>(kPlugins), std::span<const Plugin>(kUnset)})
        for (const Plugin& plugin : plugins)
            for (const char* isolation : {"in_process", "shared_bridge"}) {
                CAPTURE(std::string(plugin.name));
                CAPTURE(std::string(isolation));
                Rig rig(plugin, isolation);
                const double own = rig.rendered();
                rig.saveMoved();
                const auto envelopes = [&] { return rig.app->head().envelopes.size(); };
                const auto level = [&] {
                    return rig.app->head().tracks.find(model::Id{model::Kind::Track, 1})->volumeDb;
                };
                const auto label = [&] {
                    return rig.app->versions().history(1).front()->txn.label;
                };
                rig.run("env.remove", R"({"env":"en_1"})");
                rig.cycles(60);
                // Nobody edited the plug-in.
                CHECK(label() != "Plug-in state");
                rig.run("track.set", R"({"track":"tr_1","volume_db":-6})");
                rig.cycles(20);
                while (envelopes() == 0) {
                    rig.run("history.undo");
                    rig.cycles(60);
                }
                CHECK(rig.heard() > 1.05 * own);
                while (envelopes() != 0) {
                    rig.run("history.redo");
                    rig.cycles(60);
                }
                CHECK(rig.heard() == own);
                while (level() != -6) {
                    REQUIRE(rig.call("history.redo"));
                    rig.cycles(60);
                }
            }
}

TEST_CASE("chains, templates and presets have a plug-in's own values, not those of the moment" *
          doctest::description("rt")) {
    for (const auto& plugins : {std::span<const Plugin>(kPlugins), std::span<const Plugin>(kUnset)})
        for (const Plugin& plugin : plugins)
            for (const char* isolation : {"in_process", "shared_bridge"})
                for (const bool saved : {false, true}) {
                    CAPTURE(std::string(plugin.name));
                    CAPTURE(std::string(isolation));
                    CAPTURE(saved);
                    Rig rig(plugin, isolation);
                    const double own = rig.rendered();
                    if (saved) {
                        rig.saveMoved();
                    } else {
                        rig.start();
                        rig.automate();
                        rig.cycles(4);
                    }
                    CHECK(rig.heard() > 1.05 * own);
                    rig.run("fx.chain.save", R"({"track":"tr_1","name":"C"})");
                    rig.run("track.template.save", R"({"track":"tr_1","name":"T"})");
                    rig.run("fx.preset.save", R"({"fx":"fx_1","name":"P"})");
                    rig.app->stopEngine();
                    rig.run("env.remove", R"({"env":"en_1"})");
                    const auto loaded =
                        rig.run("fx.chain.load", R"({"track":"tr_1","name":"C","mode":"replace"})");
                    CHECK(rig.rendered() == own);
                    rig.run("fx.preset.load", R"({"fx":")" +
                                                  loaded.find("effects")->at(0).asString() +
                                                  R"(","name":"P"})");
                    CHECK(rig.rendered() == own);
                    // The template's effect alone, where the rack plays.
                    const auto made = rig.run("track.template.load", R"({"name":"T"})");
                    rig.run("fx.remove",
                            R"({"fx":")" + loaded.find("effects")->at(0).asString() + "\"}");
                    rig.run("fx.copy", R"({"fx":")" + made.find("effects")->at(0).asString() +
                                           R"(","track":"tr_1"})");
                    CHECK(rig.rendered() == own);
                }
}

TEST_CASE("a rack preset has its plug-ins' own values, not those a cable gave them" *
          doctest::description("rt")) {
    for (const Plugin& plugin : {kUnset[0], kUnset[1]}) {
        CAPTURE(std::string(plugin.name));
        RackApp rig;
        rig.run("project.set", R"({"console9":false})");
        rig.run("rack.add");
        rig.run("module.add", R"({"rack":"rk_1","type":"transport"})");
        rig.run("module.add", R"({"rack":"rk_1","plugin":")" + std::string(plugin.name) + "\"}");
        rig.run("cable.add", R"({"from":"mo_2.playing","to":"mo_3.in_l"})");
        rig.run("cable.add", R"({"from":"mo_3.out_l","to":"mo_1.l"})");
        const auto rendered = [&] {
            return double(rig.render(rig.app->head(), 0.1).audio.channels[0].back());
        };
        const double own = rendered();
        rig.run("cable.add", R"({"from":"mo_2.playing","to":"fx_1.)" + std::string(plugin.param) +
                                 R"(","amount":0.1})");
        DummyBackend backend({.mode = DummyBackend::Mode::Manual});
        REQUIRE(rig.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 128},
                                     {.anticipative = false, .workers = 0}));
        REQUIRE(rig.app->transport().play());
        for (int i = 0; i < 40; ++i) {
            backend.run(1);
            rig.app->tick();
        }
        CHECK(rendered() > 1.05 * own);
        rig.run("rack.preset.save", R"({"rack":"rk_1","name":"R"})");
        rig.app->stopEngine();
        rig.run("rack.remove", R"({"rack":"rk_1"})");
        const auto rack = rig.run("rack.add", R"({"track":"tr_1"})").find("rack")->asString();
        rig.run("rack.preset.load", R"({"rack":")" + rack + R"(","name":"R"})");
        CHECK(rendered() > 1.05 * own);
        std::vector<json::Value> into;
        for (const auto& e : rig.app->head().cables)
            if (e.value->to.object.kind == model::Kind::Fx && e.value->amount)
                into.push_back(json::Value::object(
                    {{"from", e.value->from.object.str() + "." + e.value->from.key},
                     {"to", e.value->to.object.str() + "." + e.value->to.key}}));
        REQUIRE(into.size() == 1);
        REQUIRE(rig.call("cable.remove", into.front()));
        while (!rig.app->head().envelopes.empty())
            rig.run("env.remove",
                    R"({"env":")" + rig.app->head().envelopes.begin()->id.str() + "\"}");
        CHECK(rendered() == own);
    }
}
