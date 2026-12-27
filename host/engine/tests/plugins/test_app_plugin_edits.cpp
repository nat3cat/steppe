// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A plug-in's own edits against what the host sends it: echoes of moving lanes,
// stepped and VST3 parameters, editor edits while bypassed, during modulation
// or dropped by a plan swap, each recorded once. Its own entry so test_app
// fits a native CI runner; the shared helpers are app_test_support.h.
#include <doctest/doctest.h>
#include <supple/test/result.h>
#include "../../../../tests/file_platform.h"
#if !defined(_WIN32)
#include <poll.h>
#include <unistd.h>
#else
#include <fcntl.h>
#include <io.h>
#include <share.h>
#include <sys/stat.h>
#endif

#include <algorithm>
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
#include <supple/host/bridge.h>
#include <supple/host/instance.h>
#include <supple/model/project_file.h>
#include <supple/model/schemas.h>
#include <supple/params/params.h>

#include <supple/analysis/analysis.h>
#include <atomic>
#if defined(SUPPLE_TEST_JACK)
#include "devices/fake_jack.h"
#endif
#include "app_rig.h"
#include "app_test_support.h"
#include "commands/command_validation.h"
#include "engine_fixture.h"
#include "history_sequence.h"
#include "plugins/bridge_patience.h"
#include "recording/recording_files.h"

using namespace supple;
using namespace supple::engine;
using namespace engine_fixture;
namespace fs = std::filesystem;
using namespace app_test;

namespace {
// An app over the test VST3s alone; `bridged` sets the plug-in bridge first,
// for runs that isolate the plug-in.
struct Vst3App {
    explicit Vst3App(bool bridged = false) {
        if (bridged) host::setBridgeExecutable(BRIDGE_PATH);
        AppOptions options;
        options.workdir = root.path;
        options.pluginPath = {FIXTURE_VST3_PATH};
        made = createApp(options, model::Project::linear());
        bus = std::make_unique<cmd::Dispatcher>(registry, *made);
    }
    Root root;
    std::unique_ptr<EngineApp> made;
    EngineApp& app() { return *made; }
    EngineRegistry registry;
    std::unique_ptr<cmd::Dispatcher> bus;
    json::Value run(const char* command, Args args = "{}") {
        return requireValue(bus->execute({command, std::move(args.value), kTest}));
    }
};

// The engine started on a backend the test steps by hand, at 48 kHz in
// blocks of `block`: cycles() runs and ticks blocks, first waiting until the
// renderer is as far ahead as it goes when the executor renders ahead. Then what
// it renders between two calls does not depend on when its thread runs.
struct Stepped {
    Stepped(EngineApp& engineApp, std::uint32_t blockSize, const EngineOptions& options)
        : app(engineApp), block(blockSize), anticipative(options.anticipative) {
        REQUIRE(app.startEngine(backend, {.sampleRate = 48000, .blockSize = block}, options));
    }
    ~Stepped() { app.stopEngine(); }  // also when a test ends early: the backend goes first
    void cycles(int n) {
        for (int i = 0; i < n; ++i) {
            if (anticipative) REQUIRE(app.engine()->awaitRendered(1 << 20));
            backend.run(1);
            app.tick();
        }
    }
    void seconds(double s) { cycles(int(s * 48000 / block)); }
    EngineApp& app;
    DummyBackend backend{DummyBackend::Options{.mode = DummyBackend::Mode::Manual}};
    std::uint32_t block;
    bool anticipative;
};

// Blocks between two moves of a hand that rests in between: 0.3 s, where 0.1 s is a rest.
constexpr int kRest = 30;

// Test VST3 Stepped Echo on a new track, its Level on an envelope (at 0.5) in
// `mode`: the envelope.
model::Id levelLane(Vst3App& rig, const char* mode) {
    rig.run("track.add");
    rig.run("fx.add", R"({"track":"tr_1","plugin":"Test VST3 Stepped Echo"})");
    const json::Value added =
        rig.run("env.add", R"({"fx":"fx_1","param":"Level","points":[{"beat":0,"value":0.5}]})");
    const auto env = *model::Id::parse(added.find("env")->asString());
    auto set = json::Value::object({{"env", env.str()}, {"mode", mode}});
    rig.run("env.set", set);
    return env;
}

// An app with a track, a plug-in modulated through its envelope by a fast
// LFO, the plug-in echoing each value it is sent (the gui-lead's second walk,
// defect 1). `clap`: the edge fixture in its echo mode (36), its parameter 7
// (automatable, not modulatable); else Test VST3 Gain's Gain.
struct EchoRig {
    Root root;
    std::unique_ptr<EngineApp> app;
    std::unique_ptr<EngineRegistry> registry;
    std::unique_ptr<cmd::Dispatcher> bus;
    model::Id fx{model::Kind::Fx, 1}, env;
    std::string modulation;
    json::Value call(const char* command, const json::Value& args) {
        return requireValue(bus->execute({command, args, kTest}));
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
        app = createApp(options, model::Project::linear());
        registry = std::make_unique<EngineRegistry>();
        bus = std::make_unique<cmd::Dispatcher>(*registry, *app);
        call("track.add", j("{}"));
        if (clap) {
            call("fx.add", j(R"({"track":"tr_1","plugin":"com.suppleaudio.test.edge"})"));
            setEdgeMode(*app, fx, echoMode);
            call("env.add", j(R"({"fx":"fx_1","param":"7","points":[{"beat":0,"value":500}]})"));
            // The others as 7's (the commands read the fixture in its default
            // state, where only 7 exists).
            if (params.size() > 1) {
                const model::Envelope seven = *app->head().envelopes.begin()->value;
                auto more = requireValue(app->beginTransaction(kTest, "More envelopes"));
                for (std::size_t k = 1; k < params.size(); ++k) {
                    model::Envelope copy = seven;
                    copy.target.param = params[k];
                    app->txn().create(copy);
                }
                REQUIRE(app->commitTransaction(more));
            }
            // The LFO (built on the pan: the commands read the fixture in its
            // default state, where 7 is read-only), and a route from it into 7.
            const json::Value made2 =
                call("modulate", j(R"({"target":{"track":"tr_1","param":"pan"},"source":"lfo"})"));
            const model::Modulation& pan = *app->head().modulations.find(
                *model::Id::parse(made2.find("modulation")->asString()));
            auto routing = requireValue(app->beginTransaction(kTest, "Route into the envelope"));
            for (const char* param : params) {
                model::Modulation into;
                into.source = pan.source;
                into.target = {fx, param};
                into.depth = 1e-7;
                const auto id = app->txn().create(into).str();
                if (modulation.empty()) modulation = id;
            }
            REQUIRE(app->commitTransaction(routing));
            auto fast = json::Value::object(
                {{"module", made2.find("module")->asString()}, {"params", j(R"({"rate": 5})")}});
            call("module.set", fast);
        } else {
            json::Value add = j(R"({"track":"tr_1"})");
            add["plugin"] = vst3;
            call("fx.add", add);
            json::Value target = j(R"({"target":{"fx":"fx_1"},"source":"lfo"})");
            target["target"]["param"] = vst3Param;
            const json::Value made2 = call("modulate", target);
            modulation = made2.find("modulation")->asString();
            auto fast = json::Value::object(
                {{"module", made2.find("module")->asString()}, {"params", j(R"({"rate": 5})")}});
            call("module.set", fast);
        }
        for (const auto& e : app->head().envelopes)
            if (e.value->target.object == fx) {
                env = e.id;
                auto set = json::Value::object({{"env", env.str()}, {"mode", mode}});
                call("env.set", set);
            }
        REQUIRE(env.n != 0);
        if (isolation) {
            auto iso = json::Value::object({{"fx", "fx_1"}, {"isolation", isolation}});
            call("fx.set", iso);
        }
    }
};
}  // namespace

TEST_CASE("the values the host sends a plug-in are not its edits, though it echoes them") {
    // The gui-lead's second walk, defect 1: a VST3 parameter modulated through
    // its envelope flooded the history with "Plug-in parameter edit" entries,
    // playing or stopped, and a writing mode wrote points. Both fixtures echo
    // each value they are sent; over seconds of modulated running, stopped and
    // playing: no version, no point, the history as it was. In both executors,
    // and bridged (the bridge carries the outputs).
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
                Stepped blocks(app, 512, {.anticipative = run.anticipative});
                blocks.seconds(0.5);
                const auto version = app.head().version;
                // The newest history entry (a flood adds "Plug-in parameter edit"s).
                const auto newest = [&] { return app.versions().history(1).front()->id; };
                const auto history = newest();
                const auto points = app.head().envelopes.find(rig.env)->points.size();
                REQUIRE(app.modulationOffsets().count(*model::Id::parse(rig.modulation)));
                blocks.seconds(2);  // stopped: the LFO runs on
                CHECK(app.head().version == version);
                REQUIRE(app.transport().play());
                blocks.seconds(2);
                CHECK(app.head().version == version);
                CHECK(newest() == history);
                CHECK(app.head().envelopes.find(rig.env)->points.size() == points);
                REQUIRE(app.transport().stop());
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
        Stepped blocks(app, 512, {.anticipative = false});
        REQUIRE(app.transport().play());
        blocks.cycles(50);
        const auto version = app.head().version;
        auto* instance = app.instanceOf(rig.fx);
        REQUIRE(instance);
        REQUIRE(instance->openEditor({nativeWindowKind(), 0x123456789abULL}, 1));
        blocks.cycles(50);
        instance->closeEditor();
        blocks.cycles(50);
        CHECK(app.head().version == version + 1);
        CHECK(app.versions().history(1).front()->txn.label == "Plug-in parameter edit");
        REQUIRE(app.transport().stop());
        app.stopEngine();
    }
}

TEST_CASE("echoes of several moving lanes, at once or a block late, are not edits") {
    // Three LFO-modulated parameters send about 96 values in an anticipative block of 1024 (and
    // two in-callback at 2048 send 128), more than an echo filter could keep. The filter goes by
    // the parameter its lane sent this block or the one before, so neither the count nor an echo
    // one block late (mode 37) makes an edit.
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
        Stepped blocks(app, run.block, {.anticipative = run.anticipative});
        blocks.seconds(0.5);
        const auto version = app.head().version;
        const auto newest = [&] { return app.versions().history(1).front()->id; };
        const auto history = newest();
        blocks.seconds(1);
        CHECK(app.head().version == version);
        REQUIRE(app.transport().play());
        blocks.seconds(1.5);
        CHECK(app.head().version == version);
        CHECK(newest() == history);
        REQUIRE(app.transport().stop());
        app.stopEngine();
    }
}

TEST_CASE("a stepped VST3 parameter on a ramp reports its steps, and they are not edits") {
    // A stepped plug-in reports the step it plays, not the value the host sent. Its lane sent the
    // parameter, so the echo is the host's, whatever its value. In both executors.
    for (const bool anticipative : {false, true}) {
        CAPTURE(anticipative);
        Vst3App rig;
        EngineApp& app = rig.app();
        rig.run("track.add");
        rig.run("fx.add", R"({"track":"tr_1","plugin":"Test VST3 Stepped Echo"})");
        rig.run(
            "env.add",
            R"({"fx":"fx_1","param":"Steps","points":[{"beat":0,"value":0},{"beat":4,"value":1}]})");
        Stepped blocks(app, 512, {.anticipative = anticipative});
        blocks.seconds(0.2);
        const auto version = app.head().version;
        REQUIRE(app.transport().play());
        blocks.seconds(2.5);  // the ramp crosses every step
        CHECK(app.head().version == version);
        REQUIRE(app.transport().stop());
        app.stopEngine();
    }
}

TEST_CASE("a VST3 editor's edit of a parameter no lane is sending is one step, its points once") {
    // With no lane sending the parameter, the processor's report of the editor's edit is not a
    // second, gestureless edit: playing in touch or latch, one edit makes one step and one point.
    // A one-shot edit (performEdit alone), a drag of two moves (beginEdit, performEdit twice,
    // endEdit) and one whose editor closes mid-drag (no endEdit), in both executors and bridged.
    // The plug-in's state is never captured as a step of its own while it processes (its plan
    // swap would drop the drag's gesture).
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
                Vst3App rig(true);
                EngineApp& app = rig.app();
                const model::Id env = levelLane(rig, mode);
                if (isolation) {
                    json::Value iso = j(R"({"fx":"fx_1"})");
                    iso["isolation"] = isolation;
                    rig.run("fx.set", iso);
                }
                Stepped blocks(app, 512, engine::test::patient({.anticipative = anticipative}));
                REQUIRE(app.transport().play());
                blocks.cycles(50);
                const auto version = app.head().version;
                const auto points = app.head().envelopes.find(env)->points.size();
                auto* instance = app.instanceOf(*model::Id::parse("fx_1"));
                REQUIRE(instance);
                // Edit: below 0.1 grabs Level, from 0.9 lets go, else moves it.
                if (hand == Hand::Closed)
                    REQUIRE(instance->openEditor({nativeWindowKind(), 0x123456789abULL}, 1));
                if (drag) {
                    REQUIRE(instance->setParam(2, 0.05));
                    blocks.cycles(10);
                    REQUIRE(instance->setParam(2, 0.3));
                    blocks.cycles(kRest);
                    REQUIRE(instance->setParam(2, 0.5));
                    // Let go in the same block, its last value and the lane's would be one point.
                    blocks.cycles(kRest);
                    if (hand == Hand::Closed)
                        instance->closeEditor();  // ends the grab
                    else
                        REQUIRE(instance->setParam(2, 0.95));
                } else
                    REQUIRE(instance->setParam(2, 0.7));
                blocks.cycles(50);
                CHECK(app.head().version == version + 1);
                CHECK(app.versions().history(1).front()->txn.label == "Plug-in parameter edit");
                // A write is a step: the value held just before, then each move once. The
                // one-shot's is 0.7, the drag's 0.3 and, after a rest, 0.5. A touch ends at the
                // lane's level again.
                const auto& now = app.head().envelopes.find(env)->points;
                std::vector<double> written =
                    drag ? std::vector{0.5, 0.3, 0.3, 0.5} : std::vector{0.5, 0.7};
                if (std::string_view(mode) == "touch") written.push_back(0.5);
                std::string curve;
                for (const auto& p : now)
                    curve += std::to_string(p.pos) + ": " + std::to_string(p.value) + "  ";
                CAPTURE(curve);
                REQUIRE(now.size() == points + written.size());
                for (std::size_t i = 0; i < written.size(); ++i)
                    CHECK(now[points + i].value == doctest::Approx(written[i]));
                REQUIRE(app.transport().stop());
                app.stopEngine();
            }
}

TEST_CASE("a VST3 editor closed right after a move ends its drag after that move") {
    // Closing the editor mid-drag ends its grab with a flag the next block handles before the
    // editor's queue, so a move still queued then must be reported before the end: one step, one
    // point. The anticipative executor meets it when its renderer has not yet run the block after
    // the move; the renderer's hold forces that here, and the in-callback executor meets it with
    // no cycle between.
    for (const char* mode : {"touch", "latch"})
        for (const bool anticipative : {false, true}) {
            CAPTURE(std::string(mode));
            CAPTURE(anticipative);
            Vst3App rig;
            EngineApp& app = rig.app();
            const model::Id env = levelLane(rig, mode);
            Stepped blocks(app, 512, {.anticipative = anticipative});
            REQUIRE(app.transport().play());
            blocks.cycles(50);
            const auto version = app.head().version;
            const auto points = app.head().envelopes.find(env)->points.size();
            auto* instance = app.instanceOf(*model::Id::parse("fx_1"));
            REQUIRE(instance);
            REQUIRE(instance->openEditor({nativeWindowKind(), 0x123456789abULL}, 1));
            REQUIRE(instance->setParam(2, 0.05));  // grabs Level
            blocks.cycles(10);
            REQUIRE(instance->setParam(2, 0.3));
            blocks.cycles(kRest);
            // The last move and the close reach the processor in one block.
            if (anticipative) {
                app.engine()->holdRenderer(true);
                REQUIRE(app.engine()->awaitRendererHeld());
            }
            REQUIRE(instance->setParam(2, 0.5));
            instance->closeEditor();
            if (anticipative) app.engine()->holdRenderer(false);
            blocks.cycles(50);
            CHECK(app.head().version == version + 1);
            CHECK(app.versions().history(1).front()->txn.label == "Plug-in parameter edit");
            const auto& now = app.head().envelopes.find(env)->points;
            // 0.3 rests until the move to 0.5, which is the lane's own level.
            REQUIRE(now.size() == points + 4);
            CHECK(now[points].value == doctest::Approx(0.5));
            CHECK(now[points + 1].value == doctest::Approx(0.3));
            CHECK(now[points + 2].value == doctest::Approx(0.3));
            CHECK(now[points + 3].value == doctest::Approx(0.5));
            REQUIRE(app.transport().stop());
            app.stopEngine();
        }
}

TEST_CASE("a VST3 editor's edit after the engine stopped is one step with its state") {
    Vst3App rig;
    EngineApp& app = rig.app();
    (void)levelLane(rig, "read");
    Stepped blocks(app, 512, {});
    blocks.cycles(4);
    app.stopEngine();
    auto* instance = app.instanceOf(*model::Id::parse("fx_1"));
    REQUIRE(instance);
    CHECK(instance->active());
    app.setFixedClock(1000);
    app.tick();
    const auto version = app.head().version;
    REQUIRE(instance->openEditor({nativeWindowKind(), 0x123456789abULL}, 1));
    REQUIRE(instance->setParam(2, 0.7));  // moves Level
    app.setFixedClock(2000);
    app.tick();
    CHECK(app.head().version == version + 1);
    const auto* fx = app.head().fx.find(*model::Id::parse("fx_1"));
    CHECK(fx->params.at(3) == doctest::Approx(0.7));
    REQUIRE(fx->state);
    CHECK(app.head().blobs.at(*fx->state)->data == requireValue(instance->saveState()));
    instance->closeEditor();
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
        Vst3App rig(true);
        EngineApp& app = rig.app();
        rig.run("track.add");
        rig.run("fx.add", R"({"track":"tr_1","plugin":"Test VST3 Stepped Echo"})");
        json::Value set = j(R"({"fx":"fx_1","bypass":true})");
        if (isolation) set["isolation"] = isolation;
        rig.run("fx.set", set);
        Stepped blocks(app, 512, engine::test::patient({.anticipative = anticipative}));
        REQUIRE(app.transport().play());
        blocks.cycles(50);
        const auto version = app.head().version;
        auto* instance = app.instanceOf(*model::Id::parse("fx_1"));
        REQUIRE(instance);
        // The editor moves Level, with nothing sent by the host (which would
        // ask the stage to process by itself).
        REQUIRE(instance->paramText(2, 0.7));
        if (isolation) {
            // The bridge reports request_process through its watcher. The
            // manual callback can finish all 100 bypassed blocks before that
            // thread runs. Wait for the request without consuming it.
            const auto deadline = std::chrono::steady_clock::now() +
                                  std::chrono::milliseconds(engine::test::kPatientBridgeMs);
            while (!instance->processRequested() && std::chrono::steady_clock::now() < deadline) {
                app.tick();
                std::this_thread::yield();
            }
            REQUIRE(instance->processRequested());
        }
        blocks.cycles(100);
        CHECK(app.head().version == version + 1);
        CHECK(app.versions().history(1).front()->txn.label == "Plug-in parameter edit");
        REQUIRE(app.transport().stop());
        app.stopEngine();
    }
}

TEST_CASE("an editor edit rendered ahead reaches the project whatever comes before it is heard") {
    // A new plan leaves it to be heard. A seek drops it with the audio, and the plug-in's state is
    // captured instead.
    Vst3App rig;
    EngineApp& app = rig.app();
    rig.run("track.add");
    rig.run("fx.add", R"({"track":"tr_1","plugin":"Test VST3 Stepped Echo"})");
    Stepped blocks(app, 512, {.anticipative = true});
    REQUIRE(app.transport().play());
    blocks.cycles(50);
    auto* instance = app.instanceOf(*model::Id::parse("fx_1"));
    REQUIRE(instance);
    const auto before = app.head().fx.find(*model::Id::parse("fx_1"))->state;
    REQUIRE(instance->setParam(2, 0.7));  // the editor moves Level
    blocks.backend.run(4);                // room for the renderer, which takes it
    REQUIRE(app.engine()->awaitRendered(1 << 20));
    std::string label;
    SUBCASE("a new plan") {
        label = "Plug-in parameter edit";
        rig.run("track.add");
    }
    SUBCASE("a seek") {
        label = "Plug-in state";
        rig.run("transport.seek", R"({"beat":0})");
    }
    const auto version = app.head().version;
    blocks.cycles(100);
    CHECK(app.head().version == version + 1);
    CHECK(app.versions().history(1).front()->txn.label == label);
    CHECK(app.head().fx.find(*model::Id::parse("fx_1"))->state != before);
    REQUIRE(app.transport().stop());
    app.stopEngine();
}

TEST_CASE("a VST3 editor's edit during modulation is the plug-in's, recorded once") {
    // The editor's beginEdit, performEdit and endEdit reach the engine as the plug-in's gesture
    // (as a CLAP plug-in's), so its edit of a parameter whose lane is sending is recorded, once,
    // while the processor's echoes of the lane are not. The fixture's editor moves Level when the
    // host sets Edit. In every executor: the "edited" flag is left to instances that do not
    // process, so no state capture races the rendered gesture.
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
            Stepped blocks(app, 512, engine::test::patient({.anticipative = anticipative}));
            REQUIRE(app.transport().play());
            blocks.cycles(50);
            const auto version = app.head().version;
            auto* instance = app.instanceOf(rig.fx);
            REQUIRE(instance);
            REQUIRE(instance->setParam(2, 0.7));  // the editor moves Level
            blocks.cycles(100);
            CHECK(app.head().version == version + 1);
            CHECK(app.versions().history(1).front()->txn.label == "Plug-in parameter edit");
            REQUIRE(app.transport().stop());
            app.stopEngine();
        }
}

TEST_CASE(
    "a process fault is reported once as fx.failed, leaves processing, and fx.restart "
    "recovers it") {
    host::setBridgeExecutable(BRIDGE_PATH);
    struct Case {
        int mode;  // 10: CLAP_PROCESS_ERROR, 11: non-finite output
        const char* code;
        const char* isolation;
        bool anticipative;
    };
    for (const Case& c : {Case{10, "engine.plugin_process", "in_process", true},
                          Case{11, "engine.plugin_nonfinite", "shared_bridge", false}}) {
        CAPTURE(c.code);
        CAPTURE(c.isolation);
        CAPTURE(c.anticipative);
        // Before the app, which stops its engine first however the case ends.
        DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = 32768});
        AppRig rig;
        EngineApp& app = *rig.app;
        const bool shared = std::string_view(c.isolation) == "shared_bridge";
        // Sine tracks hard left and right, holding a note: fx_2 the crash
        // fixture, turning to `mode` at beat 0.5 (frame 12000); fx_4 the gain.
        rig.run("batch", R"({"steps": [
            {"command": "track.add", "args": {"name": "Faulty"}, "as": "a"},
            {"command": "track.set", "args": {"track": "${a.track}", "pan": -100}},
            {"command": "fx.add", "args": {"track": "${a.track}", "plugin": "Test Sine"}},
            {"command": "fx.add", "args": {"track": "${a.track}", "plugin": "com.suppleaudio.test.crash"}},
            {"command": "item.add", "args": {"track": "${a.track}", "bar": 1, "notation": "voice lead; 1: C4:w | C4:w"}},
            {"command": "track.add", "args": {"name": "Sibling"}, "as": "b"},
            {"command": "track.set", "args": {"track": "${b.track}", "pan": 100}},
            {"command": "fx.add", "args": {"track": "${b.track}", "plugin": "Test Sine"}},
            {"command": "fx.add", "args": {"track": "${b.track}", "plugin": "com.suppleaudio.test.gain"}},
            {"command": "item.add", "args": {"track": "${b.track}", "bar": 1, "notation": "voice sib; 1: G4:w | G4:w"}}]})");
        for (const char* fx : {"fx_2", "fx_4"})
            rig.run("fx.set", json::Value::object({{"fx", fx}, {"isolation", c.isolation}}));
        const std::string envArgs =
            R"({"fx": "fx_2", "param": "Mode", "points": [{"beat": 0, "value": 0, "shape": "square"}, )"
            R"({"beat": 0.5, "value": )" +
            std::to_string(c.mode) + R"(, "shape": "square"}]})";
        const std::string env = rig.run("env.add", envArgs).find("env")->asString();

        REQUIRE(
            app.startEngine(backend, {.sampleRate = 48000, .blockSize = 256},
                            engine::test::patient({.anticipative = c.anticipative, .workers = 0})));
        // Runs `blocks` cycles, rendered ahead first when anticipative.
        const auto step = [&](int blocks, bool tick) {
            for (int i = 0; i < blocks; ++i) {
                if (c.anticipative) REQUIRE(app.engine()->awaitRendered(4096));
                backend.run(1);
                if (tick) app.tick();
            }
        };
        const auto failedEvents = [&] {
            std::vector<json::Value> out;
            for (auto& [topic, payload] : app.takeEvents())
                if (topic == "fx.failed") out.push_back(std::move(payload));
            return out;
        };
        const model::Id crashFx = *model::Id::parse("fx_2");
        host::Instance* crash = app.instanceOf(crashFx);
        host::Instance* peer = app.instanceOf(*model::Id::parse("fx_4"));
        REQUIRE(crash != nullptr);
        REQUIRE(peer != nullptr);
        const int pid = peer->bridgePid();
        if (shared) CHECK((pid > 0 && crash->bridgePid() == pid));
        (void)app.takeEvents();
        CHECK(app.reportedFailures().empty());
        REQUIRE(app.transport().play());

        // Past the fault (64 blocks, unticked), its executor has let go of
        // it: the first tick reports it and deactivates it.
        step(64, false);
        REQUIRE(crash->failed());
        CHECK_FALSE(crash->processing());
        CHECK(app.engine()->processErrors() == 1);
        app.tick();
        CHECK_FALSE(crash->active());
        const auto failed = failedEvents();
        REQUIRE(failed.size() == 1);
        CHECK(failed[0].find("fx")->asString() == "fx_2");
        CHECK(failed[0].find("incident") == nullptr);
        const json::Value* error = failed[0].find("error");
        REQUIRE(error != nullptr);
        CHECK(error->find("code")->asString() == c.code);
        CHECK(error->find("path")->asString() == "/fx/fx_2");
        CHECK_FALSE(error->find("message")->asString().empty());
        CHECK_FALSE(error->find("hint")->asString().empty());
        // The tick kept what it reported, before any status read.
        REQUIRE(app.reportedFailures().size() == 1);
        REQUIRE(app.reportedFailures().contains(crashFx));
        CHECK(app.reportedFailures().at(crashFx) ==
              engine::FxFailure{error->find("message")->asString(), ""});
        CHECK(failed[0].find("reason")->asString() == error->find("message")->asString());
        const engine::DeviceReadout device = app.engineHost().device();
        const json::Value status = rig.run("engine.status");
        CHECK(device.running);
        CHECK(device.processErrors == 1);
        CHECK(device.backend == status.find("backend")->asString());
        CHECK(device.sampleRate == 48000);
        CHECK(device.block == 256);
        CHECK(device.xruns == status.find("xruns")->asInt());
        CHECK(device.bridgeLate == status.find("bridge_late")->asInt());
        CHECK(device.anticipationMisses == status.find("anticipation_misses")->asInt());
        CHECK(device.restartNeeded == status.find("restart_needed")->asBool());
        CHECK(status.find("running")->asBool());
        CHECK(status.find("process_errors")->asInt() == 1);
        REQUIRE(status.find("failed_fx")->size() == 1);
        CHECK(status.find("failed_fx")->at(0).asString() == "fx_2");
        REQUIRE(status.find("failed_errors")->size() == 1);
        const json::Value& entry = status.find("failed_errors")->at(0);
        CHECK(entry.find("fx")->asString() == "fx_2");
        CHECK(entry.find("error")->find("code")->asString() == c.code);
        CHECK(entry.find("incident") == nullptr);
        CHECK(entry.find("reason")->asString() == app.reportedFailures().at(crashFx).reason);

        // Reported no more, while the sibling plays on.
        step(16, true);
        CHECK(failedEvents().empty());
        CHECK(app.reportedFailures().size() == 1);
        CHECK_FALSE(peer->failed());
        CHECK(peer->processing());
        if (shared) CHECK(peer->bridgePid() == pid);

        // An edit keeps the quarantine; fx.restart recreates the instance
        // (the fault's envelope gone first), in the same shared bridge.
        rig.run("env.remove", json::Value::object({{"env", env}}));
        CHECK(app.instanceOf(crashFx) == crash);
        rig.run("fx.restart", R"({"fx": "fx_2"})");
        if (c.anticipative) REQUIRE(app.engine()->awaitPlan());
        step(32, true);
        host::Instance* recovered = app.instanceOf(crashFx);
        REQUIRE(recovered != nullptr);
        CHECK(recovered != crash);
        CHECK_FALSE(recovered->failed());
        CHECK(recovered->active());
        CHECK(recovered->processing());
        if (shared) CHECK(recovered->bridgePid() == pid);
        CHECK(app.reportedFailures().empty());  // the ticks saw it recover
        CHECK(failedEvents().empty());
        const json::Value recoveredStatus = rig.run("engine.status");
        CHECK(recoveredStatus.find("failed_fx")->size() == 0);
        CHECK(recoveredStatus.find("failed_errors")->size() == 0);
        CHECK(recoveredStatus.find("process_errors")->asInt() == 1);
        CHECK(app.engine()->bridgeLateCycles() == 0);
        REQUIRE(app.transport().stop());
        app.stopEngine();
        CHECK(app.engineHost().device().running == false);
        CHECK(app.engineHost().device().xruns == 0);

        // Heard after the fault (the dry left, the sibling right) and after
        // the restart, never non-finite.
        const auto& cap = backend.capture();
        REQUIRE(cap.channels.size() == 2);
        REQUIRE(cap.frames() >= 28672);
        const auto loud = [](float v) { return std::fabs(v) > 0.05f; };
        for (const auto& ch : cap.channels) {
            CHECK(std::all_of(ch.begin(), ch.end(), [](float v) { return std::isfinite(v); }));
            CHECK(std::any_of(ch.begin() + 16384, ch.begin() + 20480, loud));
            CHECK(std::any_of(ch.begin() + 22528, ch.begin() + 28672, loud));
        }
    }
}

TEST_CASE("a preset picked in a VST3's own editor is one undoable step with its state") {
    struct Run {
        bool playing;
        const char* isolation;
    };
    for (const auto [playing, isolation] :
         {Run{false, "in_process"}, Run{true, "in_process"}, Run{false, "shared_bridge"}}) {
        CAPTURE(playing);
        CAPTURE(isolation);
        Vst3App rig(true);
        EngineApp& app = rig.app();
        rig.run("track.add");
        rig.run("fx.add", R"({"track":"tr_1","plugin":"Test VST3 Presets"})");
        rig.run("fx.set", json::Value::object({{"fx", "fx_1"}, {"isolation", isolation}}));
        Stepped blocks(app, 512, engine::test::patient({}));
        if (playing) REQUIRE(app.transport().play());
        blocks.cycles(20);
        const auto fx = *model::Id::parse("fx_1");
        auto* instance = app.instanceOf(fx);
        REQUIRE(instance);
        const auto before = app.head().fx.find(fx)->state;
        const auto version = app.head().version;
        REQUIRE(instance->setParam(2, 0.25));  // the editor loads its preset
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::milliseconds(engine::test::kPatientBridgeMs);
        while (app.head().version == version && std::chrono::steady_clock::now() < deadline)
            blocks.cycles(1);
        CHECK(app.head().version == version + 1);
        CHECK(app.versions().history(1).front()->txn.label == "Plug-in state");
        CHECK(app.head().fx.find(fx)->state != before);
        CHECK(requireValue(instance->paramValue(1)) == doctest::Approx(0.9));
        rig.run("history.undo");
        CHECK(app.head().fx.find(fx)->state == before);
        if (playing) REQUIRE(app.transport().stop());
        app.stopEngine();
    }
}

TEST_CASE("fx.describe shows what the live plug-in logged") {
    for (const char* isolation : {"in_process", "shared_bridge"}) {
        CAPTURE(isolation);
        Vst3App rig(true);
        EngineApp& app = rig.app();
        rig.run("track.add");
        rig.run("fx.add", R"({"track":"tr_1","plugin":"Test VST3 Presets"})");
        rig.run("fx.set", json::Value::object({{"fx", "fx_1"}, {"isolation", isolation}}));
        Stepped blocks(app, 512, engine::test::patient({}));
        blocks.cycles(20);
        const auto described = [&] { return rig.run("fx.describe", R"({"fx":"fx_1"})"); };
        CHECK_FALSE(described().find("log"));
        auto* instance = app.instanceOf(*model::Id::parse("fx_1"));
        REQUIRE(instance);
        REQUIRE(instance->setParam(2, 1.0));  // it asks to be reloaded
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::milliseconds(engine::test::kPatientBridgeMs);
        while (!described().find("log") && std::chrono::steady_clock::now() < deadline)
            blocks.cycles(1);
        const auto result = described();
        REQUIRE(result.find("log"));
        REQUIRE(result.find("log")->size() == 1);
        CHECK(result.find("log")->at(0).asString().starts_with("warning: the plug-in changed"));
        app.stopEngine();
    }
}
