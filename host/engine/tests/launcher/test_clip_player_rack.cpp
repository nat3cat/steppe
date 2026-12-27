// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A rack's Notes module following its source track's launches (ADR-0097),
// offline and live in both executors. Split from test_clip_player.cpp so each
// runs as its own ctest entry.
#include <supple/test/result.h>
#include "launcher/clip_launch.h"
#include "launcher/clip_player_support.h"
#include "playback/plan_compile.h"
#include "playback/playing_rig.h"
#include "rack/rack_process.h"

using namespace supple;
using namespace supple::engine;
using namespace clip_player_test;
namespace d = supple::engine::detail;

TEST_CASE("a rack's Notes module follows its source track's launches, offline") {
    Project p;
    rackFollows(p, false);
    const std::int64_t bar = 4 * kBeat;
    const std::vector<LaunchLogEntry> log{launch(bar, "cl_1"),
                                          back(2 * bar, LaunchLogEntry::Action::Stop),
                                          back(3 * bar, LaunchLogEntry::Action::Arrangement)};
    const auto g = gates(p, 8.0, log);
    const auto at = [&](double seconds) { return g[std::size_t(seconds * 48000)]; };
    CHECK(at(1.0) == 1.0f);   // the arrangement's G3
    CHECK(at(2.1) == 1.0f);   // the clip's first eighth note
    CHECK(at(2.35) == 0.0f);  // its rest: the arrangement's A3 passes unplayed
    CHECK(at(2.6) == 1.0f);   // its second eighth
    CHECK(at(3.5) == 0.0f);
    CHECK(at(4.5) == 0.0f);  // stopped: B3 passes unplayed
    CHECK(at(6.5) == 1.0f);  // the arrangement again, from C4 at the switch
    // Without the launches the rack plays the arrangement throughout.
    const auto plain = gates(p, 8.0, {});
    CHECK(plain[std::size_t(2.35 * 48000)] == 1.0f);
    CHECK(plain[std::size_t(4.5 * 48000)] == 1.0f);
    // So it does through the launch of a clip that is gone, as its track.
    CHECK(gates(p, 4.0, {launch(bar, "cl_9")}) == gates(p, 4.0, {}));
}

TEST_CASE(
    "a rack's Notes module follows launches live as offline, in both executors, also "
    "with the rack and its source track on different executors" *
    doctest::description("rt")) {
    for (const bool device : {false, true}) {
        Project p;
        rackFollows(p, device);
        const model::Session s = p.app->head();
        {
            // With the device the rack is live and tr_1 is not: in the
            // anticipative engine their launches switch on two executors.
            InstancePool pool = makePool();
            auto plan = requireValue(d::compile(s, pool, 0, 128));
            for (const d::Node& n : plan.nodes) {
                if (n.rack) CHECK(n.live == device);
                if (n.id == id("tr_1")) CHECK_FALSE(n.live);
            }
        }
        const std::int64_t frames = 48000 * 7 + 8192;
        // Without the launches the rack plays the arrangement: one render.
        const auto plain = gates(p, 7.0, {});
        std::vector<std::tuple<Loop, std::vector<LaunchLogEntry>, std::vector<float>>> replays;
        for (const Loop& loop : {Loop{}, kWrapBeforeAnchor})
            for (const std::uint32_t block : {128u, 512u})
                for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
                    // The wrap at one block size: the horizons' block rule is
                    // the unlooped run's.
                    if (loop && block != 128) continue;
                    INFO("looped " << bool(loop) << ", device " << device << ", block " << block
                                   << ", anticipative " << options.anticipative);
                    LaunchRequest stop = backTo("tr_1");
                    stop.action = LaunchLogEntry::Action::Stop;
                    const std::vector<Step> steps{{20, {request("tr_1", "cl_1")}},
                                                  {(96000 + 4000) / block, {stop}},
                                                  {(192000 + 4000) / block, {backTo("tr_1")}}};
                    const Live live =
                        playLive(s, p.app->projectDir(), options, block, frames, steps, loop);
                    REQUIRE(live.log.size() == 3);
                    // Looped, each later launch wraps first and lands on bar 2.
                    CHECK(live.log[0].anchorSample == 96000);
                    CHECK(live.log[1].anchorSample == (loop ? 96000 : 192000));
                    CHECK(live.log[2].anchorSample == (loop ? 96000 : 288000));
                    CHECK(live.log[2].runningFrame == 288000);
                    // A render is a pure function of the session, the log and
                    // the loop: one log, one replay (the runs mostly agree).
                    auto found = std::find_if(replays.begin(), replays.end(), [&](const auto& r) {
                        return std::get<0>(r) == loop && std::get<1>(r) == live.log;
                    });
                    if (found == replays.end()) {
                        InstancePool pool = makePool();
                        OfflineSettings settings;
                        settings.endSeconds = 7.0;
                        settings.projectDir = p.app->projectDir();
                        settings.launches = live.log;
                        settings.loop = loop;
                        auto offline = requireValue(renderOffline(s, pool, settings));
                        // The rack's switches changed the mix: equality says something.
                        CHECK(gates(p, 7.0, live.log) != plain);
                        found = replays.insert(replays.end(),
                                               {loop, live.log, offline.audio.channels[0]});
                    }
                    CHECK(maxDiff(live.left, live.latency, std::get<2>(*found), 48000 * 7) == 0.0);
                }
    }
}

TEST_CASE("a launch missed before it is decided lands on neither the track nor its rack" *
          doctest::description("rt")) {
    // The main thread stalls between publishing a launch and deciding it,
    // while the executors play past its bar. The executor that reaches a
    // frame of it undecided marks it missed: nothing switches there. Placed
    // again at once by launch(), it switches the track and the rack together
    // on the next bar.
    for (const bool device : {false, true}) {
        Project p;
        rackFollows(p, device);
        const model::Session s = p.app->head();
        constexpr std::uint32_t kBlock = 128;
        const std::int64_t frames = 48000 * 7 + 8192;
        for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
            INFO("device " << device << ", anticipative " << options.anticipative);
            InstancePool pool = makePool();
            MediaCache media;
            DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = frames});
            Engine engine(pool, media, options);
            REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = kBlock}));
            REQUIRE(engine.load(s, p.app->projectDir()));
            engine.play();
            struct Stall {
                Engine* engine;
                DummyBackend* backend;
                bool anticipative;
                std::int64_t cycles;
                bool done = false;  // the first attempt stalls, not the second
            } stall{&engine, &backend, options.anticipative, (96000 + 8192) / kBlock - 20};
            const auto run = [](Stall& st, std::int64_t cycles) {
                if (st.anticipative)
                    runAheadOnState(*st.engine, *st.backend, cycles, kBlock);
                else
                    st.backend->run(cycles);
            };
            run(stall, 20);
            launchCommitHookForTests(
                engine,
                [](void* context) {
                    auto& st = *static_cast<Stall*>(context);
                    if (st.done) return;
                    st.done = true;
                    if (st.anticipative)
                        runAheadOnState(*st.engine, *st.backend, st.cycles, kBlock);
                    else
                        st.backend->run(st.cycles);
                },
                &stall);
            const LaunchRequest r = request("tr_1", "cl_1");
            auto placed = engine.launch(std::span(&r, 1), model::LaunchQuantize::Bar);
            launchCommitHookForTests(engine, nullptr, nullptr);
            REQUIRE(placed);
            CHECK(placed->anchorSample == 192000);  // missed on bar 2: placed again, on bar 3
            engine.service();
            const auto pending = engine.launchesPending();
            REQUIRE(pending.size() == 1);
            CHECK(pending[0].placed.anchorSample == 192000);
            run(stall, frames / kBlock - 20 - stall.cycles);
            engine.service();
            engine.stop();
            CHECK(engine.processErrors() == 0);
            CHECK(engine.anticipationMisses() == 0);
            const auto log = engine.launchLog();
            REQUIRE(log.size() == 1);  // applied once, on bar 3
            CHECK(log[0].anchorSample == 192000);
            OfflineSettings settings;
            settings.endSeconds = 7.0;
            settings.projectDir = p.app->projectDir();
            settings.launches = log;
            InstancePool offlinePool = makePool();
            auto offline = requireValue(renderOffline(s, offlinePool, settings));
            CHECK(maxDiff(backend.capture().channels[0], engine.outputLatency(),
                          offline.audio.channels[0], 48000 * 7) == 0.0);
        }
    }
}

namespace {
// tr_1 plays the sine from a launched clip cl_1 (`notation`, written in D
// minor with `follow`) under C minor; tr_2's rack takes tr_1's notes through a
// Notes module (mo_2) and outputs their pitch.
void feedsPitch(Project& p, const char* notation, const char* follow) {
    p.run("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.sine"})");
    p.run("context.write", R"({"text": "1: key C minor ~:w\n2: ~:w\n3: ~:w\n4: ~:w"})");
    json::Value clip = j(R"({"track": "tr_1", "scene": "sc_1", "context": "1: key D minor ~:w"})");
    clip["notation"] = notation;
    clip["follow"] = follow;
    p.runArgs("clip.add", clip);
    p.run("track.add", R"({"name": "Pitches"})");  // tr_2
    p.run("rack.add", R"({"track": "tr_2"})");     // rk_1, its Out mo_1
    p.run("module.add", R"({"rack": "rk_1", "type": "notes", "source": "tr_1"})");  // mo_2
    p.run("cable.add", R"({"from": "mo_2.pitch", "to": "mo_1.l"})");
}
}  // namespace

TEST_CASE(
    "a rack's Notes feed takes a following clip's sounding pitches, launched and under a rate") {
    // The feed's players follow as the track's own do. cl_1 in D minor
    // follows the key into C minor: D3 F3 A3 C4 sound C3 Eb3 G3 Bb3. The
    // feed's pitch and the track's sound equal those of the clip written in C
    // minor that follows nothing, at rate 1 and under a master playrate.
    for (const bool rated : {false, true}) {
        CAPTURE(rated);
        Project following, written;
        feedsPitch(following, "voice bass; 1: D3:q F3:q A3:q C4:q", "key");
        feedsPitch(written, "voice bass; 1: C3:q Eb3:q G3:q Bb3:q", "none");
        if (rated) {
            underRate(following, false);
            underRate(written, false);
        }
        const double seconds = rated ? 6.0 / 0.75 : 6.0;
        // Under the rate, the log a live launch gives (its song and device
        // frames differ); the two projects place it alike.
        std::vector<LaunchLogEntry> log{launch(4 * kBeat, "cl_1")};
        if (rated)
            log = playLive(following.app->head(), following.app->projectDir(), kInCallback, 128,
                           std::int64_t(seconds * 48000) + 16384, {{20, {request("tr_1", "cl_1")}}})
                      .log;
        REQUIRE(log.size() == 1);
        const auto pitch = gates(following, seconds, log);
        CHECK(pitch == gates(written, seconds, log));
        CHECK(following.render(seconds, log) == written.render(seconds, log));
        // And it moved: as written, the feed's pitch differs.
        following.run("clip.set", R"({"clip": "cl_1", "follow": "none"})");
        CHECK(gates(following, seconds, log) != pitch);
    }
}

TEST_CASE(
    "a launch taken back after a plan swap leaves a rack silent under its track's audio clip") {
    // Under an audio clip the rack's feed plays nothing. A MIDI clip is then
    // launched, the plan swapped, and the launch taken back before it was heard.
    Project p;
    rackFollows(p, false);
    auto audio = j(R"({"track": "tr_1", "scene": "sc_2"})");
    audio["audio_file"] = p.ramp("ramp.wav", 48000).string();
    p.run("scene.add", "{}");
    p.runArgs("clip.add", audio);  // cl_2
    const model::Session s = p.app->head();
    InstancePool pool = makePool();
    const auto made = [&] {
        auto plan = requireValue(d::compile(s, pool, 0, 128));
        REQUIRE(d::prepare(plan, s));
        return plan;
    };
    const auto rackOf = [](d::Plan& plan) -> d::Node& {
        return *std::find_if(plan.nodes.begin(), plan.nodes.end(),
                             [](const d::Node& n) { return n.rack != nullptr; });
    };
    d::Plan before = made(), after = made();
    d::Node& old = rackOf(before);
    d::NotesFeed& feed = old.rack->notes.at(0);
    using Kind = d::LaunchState::Kind;
    d::applyFeedLaunch(feed, Kind::Clip, id("cl_2"), 0, 0);
    REQUIRE(feed.launch.kind == Kind::Clip);
    REQUIRE(feed.launch.player == d::playerOf(feed, id("cl_2")));
    d::LaunchUndo* undo = d::noteLaunchUndo(old, 0, 96000, 1);
    REQUIRE(undo);
    undo->undo = true;
    d::applyFeedLaunch(feed, Kind::Clip, id("cl_1"), 96000, 4);
    REQUIRE(feed.launch.player == 0);

    d::Node& now = rackOf(after);
    d::carryLaunch(old, now);
    const d::LaunchState& carried = now.rack->notes.at(0).launch;
    CHECK(carried.player == 0);
    REQUIRE(d::takeBackLaunches(now, 1, 48000));
    CHECK(carried.kind == Kind::Clip);  // not the arrangement, whose notes would sound
    CHECK(carried.player == d::playerOf(now.rack->notes.at(0), id("cl_2")));
}

TEST_CASE("a rack's Notes module goes with its track where an edit leaves that" *
          doctest::description("rt")) {
    // Under the clips a note of the arrangement goes on, and others begin. Left: what tr_1's own
    // instrument makes of its notes. Right: the gate of a rack that follows tr_1.
    using playing_rig::kSecond;
    constexpr std::int64_t edited = kSecond * 5 / 4;
    enum Clips { Midi = 1, Audio = 2 };
    struct Edit {
        const char* name;
        int clips;  // of the track, the one that is launched first
        const char *launch, *launchArgs, *command, *args;
        bool note;  // whether the arrangement's is heard then
    };
    const char* const launched = R"({"clip": "cl_1"})";
    const Edit edits[] = {
        {"its last clip gone", Midi, "launch.clip", launched, "clip.remove", launched, true},
        {"its clip gone", Midi | Midi << 2, "launch.clip", launched, "clip.remove", launched, true},
        {"its last clip gone, an audio one", Audio, "launch.clip", launched, "clip.remove",
         launched, true},
        {"its audio clip gone", Audio | Midi << 2, "launch.clip", launched, "clip.remove", launched,
         true},
        {"stopped, and its last clip gone", Midi, "launch.stop", R"({"track": "tr_1"})",
         "clip.remove", launched, true},
        {"under a clip, something else", Midi, "launch.clip", launched, "track.add", "{}", false},
        {"under an audio clip, something else", Audio, "launch.clip", launched, "track.add", "{}",
         false},
        {"stopped, something else", Midi, "launch.stop", R"({"track": "tr_1"})", "track.add", "{}",
         false},
    };
    for (const EngineOptions& options : playing_rig::kExecutors)
        for (const bool device : {false, true})  // the rack with the callback, not its track
            for (const double rate : {1., 0.8})
                for (const Edit& edit : edits) {
                    INFO(std::string(edit.name)
                         << ", rate " << rate << ", device " << device << ", anticipative "
                         << options.anticipative << ", workers " << options.workers);
                    playing_rig::Playing f;
                    f.run("track.add", R"({"name": "Notes"})");
                    f.run("track.add", R"({"name": "Gates"})");
                    f.run("fx.add", R"({"track": "tr_1", "plugin": "Test MIDI State"})");
                    f.run("item.add", R"({"track": "tr_1", "position": 0, "length": 16,
                                          "notation": "1: C4:w~ | C4:w~ | C4:w~ | C4:w"})");
                    f.run("item.add", R"({"track": "tr_1", "position": 4, "length": 4,
                                          "notation": "1: E5:e r:e E5:e r:e E5:e r:e E5:e r:e"})");
                    f.run("track.set", R"({"track": "tr_1", "pan": -100})");
                    f.run("rack.add", R"({"track": "tr_2"})");
                    auto notes = j(R"({"rack": "rk_1", "type": "notes", "source": "tr_1"})");
                    if (device) notes["device"] = "controller";
                    f.run("module.add", notes);
                    f.run("cable.add", R"({"from": "mo_2.gate", "to": "mo_1.r"})");
                    for (int left = edit.clips, n = 1; left; left >>= 2, ++n) {
                        f.run("scene.add", "{}");
                        auto clip = j(R"({"track": "tr_1"})");
                        clip["scene"] = "sc_" + std::to_string(n);
                        if ((left & 3) == Audio)
                            clip["audio_file"] = f.file("silence.wav", [](double) { return 0.; });
                        else
                            clip["notation"] = "1: r:w";
                        f.run("clip.add", clip);
                    }
                    // A clip starts at once, and a stop comes with the next bar.
                    f.run("clip.set", R"({"clip": "cl_1", "quantize": "none"})");
                    f.run("transport.seek", R"({"beat": 2.2})");
                    if (rate != 1)
                        f.run("transport.playrate.set",
                              R"({"rate": 0.8, "preserve_pitch": false})");
                    const auto to = [&](std::int64_t frame) {
                        while (f.backend.cycles() * playing_rig::kBlock < frame) {
                            f.to((f.backend.cycles() + 2) * playing_rig::kBlock);
                            f.app->tick();
                        }
                    };
                    f.play(options);
                    to(kSecond / 2);
                    f.run(edit.launch, edit.launchArgs);
                    to(edited);
                    f.run(edit.command, edit.args);
                    f.settle();
                    to(edited + kSecond / 2);
                    f.stop();
                    const auto heard = f.backend.capture();
                    for (const std::size_t side : {0u, 1u}) {
                        INFO(std::string(side ? "the rack" : "the track"));
                        const auto& out = heard.channels.at(side);
                        CHECK(out.at(kSecond / 2 - 1) != 0);
                        CHECK(out.at(edited - 1) == 0);
                        if (edit.note) {
                            CHECK(out.at(edited + kSecond / 2 - 1) != 0);
                        } else {
                            CHECK(std::all_of(out.begin() + edited,
                                              out.begin() + edited + kSecond / 2,
                                              [](float x) { return x == 0; }));
                        }
                    }
                }
}
