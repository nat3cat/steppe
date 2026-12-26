// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A plug-in keeps the last value it was sent. Once nothing automates a parameter any more, it is
// back at its own value: what the project has for it, a render plays and a hand last set
// (session-plugins.md#state-it-changes-by-itself).
#include <doctest/doctest.h>
#include <supple/base/sleep.h>
#include <supple/test/result.h>

#include <chrono>

#include "../../../clap-host/tests/gain_control.h"
#include "plugins/bridge_patience.h"
#include "rack/rack_app.h"

using namespace app_test;

namespace {

struct Plugin {
    const char *name, *param, *own, *moved;
};
// A patch, an opaque CLAP state, and a VST3 whose controller doesn't follow automation.
constexpr Plugin kPlugins[] = {{"com.suppleaudio.test.gain", "gain", "-12", "-3"},
                               {"com.suppleaudio.test.fixed-gain", "0", "0.6", "0.9"},
                               {"Test VST3 Gain", "1", "0.3", "0.8"}};
constexpr model::Id kFx{model::Kind::Fx, 1};

// A rack whose Out is 1 while the song plays, and the plug-in on its track.
struct Rig : RackApp {
    const Plugin& plugin;
    std::unique_ptr<DummyBackend> backend;
    bool anticipative = false;

    explicit Rig(const Plugin& p) : plugin(p) {
        run("project.set", R"({"console9":false})");
        run("rack.add");
        run("module.add", R"({"rack":"rk_1","type":"transport"})");
        run("cable.add", R"({"from":"mo_2.playing","to":"mo_1.l"})");
        run("fx.add", R"({"track":"tr_1","plugin":")" + std::string(p.name) + R"("})");
        run("fx.param.set", values(p.own));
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
        REQUIRE(app->startEngine(*backend, {.sampleRate = 48000, .blockSize = 128},
                                 {.anticipative = ahead, .workers = 0, .smoothTransport = false}));
    }
    // Counted from the last edit's plan. Threads of their own prepare its media and render ahead
    // from it, and these cycles take no time that they could do it in.
    void cycles(int n) {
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
    double rendered() { return double(render(app->head(), 0.1).audio.channels[0].back()); }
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
                    rig.cycles(ahead ? 200 : 60);  // the renderer is that far ahead
                    CHECK(rig.heard() == own);
                    CHECK(rig.rendered() == own);
                    CHECK(rig.app->instances().automatedKeys(kFx).empty());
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
