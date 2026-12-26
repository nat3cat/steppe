// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The clip launcher's players live against the offline replay of their log
// (ADR-0097): both executors, block sizes, the bridge, take chains. Split
// from test_clip_player.cpp so each runs as its own ctest entry, in time
// under the sanitizers.
#include <supple/test/result.h>
#include "launcher/clip_player_support.h"

using namespace supple;
using namespace supple::engine;
using namespace clip_player_test;

TEST_CASE("live launches play as the offline replay of their log, in both executors" *
          doctest::description("rt")) {
    // A scene launch (both tracks, one target) on bar 2, then tr_1 back to
    // the arrangement and tr_2 stopped on bar 3.
    Project p;
    twoTracks(p);
    const model::Session s = p.app->head();
    const std::int64_t frames = 48000 * 5 + 8192;
    for (const Loop& loop : {Loop{}, kWrapBeforeAnchor})
        for (const std::uint32_t block : {128u, 512u})
            for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
                INFO("looped " << bool(loop) << ", block " << block << ", anticipative "
                               << options.anticipative);
                LaunchRequest stop = backTo("tr_2");
                stop.action = LaunchLogEntry::Action::Stop;
                const std::vector<Step> steps{
                    {20, {request("tr_1", "cl_1"), request("tr_2", "cl_2")}},
                    {(96000 + 4000) / block, {backTo("tr_1"), stop}}};
                const Live live =
                    playLive(s, p.app->projectDir(), options, block, frames, steps, loop);
                REQUIRE(live.log.size() == 4);
                CHECK(live.log[0].anchorSample == 96000);  // bar 2
                CHECK(live.log[0].runningFrame == 96000);
                CHECK(live.log[1].anchorSample == 96000);  // one target for the scene
                // Bar 3, or bar 2 again after the wrap at 3 s.
                CHECK(live.log[2].anchorSample == (loop ? 96000 : 192000));
                CHECK(live.log[2].runningFrame == 192000);
                InstancePool pool = makePool();
                OfflineSettings settings;
                settings.endSeconds = 5.0;
                settings.projectDir = p.app->projectDir();
                settings.launches = live.log;
                settings.loop = loop;
                auto offline = requireValue(renderOffline(s, pool, settings));
                CHECK(maxDiff(live.left, live.latency, offline.audio.channels[0], 48000 * 5) ==
                      0.0);
                // The launches changed the output: equality says something.
                settings.launches.clear();
                auto plain = requireValue(renderOffline(s, pool, settings));
                CHECK(maxDiff(live.left, live.latency, plain.audio.channels[0], 48000 * 5) > 0.0);
            }
}

TEST_CASE("a replay from a play start past 0 places the launches as live, looped or not" *
          doctest::description("rt")) {
    // The log's anchors are timeline samples, and the replay's plan counts
    // from its start. Played from 2 s, with the loop at 1-3 s (the start
    // after the loop's start) and without it.
    Project p;
    twoTracks(p);
    const model::Session s = p.app->head();
    const std::int64_t frames = 48000 * 4 + 8192;
    for (const Loop& loop : {Loop{}, kWrapBeforeAnchor})
        for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
            INFO("looped " << bool(loop) << ", anticipative " << options.anticipative);
            constexpr std::uint32_t block = 128;
            LaunchRequest stop = backTo("tr_2");
            stop.action = LaunchLogEntry::Action::Stop;
            const std::vector<Step> steps{{20, {request("tr_1", "cl_1"), request("tr_2", "cl_2")}},
                                          {(96000 + 4000) / block, {backTo("tr_1"), stop}}};
            const Live live =
                playLive(s, p.app->projectDir(), options, block, frames, steps, loop, 2.0);
            REQUIRE(live.log.size() == 4);
            // Bar 2 after the wrap at 3 s, or bar 3 (4 s) without the loop.
            CHECK(live.log[0].anchorSample == (loop ? 96000 : 192000));
            CHECK(live.log[0].runningFrame == 96000);
            InstancePool pool = makePool();
            OfflineSettings settings;
            settings.startSeconds = 2.0;
            settings.endSeconds = 6.0;
            settings.projectDir = p.app->projectDir();
            settings.launches = live.log;
            settings.loop = loop;
            auto offline = requireValue(renderOffline(s, pool, settings));
            CHECK(maxDiff(live.left, live.latency, offline.audio.channels[0], 48000 * 4) == 0.0);
            settings.launches.clear();
            auto plain = requireValue(renderOffline(s, pool, settings));
            CHECK(maxDiff(live.left, live.latency, plain.audio.channels[0], 48000 * 4) > 0.0);
        }
}

TEST_CASE("launches wait and play on through a loop changed while the song plays" *
          doctest::description("rt")) {
    // What was launched before the change must sound, and be logged, as if the
    // loop had been there when it was: one that waits for a bar past the new end
    // comes on the pass before it, one that waited for the old wrap at its bar,
    // and a clip that plays keeps its phase over the new wrap. The epoch stays,
    // so nothing else is cut either.
    Project p;
    twoTracks(p);
    const model::Session s = p.app->head();
    constexpr std::uint32_t kBlock = 480;
    constexpr std::int64_t kFrames = 48000 * 8;
    const auto cycle = [](std::int64_t frame) { return frame / kBlock; };
    const LoopRange none, early{0, 84000, true}, bars{48000, 288000, true};
    struct Case {
        std::string what;
        LoopRange first, then;
        std::int64_t at;
        std::int64_t placed;  // the first launch's anchor
    };
    const Case cases[] = {
        {"waiting for a bar past the new end", none, early, 57600, 0},
        {"waiting for the wrap of a loop switched off", early, none, 57600, 96000},
        {"waiting where the change does not reach", none, bars, 57600, 96000},
        {"playing, over a wrap to before its anchor", none, bars, 144000, 96000},
        {"playing in a loop that is switched off", bars, none, 144000, 96000},
    };
    for (const Case& c : cases)
        for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
            INFO(c.what << ", anticipative " << options.anticipative);
            const Step scene{cycle(52800), {request("tr_1", "cl_1"), request("tr_2", "cl_2")}};
            const Step later{cycle(336000), {backTo("tr_1")}, model::LaunchQuantize::Beat};
            const auto play = [&](const LoopRange& first, const std::vector<Step>& steps) {
                return playLive(s, p.app->projectDir(), options, kBlock, kFrames, steps,
                                first.on
                                    ? Loop{{double(first.start) / 48000, double(first.end) / 48000}}
                                    : Loop{});
            };
            const Live want = play(c.then, {scene, later});
            const Live got = play(
                c.first, {scene, {.cycle = cycle(c.at), .requests = {}, .loop = c.then}, later});
            INFO("as if it had been there:" << describe(want.log)
                                            << "\nchanged on the way:" << describe(got.log));
            CHECK(maxDiff(got.left, 0, want.left, want.left.size()) == 0.0);
            REQUIRE(want.log.size() == 3);
            REQUIRE(got.log.size() == 3);
            CHECK(got.log[0].anchorSample == c.placed);
            for (std::size_t i = 0; i < 3; ++i) {
                CHECK(got.log[i].runningFrame == want.log[i].runningFrame);
                CHECK(got.log[i].anchorSample == want.log[i].anchorSample);
                CHECK(got.log[i].anchorBeat == want.log[i].anchorBeat);
                CHECK(got.log[i].epoch == got.log[0].epoch);
            }
        }
}

TEST_CASE("live launches through the bridge play as the offline replay" *
          doctest::description("rt")) {
    host::setBridgeExecutable(BRIDGE_PATH);
    Project p;
    twoTracks(p);
    p.run("fx.set", R"({"fx": "fx_1", "isolation": "shared_bridge"})");
    const model::Session s = p.app->head();
    const std::int64_t frames = 48000 * 4 + 8192;
    for (const Loop& loop : {Loop{}, kWrapBeforeAnchor})
        for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
            INFO("looped " << bool(loop) << ", anticipative " << options.anticipative);
            const std::vector<Step> steps{{10, {request("tr_1", "cl_1")}}};
            const Live live = playLive(s, p.app->projectDir(), engine::test::patient(options), 128,
                                       frames, steps, loop);
            REQUIRE(live.log.size() == 1);
            InstancePool pool = makePool();
            OfflineSettings settings;
            settings.endSeconds = 4.0;
            settings.projectDir = p.app->projectDir();
            settings.launches = live.log;
            settings.loop = loop;
            auto offline = requireValue(renderOffline(s, pool, settings));
            CHECK(maxDiff(live.left, live.latency, offline.audio.channels[0], 48000 * 4) == 0.0);
        }
}

TEST_CASE("a clip chain through the bridge plays as the offline replay" *
          doctest::description("rt")) {
    host::setBridgeExecutable(BRIDGE_PATH);
    Project p;
    latentClip(p);
    p.run("fx.set", R"({"fx": "fx_1", "isolation": "shared_bridge"})");
    const model::Session s = p.app->head();
    const std::int64_t frames = 48000 * 4 + 8192;
    for (const Loop& loop : {Loop{}, kWrapBeforeAnchor})
        for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
            INFO("looped " << bool(loop) << ", anticipative " << options.anticipative);
            const std::vector<Step> steps{{10, {request("tr_1", "cl_1")}}};
            const Live live = playLive(s, p.app->projectDir(), engine::test::patient(options), 128,
                                       frames, steps, loop);
            REQUIRE(live.log.size() == 1);
            InstancePool pool = makePool();
            OfflineSettings settings;
            settings.endSeconds = 4.0;
            settings.projectDir = p.app->projectDir();
            settings.launches = live.log;
            settings.loop = loop;
            auto offline = requireValue(renderOffline(s, pool, settings));
            CHECK(maxDiff(live.left, live.latency, offline.audio.channels[0], 48000 * 4) == 0.0);
            // The clip plays from bar 2, through its chain: a ramp at -6 dB.
            CHECK(double(live.left[live.latency + 96000 + 5000]) ==
                  doctest::Approx(chained(5000)).epsilon(1e-5));
        }
}

TEST_CASE("live launches of clips with take chains play as the offline replay" *
          doctest::description("rt")) {
    // An audio clip through a latent chain on tr_1, a MIDI clip through an
    // instrument and a latent gain on tr_2; launched, relaunched, swapped,
    // back to the arrangement and stopped.
    Project p;
    latentClip(p);
    p.run("track.add", R"({"name": "Keys"})");  // tr_2
    p.run("clip.add",
          R"({"track": "tr_2", "scene": "sc_1", "notation": "voice bass; 1: C3:q E3:q G3:h"})");
    auto fx = j(R"({"plugin": "com.suppleaudio.test.sine"})");
    fx["take"] = takeOf(p, "cl_2");
    p.runArgs("fx.add", fx);
    auto gain = j(R"({"plugin": "com.suppleaudio.test.gain"})");
    gain["take"] = takeOf(p, "cl_2");
    const std::string fxId = p.runArgs("fx.add", gain)["fx"].asString();
    auto patch = j(R"({"patch": {"params": {"latency": "short"}}})");
    patch["fx"] = fxId;
    p.runArgs("fx.patch.merge", patch);
    auto args = j(R"({"track": "tr_1", "bar": 1})");
    args["audio_file"] = p.ramp("item.wav", 240000).string();
    p.runArgs("item.add", args);
    const model::Session s = p.app->head();
    const std::int64_t frames = 48000 * 5 + 8192;
    for (const Loop& loop : {Loop{}, kWrapBeforeAnchor})
        for (const std::uint32_t block : {128u, 512u})
            for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
                INFO("looped " << bool(loop) << ", block " << block << ", anticipative "
                               << options.anticipative);
                LaunchRequest stop = backTo("tr_2");
                stop.action = LaunchLogEntry::Action::Stop;
                // Looped, the last two are decided after the wrap at 3 s (song
                // 1.08 s), before their anchor on bar 2 of the second pass.
                const std::vector<Step> steps{
                    {20, {request("tr_1", "cl_1"), request("tr_2", "cl_2")}},
                    {(96000 + 4000) / block,
                     {request("tr_1", "cl_1")},
                     model::LaunchQuantize::Beat},
                    {(144000 + 4000) / block, {backTo("tr_1"), stop}}};
                const Live live =
                    playLive(s, p.app->projectDir(), options, block, frames, steps, loop);
                REQUIRE(live.log.size() == 5);
                if (loop) {
                    CHECK(live.log[3].anchorSample == 96000);
                    CHECK(live.log[3].runningFrame == 192000);
                }
                InstancePool pool = makePool();
                OfflineSettings settings;
                settings.endSeconds = 5.0;
                settings.projectDir = p.app->projectDir();
                settings.launches = live.log;
                settings.loop = loop;
                auto offline = requireValue(renderOffline(s, pool, settings));
                // Said only on a failure (macOS once differed here, intermittently).
                INFO(differences(live.left, live.latency, offline.audio.channels[0], 48000 * 5));
                INFO("live steps and counters:" << live.report);
                INFO("replay log:" << describe(live.log));
                INFO("offline warnings:" << joined(offline.warnings));
                INFO("media at the compare:" << mediaPresence(s, p.app->projectDir()));
                CHECK(maxDiff(live.left, live.latency, offline.audio.channels[0], 48000 * 5) ==
                      0.0);
                settings.launches.clear();
                auto plain = requireValue(renderOffline(s, pool, settings));
                CHECK(maxDiff(live.left, live.latency, plain.audio.channels[0], 48000 * 5) > 0.0);
            }
}

TEST_CASE("a seek before a heard loop clip's anchor plays it by its phase, in both executors" *
          doctest::description("rt")) {
    // cl_1, a 36000-frame ramp looping, launched on bar 2 (96000) and heard;
    // then a seek to 0.5 s (song 24000), before its anchor. A loop clip
    // plays by its phase wherever a seek takes the song (render.md):
    // from the seek, phase (24000 - 96000) mod 36000 = 0, so the device
    // hears the ramp from its start, sample for sample. The in-callback
    // executor's seek (detail::locate) once left the clip anchored: silent.
    for (const bool anticipative : {false, true}) {
        INFO("anticipative " << anticipative);
        Project p;
        auto args = j(R"({"track": "tr_1", "scene": "sc_1"})");
        args["audio_file"] = p.ramp("loop.wav", 36000).string();
        p.runArgs("clip.add", args);
        const model::Session s = p.app->head();
        InstancePool pool = makePool();
        MediaCache media;
        DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = 160000});
        Engine engine(pool, media,
                      withoutDeviceFades(anticipative ? EngineOptions{.workers = 0} : kInCallback));
        REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 32}));
        REQUIRE(engine.load(s, p.app->projectDir()));
        engine.play();
        std::int64_t done = 0;
        const auto run = [&](std::int64_t to) {
            if (anticipative)
                runAheadOnState(engine, backend, to - done, 32);
            else
                backend.run(to - done);
            done = to;
        };
        run(20);
        engine.service();
        const LaunchRequest launch = request("tr_1", "cl_1");
        REQUIRE(engine.launch(std::span(&launch, 1), model::LaunchQuantize::Bar));
        run(3010);  // device 96320: the switch at 96000 heard
        engine.service();
        REQUIRE(engine.launchLog().size() == 1);
        engine.seek(0.5);
        run(4800);  // to device 153600
        engine.service();
        const auto& out = backend.capture().channels[0];
        const std::size_t at = 3010 * 32 + engine.outputLatency();
        REQUIRE(out.size() >= at + 50000);
        std::int64_t wrong = -1;
        for (std::int64_t k = 0; k < 50000 && wrong < 0; ++k)
            if (out[at + std::size_t(k)] != rampAt(k % 36000)) wrong = k;
        INFO("first wrong frame after the seek: "
             << wrong << " (heard " << (wrong < 0 ? 0.f : out[at + std::size_t(wrong)]) << ")");
        CHECK(wrong < 0);
    }
}
