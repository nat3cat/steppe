// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The clip launcher's players under a master playrate (ADR-0097): split from
// test_clip_player.cpp so each is a ctest entry inside its time limit. The
// capture-commit cases that run long live are in
// test_clip_player_rate_commit.cpp, _armed.cpp, _chain.cpp and _wrap.cpp.
#include <supple/test/result.h>
#include <thread>

#include "launcher/clip_player_support.h"
#include "supple/product.h"

using namespace supple;
using namespace supple::engine;
using namespace clip_player_test;

namespace {
// Why launching `id` would be refused, out of EngineApp::launchRefusals().
std::optional<Error> refusalOf(const std::map<model::Id, Error>& refused, model::Id id) {
    const auto it = refused.find(id);
    return it == refused.end() ? std::nullopt : std::optional<Error>(it->second);
}
}  // namespace

TEST_CASE(
    "an audio clip launches while the master playrate keeps the pitch, one with take FX too") {
    // Launched audio reads through a stretch converter warmed up before its
    // switch; a clip read through its take chain too, the converter before
    // the chain.
    Project p;
    twoTracks(p);
    p.run("scene.add", "{}");  // sc_3
    auto args = j(R"({"track": "tr_2", "scene": "sc_2"})");
    args["audio_file"] = p.ramp("chained.wav", 48000).string();
    const std::string chained = p.runArgs("clip.add", args)["clip"].asString();
    auto fx = j(R"({"plugin": "com.suppleaudio.test.gain"})");
    fx["take"] = takeOf(p, chained.c_str());
    p.runArgs("fx.add", fx);
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    REQUIRE(p.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 128}, kInCallback));
    p.run("transport.playrate.set", R"({"rate": 0.5, "preserve_pitch": true})");
    REQUIRE(p.app->engine()->awaitPlan());
    CHECK(p.bus->execute({"launch.clip", j(R"({"clip": "cl_2"})"), kOrigin}));
    backend.run(40);  // (it started the transport: playing, the clock reads)
    CHECK(p.bus->execute({"launch.clip", j(R"({"clip": "cl_1"})"), kOrigin}));
    auto launch = json::Value::object({{"clip", chained}});
    auto r = p.bus->execute({"launch.clip", launch, kOrigin});
    CHECK(r);
    p.app->stopEngine();
}

TEST_CASE("a looped replay is refused under a master playrate") {
    // The replay wraps as the live executors do only on the unity path.
    Project p;
    twoTracks(p);
    p.run("transport.playrate.set", R"({"rate": 0.5})");
    InstancePool pool = makePool();
    OfflineSettings settings;
    settings.endSeconds = 2.0;
    settings.projectDir = p.app->projectDir();
    settings.loop = std::pair{0.5, 1.5};
    auto r = requireError(renderOffline(p.app->head(), pool, settings));
    CHECK(r.code == "render.loop");
    settings.applyMasterPlayrate = false;  // the unity path loops
    CHECK(renderOffline(p.app->head(), pool, settings));
}

// --- Launches under a master playrate ---

TEST_CASE("launches under a master playrate play as the offline replay, in both executors" *
          doctest::description("rt")) {
    // twoTracks' scene launch, then tr_1 back to the arrangement and tr_2
    // stopped, under a constant 0.75 and under an envelope. At 0.75 bar 2
    // (song 96000) is heard at running frame 128000, bar 3 at 256000.
    for (const bool envelope : {false, true}) {
        Project p;
        twoTracks(p);
        underRate(p, envelope);
        const model::Session s = p.app->head();
        // What is compared (300000 frames, past the last switch at 256000)
        // and room for the output latency: no more is played.
        const std::int64_t frames = 300000 + 16384;
        Replays replays;
        for (const std::uint32_t block : {128u, 512u})
            for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
                // Both block sizes under the constant rate; the envelope, whose
                // trajectory is what it adds, at one.
                if (envelope && block != 128) continue;
                INFO("envelope " << envelope << ", block " << block << ", anticipative "
                                 << options.anticipative);
                LaunchRequest stop = backTo("tr_2");
                stop.action = LaunchLogEntry::Action::Stop;
                const std::vector<Step> steps{
                    {20, {request("tr_1", "cl_1"), request("tr_2", "cl_2")}},
                    {(128000 + 4000) / block, {backTo("tr_1"), stop}}};
                const Live live = playLive(s, p.app->projectDir(), options, block, frames, steps);
                REQUIRE(live.log.size() == 4);
                CHECK(live.log[0].anchorSample == 96000);  // bar 2
                CHECK(live.log[1].anchorSample == 96000);  // one target for the scene
                CHECK(live.log[2].anchorSample == 192000);
                if (!envelope) {
                    CHECK(live.log[0].runningFrame == 128000);
                    CHECK(live.log[2].runningFrame == 256000);
                }
                liveIsReplay(s, p.app->projectDir(), live, 5.0, 300000, replays);
            }
    }
}

TEST_CASE("the launcher's refusals answer as launch.clip and launch.scene do, and say when") {
    // EngineApp::launchRefusals() runs the commands' own checks without
    // launching; launchRefusalGeneration() moves whenever its answers can
    // change. twoTracks: cl_1 (MIDI, tr_1) and
    // cl_2 (audio, tr_2) in sc_1; a take-FX audio clip on tr_2 in sc_2.
    Project p;
    twoTracks(p);
    auto args = j(R"({"track": "tr_2", "scene": "sc_2"})");
    args["audio_file"] = p.ramp("chained.wav", 48000).string();
    const std::string chained = p.runArgs("clip.add", args)["clip"].asString();
    auto fx = j(R"({"plugin": "com.suppleaudio.test.gain"})");
    fx["take"] = takeOf(p, chained.c_str());
    p.runArgs("fx.add", fx);
    const model::Id midi = id("cl_1"), audio = id("cl_2"), take = id(chained.c_str());
    auto moved = [&, last = p.app->launchRefusalGeneration()]() mutable {
        const std::uint64_t now = p.app->launchRefusalGeneration();
        return std::exchange(last, now) != now;
    };
    const auto code = [](const std::optional<Error>& e) { return e ? e->code : std::string(); };
    const auto refusedBy = [&](const char* command, json::Value a) {
        auto r = p.bus->execute({command, std::move(a), kOrigin});
        return r ? Error("", "", "", "") : r.error();
    };
    auto launchTake = json::Value::object({{"clip", chained}});
    // No engine: nothing refused (a press answers engine.stopped).
    CHECK_FALSE(refusalOf(p.app->launchRefusals().clips, take));
    CHECK_FALSE(refusalOf(p.app->launchRefusals().scenes, id("sc_2")));
    CHECK_FALSE(moved());  // asked twice, nothing changed
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    REQUIRE(p.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 128}, kInCallback));
    CHECK(moved());
    for (const model::Id clip : {midi, audio, take})
        CHECK_FALSE(refusalOf(p.app->launchRefusals().clips, clip));
    // Keeping the pitch: nothing is refused, the take-FX clip either, nor the
    // scene holding it.
    p.run("transport.playrate.set", R"({"rate": 0.5, "preserve_pitch": true})");
    REQUIRE(p.app->engine()->awaitPlan());
    CHECK(moved());
    for (const model::Id clip : {midi, audio, take})
        CHECK_FALSE(refusalOf(p.app->launchRefusals().clips, clip));
    CHECK_FALSE(refusalOf(p.app->launchRefusals().scenes, id("sc_1")));
    CHECK_FALSE(refusalOf(p.app->launchRefusals().scenes, id("sc_2")));
    CHECK_FALSE(moved());
    // Back at 1 (freezing needs it), the plan that follows launches it.
    p.run("transport.playrate.set", R"({"rate": 1, "preserve_pitch": false})");
    REQUIRE(p.app->engine()->awaitPlan());
    CHECK(moved());
    CHECK_FALSE(refusalOf(p.app->launchRefusals().clips, take));
    CHECK_FALSE(refusalOf(p.app->launchRefusals().scenes, id("sc_2")));
    // An edit on its way: a clip with new audio waits for its
    // preparation before the engine loads it. The pane answers from the
    // commands' session, as the press does: the running plan lacks the clip.
    p.run("scene.add", "{}");  // sc_3, away from the scenes checked below
    auto added = j(R"({"track": "tr_1", "scene": "sc_3"})");
    added["audio_file"] = p.ramp("pending.wav", 24000).string();
    const std::string fresh = p.runArgs("clip.add", added)["clip"].asString();
    REQUIRE(p.app->preparingAudio());  // the load waits for it
    CHECK(moved());
    auto pressFresh = json::Value::object({{"clip", fresh}});
    const Error pending = refusedBy("launch.clip", pressFresh);
    CHECK(pending.code == "launch.clip");
    const auto onItsWay = refusalOf(p.app->launchRefusals().clips, id(fresh.c_str()));
    CHECK(code(onItsWay) == pending.code);
    CHECK((onItsWay ? onItsWay->message : "") == pending.message);
    CHECK((onItsWay ? onItsWay->hint : "") == pending.hint);
    CHECK((onItsWay ? onItsWay->path : "") == pending.path);
    // Prepared and loaded (the app's tick), it launches.
    for (int i = 0; p.app->preparingAudio(); ++i) {
        REQUIRE(i < 100'000);
        p.app->tick();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(moved());
    CHECK_FALSE(refusalOf(p.app->launchRefusals().clips, id(fresh.c_str())));
    // A frozen track: track.frozen, from the edit on (before its plan); a
    // scene left with nothing to play answers launch.scene, as the command.
    p.run("track.freeze", R"({"track": "tr_2"})");
    CHECK(moved());
    CHECK(code(refusalOf(p.app->launchRefusals().clips, audio)) == "track.frozen");
    CHECK(code(refusalOf(p.app->launchRefusals().clips, take)) == "track.frozen");
    const auto frozen = refusalOf(p.app->launchRefusals().clips, audio);
    const Error frozenPressed = refusedBy("launch.clip", j(R"({"clip": "cl_2"})"));
    CHECK(frozenPressed.code == "track.frozen");
    CHECK(frozenPressed.path == (frozen ? frozen->path : ""));
    const auto empty = refusalOf(p.app->launchRefusals().scenes, id("sc_2"));
    const Error emptyPressed = refusedBy("launch.scene", j(R"({"scene": "sc_2"})"));
    CHECK(code(empty) == "launch.scene");
    CHECK(emptyPressed.code == "launch.scene");
    CHECK(emptyPressed.message == (empty ? empty->message : ""));
    CHECK(emptyPressed.path == (empty ? empty->path : ""));
    CHECK_FALSE(refusalOf(p.app->launchRefusals().scenes, id("sc_1")));  // cl_1 plays
    // An undo is a version too: the freeze undone, then redone.
    p.run("history.undo", "{}");
    CHECK(moved());
    CHECK(code(refusalOf(p.app->launchRefusals().clips, audio)) != "track.frozen");
    p.run("history.redo", "{}");
    CHECK(moved());
    CHECK(code(refusalOf(p.app->launchRefusals().clips, audio)) == "track.frozen");
    // Stopped: a frozen track's clip is still refused (launch.clip's check
    // comes before the engine's); nothing else is.
    p.app->stopEngine();
    CHECK(moved());
    CHECK(code(refusalOf(p.app->launchRefusals().clips, audio)) == "track.frozen");
    CHECK(refusedBy("launch.clip", j(R"({"clip": "cl_2"})")).code == "track.frozen");
    CHECK_FALSE(refusalOf(p.app->launchRefusals().clips, midi));
    CHECK_FALSE(refusalOf(p.app->launchRefusals().scenes, id("sc_2")));
    // A new engine counts its plans from 0: the generation still never repeats.
    std::uint64_t before = p.app->launchRefusalGeneration();
    REQUIRE(p.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 128}, kInCallback));
    CHECK(p.app->launchRefusalGeneration() > before);
    // A project opened moves it too.
    auto save = json::Value::object(
        {{"path", (p.root / ("refusals." + std::string(product::kSlug))).string()}});
    p.runArgs("project.save", save);
    p.runArgs("project.open", save);
    CHECK(moved());
    p.app->stopEngine();  // before its backend goes, declared after the project
}

TEST_CASE("a launch under a master playrate switches where the song reaches its boundary") {
    // The anchor is the first frame whose song position reaches the bar:
    // on the rate timeline the frame before is short of it. And it moves
    // with a scalar edit made while it waits.
    Project p;
    twoTracks(p);
    p.run("transport.playrate.set", R"({"rate": 0.6, "preserve_pitch": false})");
    const model::Session s = p.app->head();
    const std::int64_t frames = 48000 * 5;
    // 0.6: bar 2 (song 96000) at device 160000 exactly.
    const Live plain = playLive(s, p.app->projectDir(), kInCallback, 128, frames,
                                {{20, {request("tr_1", "cl_1")}}});
    REQUIRE(plain.log.size() == 1);
    CHECK(plain.log[0].anchorSample == 96000);
    CHECK(plain.log[0].runningFrame == 160000);
    // A scalar edit to 1.2 well before then: the launch is placed again on
    // the new trajectory, still on bar 2, much earlier.
    p.run("transport.playrate.set", R"({"rate": 1.2, "preserve_pitch": false})");
    const model::Session faster = p.app->head();
    const Live edited = playLive(s, p.app->projectDir(), kInCallback, 128, frames,
                                 {{20, {request("tr_1", "cl_1")}},
                                  {200, {}, {}, &faster},
                                  {210, {}}});  // (a service, which places it again)
    REQUIRE(edited.log.size() == 1);
    CHECK(edited.log[0].anchorSample == 96000);
    CHECK(edited.log[0].runningFrame < 140000);
    CHECK(edited.log[0].runningFrame > 200 * 128);
}

TEST_CASE("a launch made while stopped under a new playrate starts at the play start" *
          doctest::description("rt")) {
    // The engine runs, the transport is stopped: a playrate is set and then a
    // scene launched. It targets the play start whatever the rate (as at 1.0),
    // and after a count-in too. With the pitch kept, tr_2's audio clip has no
    // frames before the play start to warm its converter in: it starts there
    // cold, on time.
    struct Run {
        double rate;
        bool countIn, preserve;
    };
    for (const auto [rate, countIn, preserve] : {Run{1.25, false, false},
                                                 {0.8, false, false},
                                                 {1.25, true, false},
                                                 {0.8, false, true},
                                                 {1.25, true, true}})
        for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
            INFO("rate " << rate << ", count-in " << countIn << ", preserve " << preserve
                         << ", anticipative " << options.anticipative);
            Project p;
            twoTracks(p);
            const model::Session unity = p.app->head();
            auto set = json::Value::object({{"rate", rate}, {"preserve_pitch", preserve}});
            p.runArgs("transport.playrate.set", set);
            const model::Session rated = p.app->head();
            constexpr std::uint32_t block = 128;
            InstancePool pool = makePool();
            MediaCache media;
            DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = 48000});
            Engine engine(pool, media, options);
            REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = block}));
            REQUIRE(engine.load(unity, p.app->projectDir()));
            const auto run = [&](std::int64_t cycles) {
                if (options.anticipative)
                    runAheadOnState(engine, backend, cycles, block);
                else
                    backend.run(cycles);
                engine.service();
            };
            run(10);
            REQUIRE(engine.load(rated, p.app->projectDir()));  // stopped
            run(10);
            const std::vector<LaunchRequest> scene{request("tr_1", "cl_1"),
                                                   request("tr_2", "cl_2")};
            auto placed = requireValue(engine.launch(scene, model::LaunchQuantize::Bar));
            CHECK(placed.anchorSample == 0);
            run(10);  // still stopped: it stays queued for the play start
            if (countIn)
                engine.playCountIn(4800, 1200, 4);  // the transport is held for 0.1 s
            else
                engine.play();
            run(200);
            const auto log = engine.launchLog();
            REQUIRE(log.size() == 2);
            for (const LaunchLogEntry& e : log) {
                CHECK(e.anchorSample == 0);
                CHECK(e.runningFrame == 0);
            }
            engine.stop();
        }
}

TEST_CASE(
    "a playrate set while stopped is the rate the play starts at, and a capture may start while "
    "the rate glides" *
    doctest::description("rt")) {
    // Played at 1.25, stopped, set to 1.0 and played again. Stopped, nothing
    // is heard: the set rate is the one the play starts at, and the effective
    // rate says so; the edit keeps the plan, as any scalar edit. Stopped
    // means the transport was asked to stop, also before a callback has heard
    // it. A capture runs in song time, so arming while the rate glides is
    // allowed.
    for (const bool atOnce : {false, true})
        for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
            INFO("edit at once " << atOnce << ", anticipative " << options.anticipative);
            Project p;
            twoTracks(p);
            const auto rated = [&](double rate) {
                json::Value set = j(R"({"preserve_pitch": false})");
                set["rate"] = rate;
                p.runArgs("transport.playrate.set", set);
                return p.app->head();
            };
            const model::Session fast = rated(1.25);
            const model::Session unity = rated(1.0);
            constexpr std::uint32_t block = 128;
            InstancePool pool = makePool();
            MediaCache media;
            DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = 48000});
            Engine engine(pool, media, options);
            REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = block}));
            REQUIRE(engine.load(fast, p.app->projectDir()));
            const auto run = [&](std::int64_t cycles) {
                if (options.anticipative)
                    runAheadOnState(engine, backend, cycles, block);
                else
                    backend.run(cycles);
                engine.service();
            };
            engine.play();
            run(400);
            CHECK(engine.effectivePlayrate() == 1.25);
            engine.pause();  // transport.stop: the transport stops and returns to its start
            REQUIRE(engine.prepareSeek(0.0));
            if (!atOnce) run(10);
            const auto generation = engine.planGeneration();
            REQUIRE(engine.load(unity, p.app->projectDir()));
            CHECK(engine.planGeneration() == generation);
            run(10);
            CHECK(engine.effectivePlayrate() == 1.0);  // stopped: what the play starts at
            engine.play();
            run(2);
            CHECK(engine.effectivePlayrate() == 1.0);
            CHECK(engine.captureLaunches(true));
            CHECK(engine.captureLaunches(false));
            // Playing: a change of rate glides, and a capture may start
            // while it does.
            REQUIRE(engine.load(fast, p.app->projectDir()));
            for (int i = 0; i < 2000 && engine.effectivePlayrate() != 1.25; ++i) run(1);
            REQUIRE(engine.effectivePlayrate() == 1.25);
            REQUIRE(engine.load(unity, p.app->projectDir()));
            run(2);
            REQUIRE(engine.effectivePlayrate() != 1.0);
            CHECK(engine.captureLaunches(true));
            CHECK(engine.launchCapturing());
            for (int i = 0; i < 2000 && engine.effectivePlayrate() != 1.0; ++i) run(1);
            CHECK(engine.effectivePlayrate() == 1.0);
            CHECK(engine.launchCapturing());
            engine.stop();
        }
}

TEST_CASE("a launch while a change of the playrate waits is placed on the trajectory to come") {
    // Between a change's preparation and the frame where the executors take it,
    // the song's way to the boundary runs over both plans: the boundary lies
    // before that frame, after it or around it, as the launch is pressed
    // earlier or later. The switch is the first frame on which the song the
    // executors then play has reached the boundary, at the first attempt.
    Project p;
    twoTracks(p);
    const auto session = [&](const char* command, const char* args) {
        p.run(command, args);
        return p.app->head();
    };
    const char* const playrate = "transport.playrate.set";
    const model::Session unity = p.app->head();
    const model::Session tape = session(playrate, R"({"rate": 0.75, "preserve_pitch": false})");
    const model::Session kept = session(playrate, R"({"rate": 0.75, "preserve_pitch": true})");
    const model::Session keptFast = session(playrate, R"({"rate": 1.3, "preserve_pitch": true})");
    const model::Session tapeSlow = session(playrate, R"({"rate": 0.6, "preserve_pitch": false})");
    const model::Session curved = session("env.add", R"({"track": "tr_0", "param": "playrate",
        "points": [{"beat": 0, "value": 1}, {"beat": 8, "value": 0.6}]})");
    struct Case {
        const char* what;
        const model::Session* from;
        std::vector<const model::Session*> changes;
        Loop loop = {};
        bool glide = false;  // the first change is still gliding when the next comes
    };
    const std::vector<Case> cases{
        {"leaving 1.0", &unity, {&tape}},
        {"leaving 1.0, over a loop's wrap", &unity, {&tape}, std::pair{0.0, 0.4}},
        {"an envelope", &tapeSlow, {&curved}},
        {"keep pitch on", &tape, {&kept}},
        {"keep pitch off while the rate glides", &keptFast, {&kept, &tape}, {}, true},
        {"two changes", &unity, {&curved, &kept}},
        {"two changes, the second to tape", &unity, {&kept, &curved}},
    };
    constexpr std::uint32_t block = 128;
    for (const EngineOptions& options : {kInCallback, kAnticipative}) {
        std::int64_t before = 0, after = 0;
        for (const Case& c : cases)
            for (const auto quantize : {model::LaunchQuantize::None, model::LaunchQuantize::Eighth,
                                        model::LaunchQuantize::Bar}) {
                INFO(c.what << ", anticipative " << options.anticipative << ", quantize "
                            << int(quantize));
                for (std::int64_t pressed = 180; pressed < 270; pressed += 15) {
                    INFO("pressed in cycle " << pressed);
                    InstancePool pool = makePool();
                    MediaCache media;
                    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
                    Engine engine(pool, media, options);
                    REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = block}));
                    REQUIRE(engine.load(*c.from, p.app->projectDir()));
                    if (c.loop) engine.setLoop(c.loop->first, c.loop->second, true);
                    engine.play();
                    const auto run = [&](std::int64_t cycles) {
                        if (options.anticipative)
                            runAheadOnState(engine, backend, cycles, block);
                        else
                            backend.run(cycles);
                        engine.service();
                    };
                    run(pressed);
                    std::int64_t cycle = pressed, first = INT64_MIN, hand = INT64_MIN;
                    for (const model::Session* s : c.changes) {
                        const std::int64_t was = preparedHandForTests(engine);
                        REQUIRE(engine.load(*s, p.app->projectDir()));
                        if (c.glide && s == c.changes.front()) {  // the running plan's
                            run(20);
                            cycle += 20;
                            continue;
                        }
                        // A second change is prepared once the first one's sources are
                        // within the lead.
                        for (int k = 0; k < 400 && preparedHandForTests(engine) == was;
                             ++k, ++cycle)
                            run(1);
                        hand = preparedHandForTests(engine);
                        REQUIRE(hand != was);
                        if (s == c.changes.front()) first = hand;
                    }
                    REQUIRE(hand > cycle * block);
                    if (!c.glide) CHECK(first > cycle * block);  // none was heard yet
                    const std::vector<LaunchRequest> scene{request("tr_1", "cl_1"),
                                                           request("tr_2", "cl_2")};
                    const auto placed = engine.launch(scene, quantize);
                    REQUIRE(placed);
                    (placed->stream < hand ? before : after)++;
                    for (; cycle * block <= placed->stream + 1024 && cycle < 3000; cycle += 10)
                        run(10);
                    CHECK(songCountForTests(engine, placed->stream) >= double(placed->songFrame));
                    CHECK(songCountForTests(engine, placed->stream - 1) <
                          double(placed->songFrame));
                    const auto log = engine.launchLog();
                    REQUIRE(log.size() == 2);
                    for (const LaunchLogEntry& e : log) {
                        CHECK(e.anchorSample == placed->anchorSample);
                        CHECK(e.songFrame == placed->songFrame);
                        CHECK(e.epoch == placed->epoch);
                        CHECK(e.runningFrame == placed->stream);
                    }
                    CHECK(engine.anticipationMisses() == 0);
                    engine.stop();
                    CHECK(engine.processErrors() == 0);
                }
            }
        CHECK(before > 0);  // the hand of the last change
        CHECK(after > 0);
    }
}

TEST_CASE("a waiting launch keeps its bar where a change of Keep pitch ends the playrate's glide") {
    // The change goes on from the rate reached to the one asked for at once,
    // so the song comes to the bar elsewhere than the glide would have.
    Project p;
    twoTracks(p);
    const auto session = [&](const char* args) {
        p.run("transport.playrate.set", args);
        return p.app->head();
    };
    const model::Session fast = session(R"({"rate": 1.6, "preserve_pitch": true})");
    const model::Session slow = session(R"({"rate": 0.75, "preserve_pitch": true})");
    const model::Session tape = session(R"({"rate": 0.75, "preserve_pitch": false})");
    for (const EngineOptions& options : {kInCallback, kAnticipative}) {
        INFO("anticipative " << options.anticipative);
        InstancePool pool = makePool();
        MediaCache media;
        DummyBackend backend({.mode = DummyBackend::Mode::Manual});
        Engine engine(pool, media, options);
        REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 128}));
        REQUIRE(engine.load(fast, p.app->projectDir()));
        engine.play();
        const auto run = [&](std::int64_t cycles) {
            if (options.anticipative)
                runAheadOnState(engine, backend, cycles, 128);
            else
                backend.run(cycles);
            engine.service();
        };
        run(200);
        REQUIRE(engine.load(slow, p.app->projectDir()));  // the knob: a glide
        run(20);
        const std::vector<LaunchRequest> one{request("tr_1", "cl_1")};
        const LaunchPlaced placed = requireValue(engine.launch(one, model::LaunchQuantize::Bar));
        REQUIRE(engine.load(tape, p.app->projectDir()));
        for (int k = 0; k < 200 && engine.launchLog().empty(); ++k) run(10);
        const auto log = engine.launchLog();
        REQUIRE(log.size() == 1);
        CHECK(log[0].songFrame == placed.songFrame);
        CHECK(log[0].runningFrame != placed.stream);
        CHECK(songCountForTests(engine, log[0].runningFrame) >= double(log[0].songFrame));
        CHECK(songCountForTests(engine, log[0].runningFrame - 1) < double(log[0].songFrame));
        engine.stop();
    }
}

TEST_CASE("a launch placed while a change of the playrate waits plays as its replay") {
    // The curve keeps 1.0 over the bars before, so the change from the plan at
    // unity plays what the render of the changed project plays there.
    Project p;
    twoTracks(p);
    const model::Session unity = p.app->head();
    p.run("transport.playrate.set", R"({"rate": 1, "preserve_pitch": false})");
    p.run("env.add",
          R"({"track": "tr_0", "param": "playrate", "points": [)"
          R"({"beat": 0, "value": 1}, {"beat": 6, "value": 1}, {"beat": 12, "value": 0.6}]})");
    const model::Session curved = p.app->head();
    constexpr std::uint32_t block = 128;
    for (const EngineOptions& options : {kInCallback, kAnticipative}) {
        INFO("anticipative " << options.anticipative);
        const std::int64_t change = 96000 / block + 40;
        const Live live = playLive(unity, p.app->projectDir(), options, block, 48000 * 6,
                                   {{change, {}, model::LaunchQuantize::Bar, &curved},
                                    {change, {request("tr_1", "cl_1"), request("tr_2", "cl_2")}}});
        REQUIRE(live.log.size() == 2);
        CHECK(live.log[0].anchorSample == 192000);
        CHECK(live.log[0].runningFrame > 192000);
        const auto [worst, first] =
            compare(live.left, live.latency, replay(p, 6.0, live.log, block), 0, 48000 * 6 - 4096);
        INFO(live.report << describe(live.log) << "\nfirst at " << first);
        CHECK(worst == 0.0);
    }
}

TEST_CASE("under a master playrate a switch crossfades over 240 song samples, by song position") {
    // At 0.75 bar 2 (song 96000) is device frame 128000. The crossfade runs
    // over the next 240 song samples (320 device frames, 5 ms over the rate
    // as heard), each frame's share by its song position as a committed
    // item's fade, the arrangement's ramp out and the clip's in, each read
    // through the tape converter.
    Project p;
    auto args = j(R"({"track": "tr_1", "bar": 1})");
    args["audio_file"] = p.ramp("item.wav", 240000).string();
    p.runArgs("item.add", args);
    args = j(R"({"track": "tr_1", "scene": "sc_1"})");
    args["audio_file"] = p.ramp("clip.wav", 48000).string();
    p.runArgs("clip.add", args);
    p.run("transport.playrate.set", R"({"rate": 0.75, "preserve_pitch": false})");
    LaunchLogEntry e = launch(128000, "cl_1");
    e.anchorSample = 96000;
    e.anchorBeat = 4;
    const auto out = p.render(2.5, {e});
    const auto plain = p.render(2.5, {});
    REQUIRE(out.size() > 130000);
    for (std::int64_t d = 120000; d < 128000; d += 97)
        REQUIRE(out[std::size_t(d)] == plain[std::size_t(d)]);
    for (std::int64_t k = 60; k < 320; k += 30) {
        const double x = 0.75 * double(k) / double(kFade);
        const double clip = double(rampAt(static_cast<std::int64_t>(0.75 * double(k))));
        const double want = double(plain[std::size_t(128000 + k)]) * (1 - x) + clip * x;
        REQUIRE_MESSAGE(double(out[std::size_t(128000 + k)]) == doctest::Approx(want).epsilon(0.01),
                        "frame " << 128000 + k);
    }
    // Past it, the clip alone, its phase the song's from the anchor.
    CHECK(double(out[128000 + 400]) == doctest::Approx(double(rampAt(300))).epsilon(0.01));
}

TEST_CASE("under a slow master playrate a launch's first frame plays the note on its anchor") {
    // At 0.25 the frame before a switch can already be past the anchor (an
    // unquantized launch's anchor is the floor's song sample, rounded down):
    // the switch's first frame reaches back to it, so the clip's first note
    // sounds. Song 96000 + 0.5 at device frame 384002.
    Project p;
    twoTracks(p);
    p.run("transport.playrate.set", R"({"rate": 0.25, "preserve_pitch": false})");
    LaunchLogEntry e = launch(384002, "cl_1");
    e.anchorSample = 96000;
    e.anchorBeat = 4;
    const auto out = p.render(2.5, {e});
    REQUIRE(out.size() > 384002 + 40000);
    // Half a second of C3 (131 Hz: about 131 zero crossings; the
    // arrangement's A3 there would give 220), before E3 an eighth (48000
    // frames) later.
    int crossings = 0;
    double peak = 0;
    for (std::size_t i = 384002 + 500; i < 384002 + 24500; ++i) {
        peak = std::max(peak, std::fabs(double(out[i])));
        if ((out[i] < 0) != (out[i + 1] < 0)) ++crossings;
    }
    CHECK(peak > 0.05);
    CHECK(crossings > 110);
    CHECK(crossings < 150);
}

TEST_CASE("under a master playrate a clip take's FX envelope plays in clip time") {
    // At 0.75 each 12000-sample pass takes 16000 device frames. The gain
    // envelope runs 0 to -24 dB over the pass, by the clip position heard,
    // never by the rate timeline.
    Project p;
    latentClip(p);
    p.run("env.add", R"({"fx": "fx_1", "param": "gain", "points": [{"seconds": 0, "value": 0},
                                                                  {"seconds": 0.25, "value": -24}]})");
    p.run("transport.playrate.set", R"({"rate": 0.75, "preserve_pitch": false})");
    LaunchLogEntry e = launch(128000, "cl_1");
    e.anchorSample = 96000;
    e.anchorBeat = 4;
    const auto x = p.render(3.0, {e});
    REQUIRE(x.size() > 128000 + 32000);
    const auto ratio = [&](std::int64_t k) {
        const auto c = static_cast<std::int64_t>(0.75 * double(k)) % 12000;
        return double(x[std::size_t(128000 + k)]) / double(rampAt(c));
    };
    CHECK(ratio(16000 + 800) > 0.7);    // clip position 600: about -1 dB
    CHECK(ratio(16000 + 15333) < 0.1);  // 11500: about -23 dB
    CHECK(ratio(16000 + 15333) > 0.05);
}

TEST_CASE("a capture under a master playrate runs through a rate edit and over a loop wrap" *
          doctest::description("rt")) {
    // A scalar edit mid-capture keeps it running; the performance holds each
    // launch at its song position (song samples from the start), laid out
    // past the wrap by running song time. Under a loop over bars 1-2 at 0.75:
    // the scene on bar 2 (song 96000), then after the wrap and a change to
    // 1.2, tr_1 back to the arrangement on the loop's next bar.
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
        INFO("anticipative " << options.anticipative);
        Project p;
        twoTracks(p);
        p.run("transport.playrate.set", R"({"rate": 0.75, "preserve_pitch": false})");
        p.run("transport.loop", R"({"start_seconds": 0, "end_seconds": 4, "enabled": true})");
        AppLive live(p, options, 128, 48000 * 9 + 16384);
        p.run("launch.capture", R"({"on": true})");
        REQUIRE(p.app->transport().play());
        live.until(20 * 128);
        p.run("launch.scene", R"({"scene": "sc_1"})");  // bar 2
        live.until(256000 + 20000);                     // the wrap: song 192000 at 256000
        p.run("transport.playrate.set", R"({"rate": 1.2, "preserve_pitch": false})");
        live.until(live.cycles * 128 + 4800);
        CHECK(p.run("launch.state", "{}")["capturing"].asBool());
        json::Value back = p.run("launch.arrangement", R"({"track": "tr_1"})");
        live.until(live.cycles * 128 + 96000);
        CHECK(p.run("launch.state", "{}")["capturing"].asBool());
        p.run("launch.commit", "{}");
        json::Value history = p.run("log.list", R"({"limit": 1})");
        const json::Value& last = history["entries"].at(history["entries"].size() - 1);
        REQUIRE(last.find("command")->asString() == "launch.commit");
        const json::Value& perf = *last.find("args")->find("performance");
        CHECK(perf.find("start")->asInt() == 0);
        const json::Value& launches = *perf.find("launches");
        REQUIRE(launches.size() == 3);
        CHECK(launches.at(0).find("frame")->asInt() == 96000);
        CHECK(launches.at(1).find("frame")->asInt() == 96000);
        // Past the wrap: the loop's length, then the anchor's place in it.
        const std::int64_t anchor = launches.at(2).find("anchor")->asInt();
        CHECK(anchor == std::int64_t(back["beat"].asDouble() * 24000));  // 120 BPM
        CHECK(launches.at(2).find("frame")->asInt() == 192000 + anchor);
        live.stop();
    }
}

TEST_CASE("a capture armed while the rate glides to 1 commits each launch on its song position" *
          doctest::description("rt")) {
    // Set back to 1 from 0.75, the rate heard glides there. Arming during the
    // glide is allowed, and the launches land on their bars: each one's frame
    // is its anchor's distance from the start, so the commit lays them on the
    // bar lines.
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
        INFO("anticipative " << options.anticipative);
        Project p;
        twoTracks(p);
        p.run("transport.playrate.set", R"({"rate": 0.75, "preserve_pitch": false})");
        AppLive live(p, options, 128, 48000 * 9 + 16384);
        REQUIRE(p.app->transport().play());
        live.until(20000);
        p.run("transport.playrate.set", R"({"rate": 1, "preserve_pitch": false})");
        live.until(20000 + 1280);
        REQUIRE(p.app->engine()->effectivePlayrate() != 1);  // gliding
        p.run("launch.capture", R"({"on": true})");
        const double scene = p.run("launch.scene", R"({"scene": "sc_1"})")["beat"].asDouble();
        live.until(live.cycles * 128 + 96000 + 4000);
        const double back = p.run("launch.arrangement", R"({"track": "tr_1"})")["beat"].asDouble();
        live.until(live.cycles * 128 + 96000 + 4000);
        json::Value done = p.run("launch.commit", "{}");
        json::Value history = p.run("log.list", R"({"limit": 1})");
        const json::Value& last = history["entries"].at(history["entries"].size() - 1);
        const json::Value& perf = *last.find("args")->find("performance");
        const std::int64_t start = perf.find("start")->asInt();
        const json::Value& launches = *perf.find("launches");
        REQUIRE(launches.size() == 3);
        for (std::size_t k = 0; k < 3; ++k) {
            const std::int64_t anchor = launches.at(k).find("anchor")->asInt();
            CHECK(launches.at(k).find("frame")->asInt() == anchor - start);
            CHECK(launches.at(k).find("anchor_beat")->asDouble() == (k < 2 ? scene : back));
        }
        CHECK(std::fmod(scene, 4.0) == 0.0);
        CHECK(std::fmod(back, 4.0) == 0.0);
        live.stop();
    }
}

TEST_CASE("under a pitch-keeping master playrate a MIDI capture commits as heard" *
          doctest::description("rt")) {
    // With the pitch kept, launched MIDI is captured as at any rate; the
    // audio arrangement item, which no launch touches, is read by the same
    // stretch converter live and in the commit's render.
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
        INFO("anticipative " << options.anticipative);
        Project p;
        twoTracks(p);
        p.run("transport.playrate.set", R"({"rate": 0.75, "preserve_pitch": true})");
        AppLive live(p, options, 128, 48000 * 7 + 16384);
        p.run("launch.capture", R"({"on": true})");
        REQUIRE(p.app->transport().play());
        live.until(20 * 128);
        p.run("launch.clip", R"({"clip": "cl_1"})");  // bar 2: device 128000
        live.until(128000 + 8000);
        p.run("launch.arrangement", R"({"track": "tr_1"})");  // bar 3: device 256000
        live.until(256000 + 40000);
        REQUIRE(p.app->engine()->launchLog().size() == 2);
        const std::vector<float> plain = arrangement(p, 7.0, 128);  // before the commit
        p.run("launch.commit", "{}");
        const std::int64_t ended = live.cycles * 128;
        const std::vector<float> heard = live.stop();
        const std::vector<float> committed = arrangement(p, 7.0, 128);
        const std::int64_t end = std::min<std::int64_t>(ended - std::int64_t(live.latency) - 128,
                                                        std::int64_t(committed.size()));
        REQUIRE(end > 256000 + 20000);
        const auto [worst, first] = compare(heard, live.latency, committed, 0, end);
        CHECK(worst == 0.0);
        CHECK(first == -1);
        // The launches changed what played: the uncommitted arrangement differs.
        CHECK(compare(heard, live.latency, plain, 0, end).first >= 0);
    }
}

TEST_CASE(
    "under a pitch-keeping rate a capture runs over a switch near the track's audio, and the "
    "commit warns there" *
    doctest::description("rt")) {
    // How far a stretch converter reaches, at the commit: tr_2's item (5 s of
    // a ramp) ends 0.1 s or 1 s before tr_2's switch to a MIDI clip on bar 4
    // (song 288000). The capture runs on either way. Within the converter's
    // reach the commit warns launch.commit.stretched for tr_2; clear of it it
    // does not, and is exact to its last sample: the converter reads nothing
    // of the item there.
    for (const double gap : {0.1, 1.0})
        for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
            INFO("gap " << gap << " s, anticipative " << options.anticipative);
            const bool nearAudio = gap < 0.25;
            Project p;
            twoTracks(p);
            auto move = j(R"({"item": "it_2"})");  // 240000 samples: it ends at 288000 - gap
            move["position"] = (288000.0 - gap * 48000 - 240000) / double(kBeat);
            p.runArgs("item.move", move);
            p.run("scene.add", "{}");  // sc_2
            const std::string clip = p.run("clip.add", R"({"track": "tr_2", "scene": "sc_2", )"
                                                       R"("notation": "voice v; 1: C4:w"})")["clip"]
                                         .asString();
            auto launchIt = j(R"({})");
            launchIt["clip"] = clip;
            p.run("transport.playrate.set", R"({"rate": 0.75, "preserve_pitch": true})");
            AppLive live(p, options, 128, 48000 * 9 + 16384);
            REQUIRE(p.app->transport().play());
            live.until(20 * 128);
            const double from = p.run("launch.capture", R"({"on": true})")["from"].asDouble();
            live.until(256000 + 8000);           // into bar 3
            p.runArgs("launch.clip", launchIt);  // bar 4: song 288000
            json::Value state = p.run("launch.state", "{}");
            CHECK(state["capturing"].asBool());
            CHECK_FALSE(state.find("capture_ends"));
            live.until(std::llround(12.0 * double(kBeat) / 0.75) + 40000);
            CHECK(p.run("launch.state", "{}")["capturing"].asBool());
            json::Value done = p.run("launch.commit", "{}");
            CHECK(done["from"].asDouble() == from);
            const double to = done["to"].asDouble();
            CHECK(to > 12.5);
            bool warned = false;
            if (const json::Value* w = done.find("warnings"))
                for (const auto& e : w->asArray())
                    warned |= e.find("code")->asString() == "launch.commit.stretched";
            CHECK(warned == nearAudio);
            CHECK(bool(done.find("stretched")) == nearAudio);
            live.until(live.cycles * 128 + 20 * 128);
            const std::vector<float> heard = live.stop();
            if (nearAudio) continue;  // the limit warned: not bit for bit
            const std::vector<float> committed = arrangement(p, 9.0, 128);
            const std::int64_t start = std::llround(from * double(kBeat) / 0.75);
            const std::int64_t end = std::llround(to * double(kBeat) / 0.75);
            REQUIRE(end + std::int64_t(live.latency) <= std::int64_t(heard.size()));
            REQUIRE(end <= std::int64_t(committed.size()));
            const auto [worst, first] = compare(heard, live.latency, committed, start, end);
            CHECK_MESSAGE(worst == 0.0, "differs by " << worst << " from frame " << first);
        }
}

TEST_CASE("a launched audio clip under a pitch-keeping rate: a capture runs on, arming is allowed" *
          doctest::description("rt")) {
    // A plan that keeps the pitch arriving while cl_2 plays leaves a running
    // capture on, without a warning, and arming while it plays is allowed. The
    // capture records that the pitch was kept (launch.commit warns).
    Project p;
    twoTracks(p);
    const model::Session unity = p.app->head();
    p.run("transport.playrate.set", R"({"rate": 0.75, "preserve_pitch": true})");
    const model::Session kept = p.app->head();
    for (const bool running : {true, false}) {
        INFO("capturing " << running);
        InstancePool pool = makePool();
        MediaCache media;
        DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = 48000 * 6});
        Engine engine(pool, media, kInCallback);
        REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 128}));
        REQUIRE(engine.load(unity, p.app->projectDir()));
        engine.play();
        backend.run(10);
        engine.service();
        if (running) REQUIRE(engine.captureLaunches(true));
        const LaunchRequest r = request("tr_2", "cl_2");
        REQUIRE(engine.launch(std::span(&r, 1), model::LaunchQuantize::Bar));  // bar 2
        backend.run(96000 / 128 + 40);
        engine.service();
        REQUIRE(engine.launchLog().size() == 1);
        if (running) CHECK_FALSE(engine.launchCapture()->facts.stretched);
        REQUIRE(engine.load(kept, p.app->projectDir()));
        REQUIRE(engine.awaitPlan());
        if (running) {
            engine.service();
            const auto capture = engine.launchCapture();
            REQUIRE(capture);
            CHECK(capture->on);
            CHECK(capture->facts.stretched);
            CHECK(capture->facts.rateChanged);  // its render is not as heard for that
            const auto& w = engine.warnings();
            CHECK_FALSE(std::any_of(w.begin(), w.end(), [](const std::string& s) {
                return s.find("capture") != std::string::npos;
            }));
        } else {
            auto armed = engine.captureLaunches(true);
            CHECK(armed);
            CHECK(engine.launchCapture()->facts.stretched);
        }
        engine.stop();
    }
}
