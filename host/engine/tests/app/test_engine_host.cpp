// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The engine across what happens around it: another project, a changed device, a failed start.
#include <doctest/doctest.h>
#include <supple/base/sleep.h>
#include <supple/base/waitable.h>
#if defined(SUPPLE_TEST_JACK)
#include <supple/engine/jack.h>
#endif
#include <supple/test/result.h>

#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include "app_rig.h"
#if defined(SUPPLE_TEST_JACK)
#include "devices/fake_jack.h"
#endif

using namespace supple;
using namespace supple::engine;
using namespace app_test;
using namespace engine_fixture;

namespace {
struct HostRig : AppRig {
    DummyBackend backend{{.mode = DummyBackend::Mode::Manual}};
    HostRig() { app->setFixedClock(1'000'000); }
    ~HostRig() { app->stopEngine(); }

    void start() { REQUIRE(app->startEngine(backend, {}, {.anticipative = false})); }
    std::string saved(const std::string& name) {
        const auto file = (root.path / name).string();
        run("project.save", json::Value::object({{"path", file}}));
        return file;
    }
    std::vector<json::Value> events(std::string_view topic) {
        std::vector<json::Value> out;
        for (auto& [name, payload] : app->takeEvents())
            if (name == topic) out.push_back(std::move(payload));
        return out;
    }
};
}  // namespace

TEST_CASE_FIXTURE(HostRig, "a project opens on the running device, stopped at its start") {
    run("track.add", R"({"name":"Bass"})");
    const auto file = saved("a.json");
    start();
    run("transport.seek", R"({"seconds":3})");
    run("transport.loop", R"({"start_seconds":1,"end_seconds":2,"enabled":true})");
    run("transport.punch", R"({"start_seconds":1,"end_seconds":2,"enabled":true})");
    backend.run(4);
    run("project.open", json::Value::object({{"path", file}}));
    REQUIRE(app->engine());
    CHECK(app->backend() == &backend);
    CHECK(app->engine()->latestSession()->version == app->head().version);
    auto at = run("transport.get");
    CHECK(at["seconds"].asDouble() == 0);
    CHECK_FALSE(at["playing"].asBool());
    // The ranges belong to the project they were set in.
    CHECK_FALSE(app->transport().loop().enabled);
    CHECK(app->transport().loop().end == 0);
    CHECK_FALSE(app->transport().punch().enabled);
    CHECK(app->transport().punch().end == 0);
}

TEST_CASE_FIXTURE(HostRig,
                  "a project whose engine cannot start is open all the same, and says so") {
    run("track.add", R"({"name":"Bass"})");
    const auto file = saved("a.json");
    run("project.new");
    start();
    app->takeEvents();
    backend.failStarts(1);
    SUBCASE("opened") {
        auto opened = run("project.open", json::Value::object({{"path", file}}));
        REQUIRE(opened.find("warnings"));
        CHECK(json::writeCompact(opened["warnings"]).find("audio could not start") !=
              std::string::npos);
        CHECK(app->projectPath() == std::filesystem::path(file));
        CHECK(app->head().tracks.size() == 2);
        CHECK_FALSE(app->projectUnsaved());
    }
    SUBCASE("new") {
        run("project.new");
        CHECK(app->projectPath().empty());
    }
    CHECK_FALSE(app->engine());
    CHECK_FALSE(app->backend());
    bool reported = false, changed = false;
    for (const auto& [topic, payload] : app->takeEvents()) {
        changed = changed || topic == "session.changed";
        if (topic == "engine.error")
            reported =
                json::writeCompact(payload).find("audio could not start") != std::string::npos;
    }
    CHECK(reported);
    CHECK(changed);
    start();  // and the device can be started again
    CHECK(app->engineStatus().running);
}

TEST_CASE_FIXTURE(HostRig, "plug-in outputs one project dropped are not the next one's") {
    run("track.add", R"({"name":"Edge"})");
    run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.edge"})");
    start();
    // It emits 900 output events a block, more than the engine carries.
    REQUIRE(
        app->instanceOf({model::Kind::Fx, 1})->loadState(std::array<std::uint8_t, 4>{13, 0, 0, 0}));
    REQUIRE(app->transport().play());
    for (int i = 0; i < 4; ++i) {
        backend.run(2);
        app->tick();
    }
    REQUIRE(app->engineStatus().dropped > 0);
    run("project.new");
    REQUIRE(app->engine());
    CHECK(app->engineStatus().dropped == 0);
}

TEST_CASE_FIXTURE(HostRig, "a changed device is started again where the transport stood") {
    start();
    run("transport.seek", R"({"seconds":3})");
    run("transport.loop", R"({"start_bar": 2, "end_bar": 3})");
    backend.run(1);
    app->tick();
    std::array woken{WaitItem{app->serviceWaitable(), kWaitRead}};
    backend.requestRestart("the rate changed");
    CHECK(waitFor(woken, 60'000) == 1);
    app->takeEvents();
    app->tick();
    CHECK_FALSE(app->engine());
    CHECK(app->nextServiceDelayMs() == 0);
    const auto announced = events("engine.restarting");
    REQUIRE(announced.size() == 1);
    CHECK(announced[0].find("reason")->asString() == "the rate changed");

    SUBCASE("in the same project") {
        app->tick();
        REQUIRE(app->engine());
        CHECK(app->engine()->transport().seconds == doctest::Approx(3));
    }
    SUBCASE("on the same beat in a tempo set meanwhile") {
        run("tempo.set", R"({"points": [{"beat": 0, "bpm": 60}]})");
        app->tick();
        REQUIRE(app->engine());
        CHECK(app->engine()->transport().seconds == doctest::Approx(6));
        CHECK(app->engine()->loop().start == 4 * 48000);
    }
    SUBCASE("at the start of a project opened meanwhile") {
        run("project.new");
        CHECK_FALSE(app->engine());
        app->tick();
        REQUIRE(app->engine());
        CHECK(app->engine()->transport().seconds == 0);
    }
    SUBCASE("unless it is stopped meanwhile") {
        app->stopEngine();
        app->tick();
        CHECK_FALSE(app->engine());
        CHECK_FALSE(app->nextServiceDelayMs());
    }
    CHECK(events("engine.error").empty());
}

TEST_CASE_FIXTURE(HostRig,
                  "a device that stays away is tried more and more seldom, then given up") {
    start();
    backend.requestRestart("the device went away");
    app->tick();
    backend.failStarts(1000);
    app->takeEvents();
    std::vector<std::uint64_t> waits;
    std::uint64_t now = 1'000'000;
    for (int i = 0; i < 20; ++i) {
        app->tick();
        const auto next = app->nextServiceDelayMs();
        if (!next) break;
        waits.push_back(*next);
        app->setFixedClock(now += *next);
    }
    CHECK(waits == std::vector<std::uint64_t>{250, 500, 1000, 2000, 4000, 4000, 4000, 4000, 4000,
                                              4000, 2250});
    CHECK(now == 1'030'000);
    const auto errors = events("engine.error");
    REQUIRE(errors.size() == 1);
    CHECK(errors[0].find("reason")->asString() == "the device went away");
    CHECK_FALSE(errors[0].find("error")->asString().empty());
    CHECK_FALSE(app->engine());
    backend.failStarts(0);
    start();
    CHECK(app->engineStatus().running);
}

TEST_CASE_FIXTURE(HostRig, "the count of published plans never repeats a value across engines") {
    std::uint64_t last = app->engineHost().plansPublished();
    for (int i = 0; i < 3; ++i) {
        start();
        CHECK(app->engineHost().plansPublished() > last);
        last = app->engineHost().plansPublished();
        app->stopEngine();
        CHECK(app->engineHost().plansPublished() > last);
        last = app->engineHost().plansPublished();
    }
}

TEST_CASE_FIXTURE(
    AppRig,
    "transport round trips through a paced device (their milliseconds are printed, not asserted)") {
    // A transport command waits for the audio thread to act on it (Engine::awaitTransport polls
    // with supple::sleepFor). On Windows a plain sleep there would end on the 15.6 ms system
    // tick; the numbers go to the log for a CI run to read, and nothing here decides by them.
    run("track.add", R"({"name":"A"})");
    DummyBackend backend({.mode = DummyBackend::Mode::Thread, .paced = true});
    REQUIRE(app->startEngine(backend, {.sampleRate = 48000, .blockSize = 128},
                             {.anticipative = false}));
    // Twice, so one Windows run shows before and after: with the high-resolution timer, then with
    // it switched off (the ordinary sleep, as before the helper). The switch is process-wide, so
    // it covers the dummy device's pacing thread as well.
    struct RestoreSleep {
        ~RestoreSleep() { setHighResolutionSleepEnabledForTests(true); }
    } restoreSleep;
    for (const bool highResolution : {true, false}) {
        setHighResolutionSleepEnabledForTests(highResolution);
        std::string times;
        for (int i = 0; i < 5; ++i) {
            for (const char* command : {"transport.play", "transport.stop"}) {
                const auto start = std::chrono::steady_clock::now();
                auto reply = run(command, "{}");
                const double ms = std::chrono::duration<double, std::milli>(
                                      std::chrono::steady_clock::now() - start)
                                      .count();
                CHECK(reply["playing"].asBool() == (command[10] == 'p'));
                char text[32];
                std::snprintf(text, sizeof text, " %s %.1f", command + 10, ms);
                times += text;
            }
        }
        const std::string label =
            highResolution ? "high-resolution timer on" : "high-resolution timer off";
        MESSAGE("transport round trips in ms, " << label << " (period 2.7 ms):" << times);
    }
    app->stopEngine();
}

// JACK only: it drives the JACK backend through the stand-in libjack (Linux).
#if defined(SUPPLE_TEST_JACK)
TEST_CASE("an LLM plays the song in real time over the bus (a stand-in libjack)") {
    FakeJack& fake = fakeJack();
    fake.reset(1024);
    Root root;
    EngineRegistry registry;
    AppOptions o;
    o.workdir = root.path;
    o.pluginPath = {kFixture};
    o.jackLibrary = FakeJack::kPath;
    auto app = createApp(o, model::Project::linear());
    cmd::Dispatcher d(registry, *app);
    auto call = [&](std::string command, std::string_view args) {
        return requireValue(d.execute({std::move(command), j(args), kTest}));
    };
    call("batch", R"({"steps": [
        {"command": "track.add", "args": {"name": "Bass"}, "as": "bass"},
        {"command": "fx.add", "args": {"track": "${bass.track}", "plugin": "Test Sine"}},
        {"command": "item.add", "args": {"track": "${bass.track}", "bar": 1,
                                          "notation": "voice bass; 1: A2:w | D3:w"}}]})");

    auto status = call("engine.start", "{}");  // jack by default
    CHECK(status["backend"].asString() == "jack");
    CHECK(status["period"].asInt() == 1024);
    CHECK(status["device_latency"].asInt() == 512);
    CHECK(call("transport.play", "{}")["playing"].asBool());
    for (int i = 0; i < 5000 && fake.outputPeak("") <= 0.01f; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK(fake.outputPeak("") > 0.01f);
    CHECK(call("transport.get", "{}")["sample"].asInt() > 0);

    call("track.set", R"({"track": "tr_1", "volume_db": -6})");  // a new plan while playing
    fake.xrun();
    status = call("engine.status", "{}");
    CHECK(status["xruns"].asInt() == 1);
    CHECK(status["process_errors"].asInt() == 0);
    CHECK_FALSE(status["restart_needed"].asBool());

    auto t = call("transport.stop", "{}");  // back to where play started
    CHECK_FALSE(t["playing"].asBool());
    CHECK(t["sample"].asInt() == 0);
    call("engine.stop", "{}");
    CHECK_FALSE(call("engine.status", "{}")["running"].asBool());
    CHECK(fake.open() == 0);

    // A device at another rate than the project: the engine runs at the device's.
    fake.setRate(44100);
    auto other = call("engine.start", "{}");
    CHECK(other["sample_rate"].asDouble() == 44100.0);
    CHECK(std::string(fake.rateEnv()).empty());  // no rate given: nothing asked of the graph
    call("engine.stop", "{}");
    CHECK(fake.open() == 0);

    // A rate given is asked of the graph; force_graph holds it and the block.
    call("engine.start", R"({"rate": 96000, "block": 128, "force_graph": true})");
    CHECK(std::string(fake.rateEnv()) == "1/96000");
    CHECK(std::string(fake.propsEnv()) == "{ node.force-quantum=128 node.force-rate=96000 }");
    call("engine.stop", "{}");
    fake.reset();
}

TEST_CASE("every input of a large console feeds a track") {
    FakeJack& fake = fakeJack();
    fake.reset(1024);
    fake.capturePorts(48);
    Root root;
    EngineRegistry registry;
    AppOptions o;
    o.workdir = root.path;
    o.jackLibrary = FakeJack::kPath;
    auto app = createApp(o, model::Project::linear());
    cmd::Dispatcher d(registry, *app);
    auto call = [&](std::string command, std::string_view args) {
        return requireValue(d.execute({std::move(command), j(args), kTest}));
    };
    call("track.add", R"({"name": "Talkback"})");
    call("track.set", R"({"track": "tr_1", "armed": true, "record_input": [48], "monitor": "on"})");
    call("engine.start", R"({"backend": "jack"})");
    CHECK(call("engine.inputs", "{}")["audio"].asArray().size() == 48);

    // Only what the console sends on 48 is heard on the track.
    const auto peak = [&](int port) {
        fake.inputPort(port);
        fake.setInput(0.5f);
        const auto from = fake.cycles();
        while (fake.cycles() < from + 200)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return fake.outputPeak("");
    };
    CHECK(peak(47) < 1e-4f);
    CHECK(peak(48) > 0.1f);
    call("engine.stop", "{}");

    // From a device with more, the engine opens as many as it takes.
    fake.capturePorts(100);
    call("engine.start", R"({"backend": "jack"})");
    CHECK(call("engine.inputs", "{}")["audio"].asArray().size() == model::kMaxDeviceInputs);
    call("engine.stop", "{}");
    fake.reset();
}

TEST_CASE("the tick restarts the engine after a device change, then gives up and reports") {
    FakeJack& fake = fakeJack();
    fake.reset(1024);
    Root root;
    EngineRegistry registry;
    AppOptions o;
    o.workdir = root.path;
    o.pluginPath = {kFixture};
    o.jackLibrary = FakeJack::kPath;
    auto app = createApp(o, model::Project::linear());
    app->setFixedClock(1'000'000);
    cmd::Dispatcher d(registry, *app);
    auto call = [&](std::string command, std::string_view args) {
        return requireValue(d.execute({std::move(command), j(args), kTest}));
    };
    call("batch", R"({"steps": [
        {"command": "track.add", "args": {"name": "Bass"}, "as": "bass"},
        {"command": "item.add", "args": {"track": "${bass.track}", "bar": 1,
                                         "notation": "voice bass; 1: A2:w | D3:w"}}]})");
    app->takeEvents();
    call("engine.start", R"({"backend": "jack", "block": 256})");
    call("transport.seek", R"({"seconds": 1.0})");

    // The device changes rate: the tick stops the engine, announces it, and
    // starts it again at the new rate, stopped, at the same position.
    fake.setRate(44100);
    app->tick();
    bool announced = false;
    for (auto& [topic, payload] : app->takeEvents())
        if (topic == "engine.restarting") {
            announced = true;
            CHECK(payload.find("reason")->asString().find("rate") != std::string::npos);
        }
    CHECK(announced);
    CHECK_FALSE(call("engine.status", "{}")["running"].asBool());
    CHECK(app->nextServiceDelayMs() == 0);
    app->tick();  // the retry fires at once (backoff starts at zero)
    auto status = call("engine.status", "{}");
    REQUIRE(status["running"].asBool());
    CHECK(status["sample_rate"].asDouble() == 44100.0);
    // The meter rings report their drops; a quiet engine drops nothing.
    REQUIRE(status.find("meter_drops") != nullptr);
    CHECK(status["meter_drops"]["renderer"].asInt() == 0);
    CHECK(status["meter_drops"]["callback"].asInt() == 0);
    auto t = call("transport.get", "{}");
    CHECK_FALSE(t["playing"].asBool());
    CHECK(t["seconds"].asDouble() == doctest::Approx(1.0).epsilon(0.2));

    // The server goes away and no reopen succeeds: after 30 s the tick gives
    // up and reports engine.error.
    fake.shutdown();
    app->tick();
    fake.failOpen(1);
    app->tick();
    CHECK(app->nextServiceDelayMs() == 250);
    fake.failOpen(1);
    app->setFixedClock(1'029'999);
    app->tick();
    CHECK(app->nextServiceDelayMs() == 1);  // give-up precedes the next retry
    app->setFixedClock(1'031'000);
    app->tick();
    bool reported = false;
    for (auto& [topic, payload] : app->takeEvents())
        if (topic == "engine.error" && payload.isObject()) {
            reported = true;
            CHECK(payload["error"].asString().find("JACK") != std::string::npos);
        }
    CHECK(reported);
    CHECK_FALSE(call("engine.status", "{}")["running"].asBool());
    app->tick();  // it stays given up, it does not retry forever
    app->setFixedClock(1'100'000);
    app->tick();
    CHECK_FALSE(call("engine.status", "{}")["running"].asBool());
    fake.reset();
}

TEST_CASE("device recovery preserves an Automatic thread preference on a supplied backend") {
    FakeJack& fake = fakeJack();
    fake.reset(1024);
    Root root;
    auto app = makeApp(root.path);
    JackBackend backend({.library = FakeJack::kPath});
    app->setFixedClock(1'000'000);
    REQUIRE(app->engineHost().setAudioThreadLimit(2));
    REQUIRE(app->startEngine(backend, {}));
    CHECK(app->engine()->options().workers == 1);
    REQUIRE(app->engineHost().setAudioThreadLimit(4));
    fake.setRate(44100);
    app->tick();
    CHECK_FALSE(app->engine());
    app->tick();
    REQUIRE(app->engine());
    CHECK(app->engine()->options().workers == 3);
    app->stopEngine();
    fake.reset();
}
#endif

TEST_CASE("a device that goes before the engine stops it, and is not started on again") {
    for (const auto mode : {DummyBackend::Mode::Manual, DummyBackend::Mode::Thread})
        for (const bool anticipative : {false, true}) {
            CAPTURE(anticipative);
            AppRig rig;
            rig.app->setFixedClock(1'000'000);
            rig.run("track.add", R"({"name":"Bass"})");
            {
                DummyBackend backend({.mode = mode, .paced = true});
                REQUIRE(rig.app->startEngine(backend, {}, {.anticipative = anticipative}));
                rig.run("transport.play");
                if (mode == DummyBackend::Mode::Manual) backend.run(4);
            }
            CHECK_FALSE(rig.app->engine());
            CHECK_FALSE(rig.app->backend());
            {
                // One that is to be started again, for its device changed.
                DummyBackend backend({.mode = mode, .paced = true});
                REQUIRE(rig.app->startEngine(backend, {}, {.anticipative = anticipative}));
                backend.failStarts(1);
                backend.requestRestart("the device changed");
                rig.app->tick();
                CHECK_FALSE(rig.app->engine());
            }
            rig.app->setFixedClock(1'001'000);
            rig.app->tick();
            CHECK_FALSE(rig.app->engine());
        }
}

TEST_CASE("audio thread preference applies at next start and explicit options win") {
    Root root;
    auto app = makeApp(root.path);
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    REQUIRE(app->engineHost().setAudioThreadLimit(2));
    REQUIRE(app->startEngine(backend, {}));
    CHECK(app->engine()->options().workers == 1);
    CHECK(app->engine()->options().hybridScheduling);
    app->engineHost().setHybridScheduling(false);
    CHECK(app->engine()->options().hybridScheduling);
    REQUIRE(app->engineHost().setAudioThreadLimit(8));
    CHECK(app->engine()->options().workers == 1);  // no mid-job resize
    auto invalid = app->engineHost().setAudioThreadLimit(65);
    REQUIRE_FALSE(invalid);
    CHECK(invalid.error().path == "/audio_threads");
    CHECK_FALSE(invalid.error().hint.empty());
    CHECK(app->engineHost().audioThreadLimit() == 8);
    REQUIRE(app->newProject(model::Project::linear()));  // this restarts the engine too
    CHECK(app->engine()->options().workers == 7);
    CHECK_FALSE(app->engine()->options().hybridScheduling);
    app->engineHost().setHybridScheduling(true);
    app->stopEngine();
    REQUIRE(app->startEngine(backend, {}));
    CHECK(app->engine()->options().workers == 7);
    CHECK(app->engine()->options().hybridScheduling);
    app->stopEngine();
    REQUIRE(app->startEngine(backend, {}, {.workers = 0, .hybridScheduling = false}));
    CHECK(app->engine()->options().workers == 0);
    CHECK_FALSE(app->engine()->options().hybridScheduling);
    CHECK(app->engineStatus().liveHelpers == 0);
    REQUIRE(app->newProject(model::Project::linear()));
    CHECK(app->engine()->options().workers == 0);
    CHECK(app->engineStatus().liveHelpers == 0);  // explicit stays explicit
    CHECK_FALSE(app->engine()->options().hybridScheduling);
    app->stopEngine();
    REQUIRE(app->engineHost().setAudioThreadLimit(0));
    REQUIRE(app->startEngine(backend, {}));
    CHECK(app->engine()->options().workers == -1);
    app->stopEngine();
    // engine.start (including the GUI's startup) uses the same app default.
    REQUIRE(app->engineHost().setAudioThreadLimit(1));
    EngineRegistry registry;
    cmd::Dispatcher bus(registry, *app);
    REQUIRE(bus.execute({"engine.start", j(R"({"backend":"dummy"})"), kTest}));
    CHECK(app->engine()->options().workers == 0);
    CHECK(app->engineStatus().liveHelpers == 0);
    REQUIRE(bus.execute({"engine.stop", j("{}"), kTest}));
    // A headless caller can opt out for one start, including automatic
    // device recovery. A command cannot override a user's opt-out.
    REQUIRE(bus.execute(
        {"engine.start", j(R"({"backend":"dummy","hybrid_scheduling":false})"), kTest}));
    CHECK_FALSE(app->engine()->options().hybridScheduling);
    REQUIRE(app->newProject(model::Project::linear()));
    CHECK_FALSE(app->engine()->options().hybridScheduling);
    REQUIRE(bus.execute({"engine.stop", j("{}"), kTest}));
    REQUIRE(bus.execute({"engine.start", j(R"({"backend":"dummy"})"), kTest}));
    CHECK(app->engine()->options().hybridScheduling);
    REQUIRE(bus.execute({"engine.stop", j("{}"), kTest}));
    app->engineHost().setHybridScheduling(false);
    REQUIRE(
        bus.execute({"engine.start", j(R"({"backend":"dummy","hybrid_scheduling":true})"), kTest}));
    CHECK_FALSE(app->engine()->options().hybridScheduling);
    REQUIRE(bus.execute({"engine.stop", j("{}"), kTest}));
}

TEST_CASE("failed initial load rolls back a supplied backend and permits another start") {
    Root root;
    auto app = makeApp(root.path);
    const auto good = app->head();
    auto bad = good;
    bad.version = app->versions().nextVersion();
    // Inject an invalid graph below the model boundary to force an initial-load error.
    model::IdMap<model::Route>::Builder routes(bad.routes);
    model::Route route;
    route.from.track = model::Id{model::Kind::Track, 0};
    route.to.track = route.from.track;
    const model::Id id{model::Kind::Route, 1};
    routes.put(id, bad.version, std::make_shared<const model::Route>(route));
    bad.routes = routes.build();
    REQUIRE(app->history().store().commit(std::move(bad), {}, {}, {}));
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    const auto failed = app->startEngine(backend, {}, {.anticipative = false});
    REQUIRE_FALSE(failed);
    CHECK(failed.error().code == "engine.cycle");
    CHECK_FALSE(app->engine());
    CHECK_FALSE(app->backend());
    CHECK_FALSE(app->engineStatus().running);
    auto repaired = good;
    repaired.version = app->versions().nextVersion();
    REQUIRE(app->history().store().commit(std::move(repaired), {}, {}, {}));
    REQUIRE(app->startEngine(backend, {}, {.anticipative = false}));
    CHECK(app->engineStatus().running);
    app->stopEngine();
}

TEST_CASE_FIXTURE(AppRig, "engine.inputs: the record inputs while running, empty while stopped") {
    auto stopped = requireValue(d.execute({"engine.inputs", j("{}"), kTest}));
    CHECK_FALSE(stopped.find("running")->asBool());
    CHECK(stopped.find("audio")->size() == 0);
    run("engine.start", R"({"backend":"dummy"})");
    auto inputs = requireValue(d.execute({"engine.inputs", j("{}"), kTest}));
    CHECK(inputs.find("backend")->asString() == "dummy");
    REQUIRE(inputs.find("audio")->size() == 2);
    CHECK(inputs.find("audio")->at(1).find("channel")->asInt() == 2);
    run("engine.stop");
}

// Off Linux the app has no process-wide memory lock or CPU idle-latency
// request (runtime_protection.cpp's #else operations): a preference carried
// over from Linux, applied at start or toggled, fails with an error that says
// so and how to fix it, and holds nothing. Linux's own are test_runtime_protection's.
#if !defined(__linux__)
TEST_CASE("off Linux, memory locking and the CPU idle request refuse with a Linux-only hint") {
    Root root;
    auto app = makeApp(root.path / "work");
    REQUIRE(app);
    REQUIRE(app->startEngine("dummy", 256));
    const auto locked = app->engineHost().setMemoryLock(true);
    REQUIRE_FALSE(locked);
    CHECK(locked.error().code == "engine.memory_lock");
    CHECK(locked.error().path == "/lock_memory");
    CHECK(locked.error().hint.find("Linux-only") != std::string::npos);
    CHECK(app->engineHost().memoryLock().requested);  // the intent is kept, as on Linux
    CHECK_FALSE(app->engineHost().memoryLock().active);
    const auto idle = app->engineHost().setPreventDeepIdle(true);
    REQUIRE_FALSE(idle);
    CHECK(idle.error().code == "engine.cpu_idle_latency");
    CHECK(idle.error().path == "/prevent_deep_idle");
    CHECK(idle.error().hint.find("Linux-only") != std::string::npos);
    CHECK_FALSE(app->engineHost().cpuIdleLatency().active);
    // Turning them off again is no error.
    CHECK(app->engineHost().setMemoryLock(false));
    CHECK(app->engineHost().setPreventDeepIdle(false));
    app->stopEngine();
}
#endif
