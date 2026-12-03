// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A plug-in's own edits against what the host sends it: echoes of moving lanes,
// stepped and VST3 parameters, editor edits while bypassed, during modulation
// or dropped by a plan swap, each recorded once. Its own entry so test_app
// fits a native CI runner (round 227); the shared helpers are app_test_support.h.
#include <doctest/doctest.h>
#include "../../../tests/file_platform.h"
#if !defined(_WIN32)
#include <poll.h>
#include <unistd.h>
#else
#include <fcntl.h>
#include <io.h>
#include <share.h>
#include <sys/stat.h>
#endif

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <regex>
#include <set>
#include <thread>
#include <tuple>

#include <supple/audio/audio_file.h>
#include <supple/base/files.h>
#include <supple/base/sha256.h>
#include <supple/base/sleep.h>
#include <supple/diagctx/inventory.h>
#include <supple/engine/app.h>
#if defined(SUPPLE_TEST_JACK)
#include <supple/engine/jack.h>
#endif
#include <supple/host/clap_host.h>
#include <supple/model/project_file.h>
#include <supple/model/schemas.h>
#include <supple/params/params.h>

#include <supple/analysis/analysis.h>
#include <atomic>
#if defined(SUPPLE_TEST_JACK)
#include "fake_jack.h"
#endif
#include "app_test_support.h"
#include "audition_loader.h"
#include "bridge_patience.h"
#include "command_validation.h"
#include "history_sequence.h"
#include "recording.h"
#include "render_commands.h"
#include "source_preparation.h"

using namespace supple;
using namespace supple::engine;
namespace fs = std::filesystem;
using namespace app_test;

namespace {
// An app with a track, a plug-in modulated through its envelope by a fast LFO
// (ADR-0096 M4), the plug-in echoing each value it is sent (the gui-lead's
// second walk, defect 1). `clap`: the edge fixture in its echo mode (36), its
// parameter 7 (automatable, not modulatable); else Test VST3 Gain's Gain.
struct EchoRig {
    Root root;
    std::unique_ptr<EngineApp> app;
    std::unique_ptr<cmd::Registry> registry;
    std::unique_ptr<cmd::Dispatcher> bus;
    model::Id fx{model::Kind::Fx, 1}, env;
    std::string modulation;
    json::Value call(const char* command, const json::Value& args) {
        auto result = bus->execute({command, args, kTest});
        REQUIRE_MESSAGE(result, (result ? "" : result.error().toString()));
        return *result;
    }
    // clap: the edge fixture in `echoMode` (36 echoes at once, 37 a block
    // late), its `params` each on an envelope modulated by one LFO; else the
    // VST3 `vst3` with its `vst3Param` modulated.
    EchoRig(bool clap, const char* mode, const char* isolation, std::uint8_t echoMode = 36,
            std::vector<const char*> params = {"7"}, const char* vst3 = "Test VST3 Gain",
            const char* vst3Param = "Gain") {
        host::setBridgeExecutable(BRIDGE_PATH);
        AppOptions options;
        options.workdir = root.path;
        options.pluginPath = {kFixture, FIXTURE_VST3_PATH};
        auto made = EngineApp::create(options, model::Project::linear());
        REQUIRE(made);
        app = std::move(*made);
        registry = std::make_unique<cmd::Registry>();
        registerEngineCommands(*registry);
        bus = std::make_unique<cmd::Dispatcher>(*registry, *app);
        call("track.add", j("{}"));
        if (clap) {
            call("fx.add", j(R"({"track":"tr_1","plugin":"com.suppleaudio.test.edge"})"));
            auto echo = app->beginTransaction(kTest, "Echo mode");
            REQUIRE(echo);
            std::vector<std::uint8_t> state{echoMode, 0, 0, 0};
            const auto hash = "sha256:" + sha256Hex(state);
            app->txn().putBlob(hash, std::make_shared<const model::Blob>(model::Blob{state}));
            app->txn().modify<model::FxInstance>(fx, [&](auto& f) { f.state = hash; });
            REQUIRE(app->commitTransaction(*echo));
            call("env.add", j(R"({"fx":"fx_1","param":"7","points":[{"beat":0,"value":500}]})"));
            // The others as 7's (the commands read the fixture in its default
            // state, where only 7 exists).
            if (params.size() > 1) {
                const model::Envelope seven = *app->head().envelopes.begin()->value;
                auto more = app->beginTransaction(kTest, "More envelopes");
                REQUIRE(more);
                for (std::size_t k = 1; k < params.size(); ++k) {
                    model::Envelope copy = seven;
                    copy.target.param = params[k];
                    app->txn().create(copy);
                }
                REQUIRE(app->commitTransaction(*more));
            }
            // The LFO (built on the pan: the commands read the fixture in its
            // default state, where 7 is read-only), and a route from it into 7.
            const json::Value made2 =
                call("modulate", j(R"({"target":{"track":"tr_1","param":"pan"},"source":"lfo"})"));
            const model::Modulation& pan = *app->head().modulations.find(
                *model::Id::parse(made2.find("modulation")->asString()));
            auto routing = app->beginTransaction(kTest, "Route into the envelope");
            REQUIRE(routing);
            for (const char* param : params) {
                model::Modulation into;
                into.source = pan.source;
                into.target = {fx, param};
                into.depth = 1e-7;
                const auto id = app->txn().create(into).str();
                if (modulation.empty()) modulation = id;
            }
            REQUIRE(app->commitTransaction(*routing));
            json::Value fast = json::Value::object();
            fast["module"] = made2.find("module")->asString();
            fast["params"] = j(R"({"rate": 5})");
            call("module.set", fast);
        } else {
            json::Value add = j(R"({"track":"tr_1"})");
            add["plugin"] = vst3;
            call("fx.add", add);
            json::Value target = j(R"({"target":{"fx":"fx_1"},"source":"lfo"})");
            target["target"]["param"] = vst3Param;
            const json::Value made2 = call("modulate", target);
            modulation = made2.find("modulation")->asString();
            json::Value fast = json::Value::object();
            fast["module"] = made2.find("module")->asString();
            fast["params"] = j(R"({"rate": 5})");
            call("module.set", fast);
        }
        for (const auto& e : app->head().envelopes)
            if (e.value->target.object == fx) {
                env = e.id;
                json::Value set = json::Value::object();
                set["env"] = env.str();
                set["mode"] = mode;
                call("env.set", set);
            }
        REQUIRE(env.n != 0);
        if (isolation) {
            json::Value iso = json::Value::object();
            iso["fx"] = "fx_1";
            iso["isolation"] = isolation;
            call("fx.set", iso);
        }
    }
};
}  // namespace

TEST_CASE("the values the host sends a plug-in are not its edits, though it echoes them") {
    // The gui-lead's second walk, defect 1: a VST3 parameter modulated through
    // its envelope (ADR-0096 M4) flooded the history with "Plug-in parameter
    // edit" entries, playing or stopped, and a writing mode wrote points. Both
    // fixtures echo each value they are sent; over seconds of modulated
    // running, stopped and playing: no version, no point, the history as it
    // was. In both executors, and bridged (the bridge carries the outputs).
    struct Run {
        bool anticipative;
        const char* isolation;
    };
    for (const bool clap : {false, true})
        for (const char* mode : {"read", "touch", "latch"})
            for (const Run run :
                 {Run{false, nullptr}, Run{true, nullptr}, Run{false, "shared_bridge"}}) {
                CAPTURE(clap);
                CAPTURE(std::string(mode));
                CAPTURE(run.anticipative);
                CAPTURE(run.isolation != nullptr);
                EchoRig rig(clap, mode, run.isolation);
                EngineApp& app = *rig.app;
                DummyBackend backend({.mode = DummyBackend::Mode::Manual});
                REQUIRE(app.startEngine(backend, {.sampleRate = 48000, .blockSize = 512},
                                        {.anticipative = run.anticipative}));
                const auto seconds = [&](double s) {
                    for (int i = 0; i < int(s * 48000 / 512); ++i) {
                        if (run.anticipative) (void)app.engine()->awaitRendered(4096);
                        backend.run(1);
                        app.tick();
                    }
                };
                seconds(0.5);
                const auto version = app.head().version;
                // The newest history entry (a flood adds "Plug-in parameter edit"s).
                const auto newest = [&] { return app.versions().history(1).front()->id; };
                const auto history = newest();
                const auto points = app.head().envelopes.find(rig.env)->points.size();
                REQUIRE(app.modulationOffsets().count(*model::Id::parse(rig.modulation)));
                seconds(2);  // stopped: the LFO runs on
                CHECK(app.head().version == version);
                REQUIRE(app.transport("play"));
                seconds(2);
                CHECK(app.head().version == version);
                CHECK(newest() == history);
                CHECK(app.head().envelopes.find(rig.env)->points.size() == points);
                REQUIRE(app.transport("stop"));
                app.stopEngine();
            }
}

TEST_CASE("a plug-in's own edit during modulation is still recorded, once") {
    // The echo filter drops only values the host sent: the edge fixture's
    // editor (its gesture, 5 then 10, in its echo mode) is the plug-in's own
    // edit, recorded as one step with the hand's last value, while the LFO
    // keeps sending and the fixture keeps echoing.
    for (const char* mode : {"read", "touch"}) {
        CAPTURE(std::string(mode));
        EchoRig rig(true, mode, nullptr);
        EngineApp& app = *rig.app;
        DummyBackend backend({.mode = DummyBackend::Mode::Manual});
        REQUIRE(app.startEngine(backend, {.sampleRate = 48000, .blockSize = 512},
                                {.anticipative = false}));
        const auto cycles = [&](int n) {
            for (int i = 0; i < n; ++i) {
                backend.run(1);
                app.tick();
            }
        };
        REQUIRE(app.transport("play"));
        cycles(50);
        const auto version = app.head().version;
        auto* instance = app.instanceOf(rig.fx);
        REQUIRE(instance);
        REQUIRE(instance->openEditor({nativeWindowKind(), 0x123456789abULL}, 1));
        cycles(50);
        instance->closeEditor();
        cycles(50);
        CHECK(app.head().version == version + 1);
        CHECK(app.versions().history(1).front()->txn.label == "Plug-in parameter edit");
        REQUIRE(app.transport("stop"));
        app.stopEngine();
    }
}

TEST_CASE("echoes of several moving lanes, at once or a block late, are not edits") {
    // Review round 81, E1: three LFO-modulated parameters send about 96
    // values in an anticipative block of 1024 (and two in-callback at 2048
    // send 128); an echo filter that kept the values it sent lost the first
    // of them before process, and their echoes were edits again. The filter
    // goes by the parameter its lane sent this block or the one before, so
    // neither the count nor an echo one block late (mode 37) makes one.
    struct Run {
        std::uint8_t echoMode;
        bool anticipative;
        std::uint32_t block;
    };
    for (const Run run :
         {Run{36, true, 512}, Run{36, false, 2048}, Run{37, true, 512}, Run{37, false, 2048}}) {
        CAPTURE(int(run.echoMode));
        CAPTURE(run.anticipative);
        EchoRig rig(true, "touch", nullptr, run.echoMode, {"7", "20", "21"});
        EngineApp& app = *rig.app;
        DummyBackend backend({.mode = DummyBackend::Mode::Manual});
        REQUIRE(app.startEngine(backend, {.sampleRate = 48000, .blockSize = run.block},
                                {.anticipative = run.anticipative}));
        const auto seconds = [&](double s) {
            for (int i = 0; i < int(s * 48000 / run.block); ++i) {
                if (run.anticipative) (void)app.engine()->awaitRendered(4096);
                backend.run(1);
                app.tick();
            }
        };
        seconds(0.5);
        const auto version = app.head().version;
        const auto newest = [&] { return app.versions().history(1).front()->id; };
        const auto history = newest();
        seconds(1);
        CHECK(app.head().version == version);
        REQUIRE(app.transport("play"));
        seconds(1.5);
        CHECK(app.head().version == version);
        CHECK(newest() == history);
        REQUIRE(app.transport("stop"));
        app.stopEngine();
    }
}

TEST_CASE("a stepped VST3 parameter on a ramp reports its steps, and they are not edits") {
    // Review round 81, E2: a stepped plug-in reports the step it plays, not
    // the value the host sent; matched by value, every such echo was an
    // edit. Its lane sent the parameter, so the echo is the host's. In both
    // executors.
    for (const bool anticipative : {false, true}) {
        CAPTURE(anticipative);
        Root root;
        AppOptions options;
        options.workdir = root.path;
        options.pluginPath = {FIXTURE_VST3_PATH};
        auto made = EngineApp::create(options, model::Project::linear());
        REQUIRE(made);
        EngineApp& app = **made;
        cmd::Registry registry;
        registerEngineCommands(registry);
        cmd::Dispatcher bus(registry, app);
        const auto call = [&](const char* command, const char* args) {
            auto result = bus.execute({command, j(args), kTest});
            REQUIRE_MESSAGE(result, (result ? "" : result.error().toString()));
        };
        call("track.add", "{}");
        call("fx.add", R"({"track":"tr_1","plugin":"Test VST3 Stepped Echo"})");
        call(
            "env.add",
            R"({"fx":"fx_1","param":"Steps","points":[{"beat":0,"value":0},{"beat":4,"value":1}]})");
        DummyBackend backend({.mode = DummyBackend::Mode::Manual});
        REQUIRE(app.startEngine(backend, {.sampleRate = 48000, .blockSize = 512},
                                {.anticipative = anticipative}));
        const auto seconds = [&](double s) {
            for (int i = 0; i < int(s * 48000 / 512); ++i) {
                if (anticipative) (void)app.engine()->awaitRendered(4096);
                backend.run(1);
                app.tick();
            }
        };
        seconds(0.2);
        const auto version = app.head().version;
        REQUIRE(app.transport("play"));
        seconds(2.5);  // the ramp crosses every step
        CHECK(app.head().version == version);
        REQUIRE(app.transport("stop"));
        app.stopEngine();
    }
}

TEST_CASE("a VST3 editor's edit of a parameter no lane is sending is one step, its points once") {
    // Review round 81b, E5: with no lane sending the parameter, the
    // processor's report of the editor's edit was kept as a second,
    // gestureless edit: playing in touch or latch, one edit made two steps
    // and two points, and a drag wrote each point twice. A one-shot edit
    // (performEdit alone) and a drag of two moves (beginEdit, performEdit
    // twice, endEdit) and one whose editor closes mid-drag (no endEdit:
    // review round 81c E6), in both executors and bridged. The plug-in's
    // state is never captured as a step of its own while it processes (its
    // plan swap dropped the drag's gesture).
    enum class Hand { OneShot, Drag, Closed };
    struct Run {
        bool anticipative;
        const char* isolation;
    };
    for (const char* mode : {"touch", "latch"})
        for (const auto [anticipative, isolation] :
             {Run{false, nullptr}, Run{true, nullptr}, Run{false, "shared_bridge"}})
            for (const Hand hand : {Hand::OneShot, Hand::Drag, Hand::Closed}) {
                // A bridged editor is a native window in the bridge: in-process only.
                if (hand == Hand::Closed && isolation) continue;
                CAPTURE(std::string(mode));
                CAPTURE(anticipative);
                CAPTURE(isolation != nullptr);
                CAPTURE(int(hand));
                const bool drag = hand != Hand::OneShot;
                host::setBridgeExecutable(BRIDGE_PATH);
                Root root;
                AppOptions options;
                options.workdir = root.path;
                options.pluginPath = {FIXTURE_VST3_PATH};
                auto made = EngineApp::create(options, model::Project::linear());
                REQUIRE(made);
                EngineApp& app = **made;
                cmd::Registry registry;
                registerEngineCommands(registry);
                cmd::Dispatcher bus(registry, app);
                const auto call = [&](const char* command, json::Value args) {
                    auto result = bus.execute({command, std::move(args), kTest});
                    REQUIRE_MESSAGE(result, (result ? "" : result.error().toString()));
                    return *result;
                };
                call("track.add", j("{}"));
                call("fx.add", j(R"({"track":"tr_1","plugin":"Test VST3 Stepped Echo"})"));
                const json::Value added =
                    call("env.add",
                         j(R"({"fx":"fx_1","param":"Level","points":[{"beat":0,"value":0.5}]})"));
                const auto env = *model::Id::parse(added.find("env")->asString());
                json::Value set = json::Value::object();
                set["env"] = env.str();
                set["mode"] = mode;
                call("env.set", set);
                if (isolation) {
                    json::Value iso = j(R"({"fx":"fx_1"})");
                    iso["isolation"] = isolation;
                    call("fx.set", iso);
                }
                DummyBackend backend({.mode = DummyBackend::Mode::Manual});
                REQUIRE(app.startEngine(backend, {.sampleRate = 48000, .blockSize = 512},
                                        engine::test::patient({.anticipative = anticipative})));
                const auto cycles = [&](int n) {
                    for (int i = 0; i < n; ++i) {
                        if (anticipative) (void)app.engine()->awaitRendered(4096);
                        backend.run(1);
                        app.tick();
                    }
                };
                REQUIRE(app.transport("play"));
                cycles(50);
                const auto version = app.head().version;
                const auto points = app.head().envelopes.find(env)->points.size();
                auto* instance = app.instanceOf(*model::Id::parse("fx_1"));
                REQUIRE(instance);
                // Edit: below 0.1 grabs Level, from 0.9 lets go, else moves it.
                if (hand == Hand::Closed)
                    REQUIRE(instance->openEditor({nativeWindowKind(), 0x123456789abULL}, 1));
                if (drag) {
                    REQUIRE(instance->setParam(2, 0.05));
                    cycles(10);
                    REQUIRE(instance->setParam(2, 0.3));
                    cycles(10);
                    REQUIRE(instance->setParam(2, 0.5));
                    cycles(10);
                    if (hand == Hand::Closed)
                        instance->closeEditor();  // ends the grab
                    else
                        REQUIRE(instance->setParam(2, 0.95));
                } else
                    REQUIRE(instance->setParam(2, 0.7));
                cycles(50);
                CHECK(app.head().version == version + 1);
                CHECK(app.versions().history(1).front()->txn.label == "Plug-in parameter edit");
                // A write is a step: the value held just before, then each
                // move once (one-shot: 0.7; the drag: 0.3, then 0.5).
                const auto& now = app.head().envelopes.find(env)->points;
                REQUIRE(now.size() == points + (drag ? 3 : 2));
                CHECK(now[points].value == doctest::Approx(0.5));
                if (drag) {
                    CHECK(now[points + 1].value == doctest::Approx(0.3));
                    CHECK(now[points + 2].value == doctest::Approx(0.5));
                } else
                    CHECK(now[points + 1].value == doctest::Approx(0.7));
                REQUIRE(app.transport("stop"));
                app.stopEngine();
            }
}

TEST_CASE("a VST3 editor closed right after a move ends its drag after that move") {
    // Round 92b: closing the editor mid-drag ended its grab with a flag the
    // next block handles before the editor's queue, so a move still queued
    // then was reported after the end: a second step and a doubled point.
    // The anticipative executor met it when its renderer had not yet run the
    // block after the move (release timing); the renderer's hold forces that
    // here, and the in-callback executor meets it with no cycle between.
    for (const char* mode : {"touch", "latch"})
        for (const bool anticipative : {false, true}) {
            CAPTURE(std::string(mode));
            CAPTURE(anticipative);
            Root root;
            AppOptions options;
            options.workdir = root.path;
            options.pluginPath = {FIXTURE_VST3_PATH};
            auto made = EngineApp::create(options, model::Project::linear());
            REQUIRE(made);
            EngineApp& app = **made;
            cmd::Registry registry;
            registerEngineCommands(registry);
            cmd::Dispatcher bus(registry, app);
            const auto call = [&](const char* command, json::Value args) {
                auto result = bus.execute({command, std::move(args), kTest});
                REQUIRE_MESSAGE(result, (result ? "" : result.error().toString()));
                return *result;
            };
            call("track.add", j("{}"));
            call("fx.add", j(R"({"track":"tr_1","plugin":"Test VST3 Stepped Echo"})"));
            const json::Value added = call(
                "env.add", j(R"({"fx":"fx_1","param":"Level","points":[{"beat":0,"value":0.5}]})"));
            const auto env = *model::Id::parse(added.find("env")->asString());
            json::Value set = json::Value::object();
            set["env"] = env.str();
            set["mode"] = mode;
            call("env.set", set);
            DummyBackend backend({.mode = DummyBackend::Mode::Manual});
            REQUIRE(app.startEngine(backend, {.sampleRate = 48000, .blockSize = 512},
                                    {.anticipative = anticipative}));
            const auto cycles = [&](int n) {
                for (int i = 0; i < n; ++i) {
                    if (anticipative) (void)app.engine()->awaitRendered(4096);
                    backend.run(1);
                    app.tick();
                }
            };
            REQUIRE(app.transport("play"));
            cycles(50);
            const auto version = app.head().version;
            const auto points = app.head().envelopes.find(env)->points.size();
            auto* instance = app.instanceOf(*model::Id::parse("fx_1"));
            REQUIRE(instance);
            REQUIRE(instance->openEditor({nativeWindowKind(), 0x123456789abULL}, 1));
            REQUIRE(instance->setParam(2, 0.05));  // grabs Level
            cycles(10);
            REQUIRE(instance->setParam(2, 0.3));
            cycles(10);
            // The last move and the close reach the processor in one block.
            if (anticipative) {
                app.engine()->holdRenderer(true);
                REQUIRE(app.engine()->awaitRendererHeld());
            }
            REQUIRE(instance->setParam(2, 0.5));
            instance->closeEditor();
            if (anticipative) app.engine()->holdRenderer(false);
            cycles(50);
            CHECK(app.head().version == version + 1);
            CHECK(app.versions().history(1).front()->txn.label == "Plug-in parameter edit");
            const auto& now = app.head().envelopes.find(env)->points;
            CHECK(now.size() == points + 3);
            if (now.size() == points + 3) {
                CHECK(now[points].value == doctest::Approx(0.5));
                CHECK(now[points + 1].value == doctest::Approx(0.3));
                CHECK(now[points + 2].value == doctest::Approx(0.5));
            }
            REQUIRE(app.transport("stop"));
            app.stopEngine();
        }
}

TEST_CASE("a bypassed VST3's editor edit is the plug-in's, recorded once") {
    // A bypassed stage does not process unless asked: an editor edit asks, so
    // the edit is reported as the plug-in's gesture there too, in both
    // executors and bridged.
    struct Run {
        bool anticipative;
        const char* isolation;
    };
    for (const auto [anticipative, isolation] :
         {Run{false, nullptr}, Run{true, nullptr}, Run{false, "shared_bridge"}}) {
        CAPTURE(anticipative);
        CAPTURE(isolation != nullptr);
        host::setBridgeExecutable(BRIDGE_PATH);
        Root root;
        AppOptions options;
        options.workdir = root.path;
        options.pluginPath = {FIXTURE_VST3_PATH};
        auto made = EngineApp::create(options, model::Project::linear());
        REQUIRE(made);
        EngineApp& app = **made;
        cmd::Registry registry;
        registerEngineCommands(registry);
        cmd::Dispatcher bus(registry, app);
        const auto call = [&](json::Value args, const char* command) {
            auto result = bus.execute({command, std::move(args), kTest});
            REQUIRE_MESSAGE(result, (result ? "" : result.error().toString()));
        };
        call(j("{}"), "track.add");
        call(j(R"({"track":"tr_1","plugin":"Test VST3 Stepped Echo"})"), "fx.add");
        json::Value set = j(R"({"fx":"fx_1","bypass":true})");
        if (isolation) set["isolation"] = isolation;
        call(set, "fx.set");
        DummyBackend backend({.mode = DummyBackend::Mode::Manual});
        REQUIRE(app.startEngine(backend, {.sampleRate = 48000, .blockSize = 512},
                                engine::test::patient({.anticipative = anticipative})));
        const auto cycles = [&](int n) {
            for (int i = 0; i < n; ++i) {
                if (anticipative) (void)app.engine()->awaitRendered(4096);
                backend.run(1);
                app.tick();
            }
        };
        REQUIRE(app.transport("play"));
        cycles(50);
        const auto version = app.head().version;
        auto* instance = app.instanceOf(*model::Id::parse("fx_1"));
        REQUIRE(instance);
        // The editor moves Level, with nothing sent by the host (which would
        // ask the stage to process by itself).
        REQUIRE(instance->paramText(2, 0.7));
        cycles(100);
        CHECK(app.head().version == version + 1);
        CHECK(app.versions().history(1).front()->txn.label == "Plug-in parameter edit");
        REQUIRE(app.transport("stop"));
        app.stopEngine();
    }
}

TEST_CASE("an editor edit a plan swap drops before it is heard is kept as the plug-in's state") {
    // The anticipative executor renders ahead: an editor edit rendered under
    // one plan and drained after another replaced it is dropped with that
    // plan's outputs. The plug-in's state is captured instead, so the edit
    // reaches the model and the history.
    Root root;
    AppOptions options;
    options.workdir = root.path;
    options.pluginPath = {FIXTURE_VST3_PATH};
    auto made = EngineApp::create(options, model::Project::linear());
    REQUIRE(made);
    EngineApp& app = **made;
    cmd::Registry registry;
    registerEngineCommands(registry);
    cmd::Dispatcher bus(registry, app);
    const auto call = [&](json::Value args, const char* command) {
        auto result = bus.execute({command, std::move(args), kTest});
        REQUIRE_MESSAGE(result, (result ? "" : result.error().toString()));
    };
    call(j("{}"), "track.add");
    call(j(R"({"track":"tr_1","plugin":"Test VST3 Stepped Echo"})"), "fx.add");
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    REQUIRE(
        app.startEngine(backend, {.sampleRate = 48000, .blockSize = 512}, {.anticipative = true}));
    const auto cycles = [&](int n) {
        for (int i = 0; i < n; ++i) {
            (void)app.engine()->awaitRendered(4096);
            backend.run(1);
            app.tick();
        }
    };
    REQUIRE(app.transport("play"));
    cycles(50);
    auto* instance = app.instanceOf(*model::Id::parse("fx_1"));
    REQUIRE(instance);
    const auto before = app.head().fx.find(*model::Id::parse("fx_1"))->state;
    REQUIRE(instance->setParam(2, 0.7));      // the editor moves Level
    (void)app.engine()->awaitRendered(4096);  // rendered, not heard
    call(j("{}"), "track.add");               // a new plan
    const auto version = app.head().version;
    cycles(100);
    CHECK(app.head().version == version + 1);
    CHECK(app.head().fx.find(*model::Id::parse("fx_1"))->state != before);
    REQUIRE(app.transport("stop"));
    app.stopEngine();
}

TEST_CASE("a VST3 editor's edit during modulation is the plug-in's, recorded once") {
    // Review round 81, E2: the editor's beginEdit, performEdit and endEdit
    // reach the engine as the plug-in's gesture (as a CLAP plug-in's), so its
    // edit of a parameter whose lane is sending is recorded, once, while the
    // processor's echoes of the lane are not. The fixture's editor moves
    // Level when the host sets Edit. In every executor (the anticipative one
    // too, where a state capture on the "edited" flag raced the rendered
    // gesture until the flag was left to instances that do not process).
    struct Run {
        bool anticipative;
        const char* isolation;
    };
    for (const char* mode : {"read", "touch"})
        for (const auto [anticipative, isolation] :
             {Run{false, nullptr}, Run{true, nullptr}, Run{false, "shared_bridge"}}) {
            CAPTURE(std::string(mode));
            CAPTURE(anticipative);
            CAPTURE(isolation != nullptr);
            EchoRig rig(false, mode, isolation, 36, {}, "Test VST3 Stepped Echo", "Level");
            EngineApp& app = *rig.app;
            DummyBackend backend({.mode = DummyBackend::Mode::Manual});
            REQUIRE(app.startEngine(backend, {.sampleRate = 48000, .blockSize = 512},
                                    engine::test::patient({.anticipative = anticipative})));
            const auto cycles = [&](int n) {
                for (int i = 0; i < n; ++i) {
                    if (anticipative) (void)app.engine()->awaitRendered(4096);
                    backend.run(1);
                    app.tick();
                }
            };
            REQUIRE(app.transport("play"));
            cycles(50);
            const auto version = app.head().version;
            auto* instance = app.instanceOf(rig.fx);
            REQUIRE(instance);
            REQUIRE(instance->setParam(2, 0.7));  // the editor moves Level
            cycles(100);
            CHECK(app.head().version == version + 1);
            CHECK(app.versions().history(1).front()->txn.label == "Plug-in parameter edit");
            REQUIRE(app.transport("stop"));
            app.stopEngine();
        }
}
