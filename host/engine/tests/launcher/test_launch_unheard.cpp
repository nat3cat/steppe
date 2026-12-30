// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A launch applied ahead of the listener and not heard before a stop or a
// locate is taken back and placed again (ADR-0097): the anticipative
// executor, which applies launches in the frames it renders ahead, and the
// in-callback one, which applies a launch's early half (prelaunch, prewarm)
// before its switch, then sound as the in-callback executor does when nothing
// was applied, and the log lists only what was heard (the frames handed to
// the device callback).
#include <supple/base/rt.h>
#include <supple/test/result.h>

#include <atomic>

#include "launcher/launch_unheard_support.h"

using namespace supple;
using namespace supple::engine;
using namespace clip_player_test;
using namespace launch_unheard_test;

TEST_CASE("the frame where hearing ended is not heard; the one before it is" *
          doctest::description("rt")) {
    // Hearing ends at stream 96000 (block 32, stopped after 3000 cycles).
    // At 120 BPM cl_1's bar-2 switch is at 96000, the frame where hearing
    // ended: not heard, so the stopped epoch logs nothing and the launch is
    // placed again. At 120.001 BPM it is at 95999, one frame inside: heard,
    // so it keeps its entry and is not placed again. Both executors, alike.
    for (const auto& [bpm, target] :
         {std::pair<const char*, std::int64_t>{"120", 96000}, {"120.001", 95999}}) {
        INFO(std::string(bpm) << " BPM, the switch at " << target);
        Project p;
        twoAudioClips(p);
        p.run("tempo.set", std::string(R"({"points": [{"beat": 0, "bpm": )") + bpm + "}]}");
        const model::Session s = p.app->head();
        Run r;
        r.launches = {{20, {request("tr_1", "cl_1")}, model::LaunchQuantize::Bar}};
        r.stopCycle = 3000;
        r.relaunch = nullptr;
        r.relaunchAfter = 1500;
        const Interrupted cb = executorsAgree(s, p.app->projectDir(), r);
        REQUIRE(cb.targets == std::vector<std::int64_t>{target});
        asReplayed(s, p.app->projectDir(), cb, 3000, Interrupt::Pause, target != 96000);
        std::size_t inStopped = 0, after = 0;
        for (const LaunchLogEntry& e : cb.log)
            (e.epoch == cb.epochBefore ? inStopped : after) += e.clip == id("cl_1");
        if (target == 96000) {
            CHECK(inStopped == 0);
            CHECK(after == 1);  // placed again, logged once, in the new epoch
        } else {
            CHECK(inStopped == 1);
            CHECK(after == 0);  // heard: not placed again
        }
    }
}

TEST_CASE("two unheard switches on one channel go back to its state before both" *
          doctest::description("rt")) {
    // cl_1 on the next 32nd note (3000 frames at 120 BPM), and once the
    // renderer has applied it, cl_2 on the next one after its horizon: both
    // switch inside the render-ahead span, unheard, when the transport stops
    // a cycle later. The channel goes back to what it played at the stop
    // (the arrangement), and cl_2, placed again after cl_1 as it was made,
    // replaces it in the queue, as it did in the in-callback run (where
    // cl_1 was still waiting when cl_2 came).
    Project p;
    twoAudioClips(p);
    const model::Session s = p.app->head();
    Run r;
    r.launches = {{1000, {request("tr_1", "cl_1")}, model::LaunchQuantize::ThirtySecond},
                  {1002, {request("tr_1", "cl_2")}, model::LaunchQuantize::ThirtySecond}};
    r.stopCycle = 1003;
    const Interrupted cb = executorsAgree(s, p.app->projectDir(), r);
    onlyHeard(cb, 1003 * 32, 0);
    std::size_t first = 0, second = 0;
    for (const LaunchLogEntry& e : cb.log)
        if (e.epoch > cb.epochBefore) (e.clip == id("cl_1") ? first : second) += 1;
    INFO("after the play: cl_1 " << first << ", cl_2 " << second);
    CHECK(second >= 1);  // cl_2 placed again
}

TEST_CASE("a stop, a return and a scene launched unheard are taken back too" *
          doctest::description("rt")) {
    // cl_1 plays from bar 2 (heard). Then on bar 3 (192000): a stop of the
    // track, a return to the arrangement, or scene sc_2 (cl_2 on tr_1), the
    // transport stopped 160 frames before it: applied ahead by the renderer,
    // taken back, placed again.
    Project p;
    twoAudioClips(p, 240000);  // 5 s: cl_1 still plays at bar 3
    const model::Session s = p.app->head();
    LaunchRequest stop = backTo("tr_1");
    stop.action = LaunchLogEntry::Action::Stop;
    LaunchRequest scene = request("tr_1", "cl_2");
    scene.scene = id("sc_2");
    const std::pair<const char*, LaunchRequest> later[] = {
        {"stop", stop}, {"return", backTo("tr_1")}, {"scene", scene}};
    for (const auto& [name, second] : later) {
        INFO(name);
        Run r;
        r.launches = {{20, {request("tr_1", "cl_1")}, model::LaunchQuantize::Bar},
                      {4000, {second}, model::LaunchQuantize::Bar}};
        r.stopCycle = (192000 - 160) / 32;
        r.relaunch = nullptr;
        const Interrupted cb = executorsAgree(s, p.app->projectDir(), r);
        onlyHeard(cb, r.stopCycle * 32, 0);
    }
}

TEST_CASE("a capture across a stop holds no unheard launch; it is logged once later" *
          doctest::description("rt")) {
    // A capture runs when the transport stops 160 frames before cl_1's
    // switch on bar 2, which the renderer had applied: the capture (ended by
    // the stop) holds no cl_1, launch.state has it queued meanwhile, and after
    // the play it is logged once, in the new epoch.
    Project p;
    twoAudioClips(p);
    const model::Session s = p.app->head();
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
        INFO("anticipative " << options.anticipative);
        InstancePool pool = makePool();
        MediaCache media;
        constexpr std::uint32_t block = 32;
        DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = 48000 * 5});
        Engine engine(pool, media, options);
        REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = block}));
        REQUIRE(engine.load(s, p.app->projectDir()));
        engine.play();
        std::int64_t done = 0;
        const auto run = [&](std::int64_t until) {
            if (until <= done) return;
            if (options.anticipative)
                runAheadOnState(engine, backend, until - done, block);
            else
                backend.run(until - done);
            done = until;
        };
        run(20);
        engine.service();
        REQUIRE(engine.captureLaunches(true));
        const LaunchRequest r = request("tr_1", "cl_1");
        REQUIRE(engine.launch(std::span(&r, 1), model::LaunchQuantize::Bar));
        run((96000 - 160) / block);
        engine.service();
        const std::uint64_t stopped = EngineTestAccess::epoch(engine);
        engine.pause();
        run(done + 10);  // the callback leaves the epoch
        engine.service();
        const auto capture = engine.launchCapture();
        REQUIRE(capture);
        INFO(describe(capture->launches));
        CHECK(std::none_of(capture->launches.begin(), capture->launches.end(),
                           [](const LaunchLogEntry& e) { return e.clip == id("cl_1"); }));
        const auto state = engine.launchState();
        const auto tr1 = std::find_if(state.begin(), state.end(),
                                      [](const auto& t) { return t.track == id("tr_1"); });
        REQUIRE(tr1 != state.end());
        CHECK(tr1->plays == TrackLaunch::Plays::Arrangement);
        REQUIRE(tr1->queued);
        CHECK(tr1->queued->request.clip == id("cl_1"));
        engine.play();
        run(done + 48000 * 2 / block);
        engine.service();
        const auto log = engine.launchLog();
        INFO(describe(log));
        CHECK(std::count_if(log.begin(), log.end(),
                            [](const LaunchLogEntry& e) { return e.clip == id("cl_1"); }) == 1);
        CHECK(std::none_of(log.begin(), log.end(), [&](const LaunchLogEntry& e) {
            return e.clip == id("cl_1") && e.epoch <= stopped;
        }));
        engine.stop();
    }
}

TEST_CASE("a dropped ack for an unheard launch is not a launch unlogged" *
          doctest::description("rt")) {
    // The renderer's acks dropped (a full ring): stopped before the switch,
    // the dropped ack was for a launch never heard, which is taken back and
    // placed again: nothing is missing from the log. Stopped after it, the
    // launch was heard and the log misses it: unlogged.
    Project p;
    twoAudioClips(p);
    const model::Session s = p.app->head();
    for (const std::int64_t stop : {(96000 - 160) / 32, 3100}) {
        INFO("stopped after cycle " << stop);
        Run r;
        r.launches = {{20, {request("tr_1", "cl_1")}, model::LaunchQuantize::Bar}};
        r.stopCycle = stop;
        r.relaunch = nullptr;
        r.dropRendererAcks = true;
        const Interrupted ah = interrupted(s, p.app->projectDir(), EngineOptions{.workers = 0}, r);
        CHECK(ah.unlogged == (stop * 32 > 96000));
    }
}

TEST_CASE(
    "two launches closer than the channel's lead, stopped between their switches: the "
    "heard one plays on" *
    doctest::description("rt")) {
    // cl_2's take has 40 latent gains: tr_1's lead is 2560 frames, at 300
    // BPM more than a 1/16. A (cl_1 on a 1/32) has its early half applied,
    // then B (cl_2 on the next 1/16) is made, its early half recorded
    // before A's switch; the stop falls 64 frames after A's switch. Taking
    // back B's early half must leave A playing: after the stop the node
    // plays what launch.state says, and from the resume the channel sounds
    // as the run without B until B's switch placed again, or from A where
    // B's fade starts at the play start (the in-callback executor; the
    // renderer's horizon places B past A's lead).
    Project p;
    twoAudioClips(p);
    for (int i = 0; i < 40; ++i) {
        auto fx = j(R"({"plugin": "com.suppleaudio.test.gain"})");
        fx["take"] = takeOf(p, "cl_2");
        const std::string fxId = p.runArgs("fx.add", fx)["fx"].asString();
        auto patch = j(R"({"patch": {"params": {"latency": "short"}}})");
        patch["fx"] = fxId;
        p.runArgs("fx.patch.merge", patch);
    }
    p.run("tempo.set", R"({"points": [{"beat": 0, "bpm": 300}]})");
    const model::Session s = p.app->head();
    for (const Interrupt how : {Interrupt::Locate, Interrupt::Pause}) {
        INFO(std::string(how == Interrupt::Locate ? "locate" : "pause"));
        struct Out {
            std::vector<float> out;
            std::uint32_t latency = 0;
            std::vector<LaunchLogEntry> log;
            std::int64_t resumed = 0;
            std::string plays, node;
        };
        const auto once = [&](bool withB) {
            Out o;
            Manual e(s, p.app->projectDir(), kInCallback, 32, 48000 * 4);
            e.engine.play();
            e.run(200);
            std::int64_t kA = e.place(request("tr_1", "cl_1"), model::LaunchQuantize::ThirtySecond);
            for (int i = 0; i < 3 && (kA / 1200) % 2 == 0; ++i) {  // an odd 32nd
                e.run(e.done + 38);
                kA = e.place(request("tr_1", "cl_1"), model::LaunchQuantize::ThirtySecond);
            }
            REQUIRE((kA / 1200) % 2 == 1);
            e.run((kA - 2560) / 32 + 2);  // A's early half applied
            if (withB) (void)e.place(request("tr_1", "cl_2"), model::LaunchQuantize::Sixteenth);
            e.run((kA + 64 + 31) / 32);  // 64 frames past A's switch
            e.engine.service();
            if (how == Interrupt::Locate) {
                e.engine.seek(0.25);
                e.run(e.done + 2);
            } else {
                e.engine.pause();
                e.run(e.done + 200);
            }
            e.engine.service();
            if (how != Interrupt::Locate) e.engine.play();
            o.resumed = e.done;
            e.run(e.done + 2);
            e.engine.service();
            o.plays = e.plays();
            o.node = e.node();
            e.run(48000 * 4 / 32 - 200);
            e.engine.service();
            o.latency = e.engine.outputLatency();
            o.log = e.engine.launchLog();
            e.engine.stop();
            o.out = e.backend.capture().channels[0];
            return o;
        };
        const Out b = once(true), a = once(false);
        INFO("with B log:" << describe(b.log));
        // After a locate A plays until B's switch placed again; after a
        // pause B is placed again at the play start, its fade from A.
        CHECK(b.plays == (how == Interrupt::Locate ? "clip cl_1" : "clip cl_2"));
        CHECK(b.node == b.plays);
        // From the resume to B's switch placed again (or the resume's fade).
        std::int64_t bAgain = -1;
        for (const LaunchLogEntry& e : b.log)
            if (e.clip == id("cl_2") && e.epoch > b.log.front().epoch) bAgain = e.runningFrame;
        const std::size_t from = std::size_t(b.resumed * 32);
        // (B's own switch fades out A over 64 frames before its frame.)
        const std::size_t n =
            how == Interrupt::Locate && bAgain > 64 ? std::size_t(bAgain) - 64 : 1;
        const std::vector<float> control(a.out.begin() + a.latency + from,
                                         a.out.begin() + a.latency + from + n);
        INFO("with B against A alone from the resume: " << differences(b.out, b.latency + from,
                                                                       control, n));
        CHECK(maxDiff(b.out, b.latency + from, control, n) == 0.0);
        CHECK(std::any_of(control.begin(), control.end(), [](float v) { return v != 0.0f; }));
    }
}

TEST_CASE("an unheard launch is placed again after more than eight epochs between services" *
          doctest::description("rt")) {
    // The renderer applies cl_1 (bar 2) ahead; the stop after 2990 cycles
    // leaves it unheard. Then 9 seeks, 2 cycles, 8 seeks and 2 cycles
    // before any service: the stopped epoch's end must still be known. Both
    // executors take it back, the log keeps no entry of the stopped epoch,
    // and they sound alike after.
    Project p;
    twoAudioClips(p);
    const model::Session s = p.app->head();
    std::vector<float> outs[2];
    std::uint32_t latency[2] = {0, 0};
    // Where the final epoch's stream 0 sits in each capture: the executors
    // may enter it on different cycles, so they are compared stream to stream.
    std::int64_t origin[2] = {0, 0};
    constexpr std::int64_t kFromStream = 256;  // past either executor's entry
    std::string logs[2];
    for (const bool ahead : {false, true}) {
        INFO(std::string(ahead ? "anticipative" : "in-callback"));
        Manual e(s, p.app->projectDir(), ahead ? EngineOptions{.workers = 0} : kInCallback, 32,
                 48000 * 6);
        e.engine.play();
        e.run(20);
        (void)e.place(request("tr_1", "cl_1"), model::LaunchQuantize::Bar);
        e.run(2990);
        e.engine.service();
        const std::uint64_t e0 = EngineTestAccess::epoch(e.engine);
        for (int i = 0; i < 9; ++i) e.engine.seek(0.5);
        e.run(e.done + 2);
        for (int i = 0; i < 8; ++i) e.engine.seek(0.5);
        e.run(e.done + 2);
        e.engine.service();
        const std::uint64_t last = EngineTestAccess::epoch(e.engine);
        while (EngineTestAccess::rtEpoch(e.engine) != last) e.run(e.done + 1);
        REQUIRE(EngineTestAccess::played(e.engine) <= kFromStream);
        origin[ahead] = e.done * 32 - EngineTestAccess::played(e.engine);
        e.engine.service();
        CHECK(e.node() == e.plays());
        e.run(e.done + 4000);
        e.engine.service();
        const auto log = e.engine.launchLog();
        INFO(describe(log));
        std::size_t later = 0;
        for (const LaunchLogEntry& le : log) {
            CHECK(le.epoch != e0);
            later += le.clip == id("cl_1");
        }
        CHECK(later == 1);
        logs[ahead] = describe(log);
        latency[ahead] = e.engine.outputLatency();
        e.engine.stop();
        outs[ahead] = e.backend.capture().channels[0];
    }
    const std::size_t n = 4000 * 32 - 4096;
    const std::size_t from0 = latency[0] + std::size_t(origin[0] + kFromStream);
    const std::size_t from1 = latency[1] + std::size_t(origin[1] + kFromStream);
    const std::vector<float> reference(outs[0].begin() + from0, outs[0].begin() + from0 + n);
    INFO("anticipative against in-callback: " << differences(outs[1], from1, reference, n));
    CHECK(maxDiff(outs[1], from1, reference, n) == 0.0);
    CHECK(std::any_of(reference.begin(), reference.end(), [](float v) { return v != 0.0f; }));
    CHECK(logs[1] == logs[0]);
}

TEST_CASE(
    "a capture read before the stopped epoch is judged, on a shifted channel, is not as "
    "heard (launch_unsettled)" *
    doctest::description("rt")) {
    // tr_2's latent FX shifts tr_1 by 64 frames. cl_1 on bar 2 (key 96064);
    // paused after 3001 cycles (heard to 96032): unheard. Read at once, before
    // the callback leaves the epoch, a capture that lists cl_1 must not be as
    // heard; read after, it is as heard and lists nothing.
    Project p;
    twoAudioClips(p);
    shiftedChannel(p);
    const model::Session s = p.app->head();
    for (const bool ahead : {false, true}) {
        INFO(std::string(ahead ? "anticipative" : "in-callback"));
        Manual e(s, p.app->projectDir(), ahead ? EngineOptions{.workers = 0} : kInCallback, 32,
                 48000 * 4);
        REQUIRE(EngineTestAccess::launchShift(e.engine, id("tr_1")) == 64);
        e.engine.play();
        e.run(20);
        e.engine.service();
        REQUIRE(e.engine.captureLaunches(true));
        const std::int64_t target = e.place(request("tr_1", "cl_1"), model::LaunchQuantize::Bar);
        REQUIRE(target == 96000);
        e.run(3001);
        e.engine.service();
        e.engine.pause();
        const auto window = e.engine.launchCapture();  // no cycle yet
        REQUIRE(window);
        INFO("window:" << describe(window->launches));
        if (!window->launches.empty()) CHECK(window->facts.launchUnsettled);
        e.run(e.done + 10);
        e.engine.service();
        const auto later = e.engine.launchCapture();
        REQUIRE(later);
        CHECK(later->launches.empty());
        CHECK(later->facts == CaptureFacts{.fromPlayStart = later->facts.fromPlayStart});
        e.engine.stop();
    }
}

TEST_CASE(
    "a renderer that leaves an epoch before the callback waits for its verdict: logged "
    "once, the capture not as heard" *
    doctest::description("rt")) {
    // The renderer applies cl_1 (bar 2) ahead; the transport is located
    // after 2990 cycles (unheard) or 3010 (heard). With the test hook the
    // renderer's leave acts as a timed-out wait for the callback: it applies
    // nothing until the callback's end is known, then takes back by it. The
    // callback's verdict is the only one: the log equals the in-callback
    // run's (cl_1 once: placed again, or kept), the node plays what
    // launch.state says, and the capture running across is not as heard.
    Project p;
    twoAudioClips(p);
    const model::Session s = p.app->head();
    for (const std::int64_t stop : {2990, 3010}) {
        INFO("stopped after cycle " << stop);
        std::string logs[2];
        for (const bool ahead : {false, true}) {
            INFO(std::string(ahead ? "anticipative, its leave late" : "in-callback"));
            Manual e(s, p.app->projectDir(), ahead ? EngineOptions{.workers = 0} : kInCallback, 32,
                     48000 * 6);
            e.engine.play();
            e.run(20);
            e.engine.service();
            REQUIRE(e.engine.captureLaunches(true));
            (void)e.place(request("tr_1", "cl_1"), model::LaunchQuantize::Bar);
            e.run(stop);
            e.engine.service();
            EngineTestAccess::rendererLeaveLate(e.engine, ahead);
            e.engine.seek(0.5);
            e.run(e.done + 2);
            e.engine.service();
            EngineTestAccess::rendererLeaveLate(e.engine, false);
            // The renderer settles its leave at its next block, once the
            // callback has made room in its ring: played on until it has (by
            // condition; under load that can take longer than the next
            // cycles, and the launch is then placed again from later on).
            for (int i = 0; ahead && EngineTestAccess::leavePending(e.engine) && i < 400; ++i) {
                while (!e.engine.awaitRendered(std::numeric_limits<std::int64_t>::max())) {
                }
                e.run(e.done + 1);
            }
            CHECK_FALSE(EngineTestAccess::leavePending(e.engine));
            e.run(e.done + 8);
            e.engine.service();
            CHECK(e.node() == e.plays());
            const auto capture = e.engine.launchCapture();
            REQUIRE(capture);
            if (ahead) CHECK(capture->facts.launchUnsettled);
            e.run(e.done + 3000);
            e.engine.service();
            const auto log = e.engine.launchLog();
            std::size_t cl1 = 0;
            for (const LaunchLogEntry& le : log) cl1 += le.clip == id("cl_1");
            CHECK(cl1 == 1);
            logs[ahead] = describe(log);
            e.engine.stop();
        }
        CHECK(logs[1] == logs[0]);
    }
}

TEST_CASE("a heard launch stays heard however many epochs pass, playing or stopped" *
          doctest::description("rt")) {
    // cl_1 heard on bar 2 (played past it), then:
    //  - 70 seeks, each with 2 cycles and a service: the log keeps cl_1,
    //    launch.state and the node agree after every seek, and a capture
    //    started after them lists cl_1 and is as heard;
    //  - 65 seeks of one cycle each before a service (H; epoch 0's ring
    //    entry reused before any service read it): as 62;
    //  - paused, 70 seeks while stopped with a service each, then play:
    //    as 10.
    // Both executors.
    Project p;
    twoAudioClips(p);
    const model::Session s = p.app->head();
    const auto heardThen = [&](Manual& e) {
        e.engine.play();
        e.run(20);
        (void)e.place(request("tr_1", "cl_1"), model::LaunchQuantize::Bar);
        e.run(3100);
        e.engine.service();
    };
    const auto cl1 = [](const std::vector<LaunchLogEntry>& log) {
        std::size_t n = 0;
        for (const LaunchLogEntry& le : log) n += le.clip == id("cl_1");
        return n;
    };
    for (const bool ahead : {false, true}) {
        INFO(std::string(ahead ? "anticipative" : "in-callback"));
        const EngineOptions o = ahead ? EngineOptions{.workers = 0} : kInCallback;
        {
            Manual e(s, p.app->projectDir(), o, 32, 48000 * 6);
            heardThen(e);
            for (int i = 1; i <= 70; ++i) {
                INFO("after seek " << i);
                e.engine.seek(2.5);
                e.run(e.done + 2);
                e.engine.service();
                CHECK(cl1(e.engine.launchLog()) == 1);
                CHECK(e.plays() == "clip cl_1");
                CHECK(e.node() == e.plays());
            }
            REQUIRE(e.engine.captureLaunches(true));
            e.run(e.done + 100);
            e.engine.service();
            const auto capture = e.engine.launchCapture();
            REQUIRE(capture);
            CHECK(cl1(capture->launches) == 1);
            CHECK(capture->facts == CaptureFacts{});
            e.engine.stop();
        }
        // H: the many runs against their controls, from the last seek or
        // play.
        const auto seeksThen = [&](int seeks, bool stopped) {
            Manual e(s, p.app->projectDir(), withoutDeviceFades(o), 32, 48000 * 8);
            heardThen(e);
            if (stopped) {
                e.engine.pause();
                e.run(e.done + 10);
                e.engine.service();
            }
            for (int i = 0; i < seeks; ++i) {
                e.engine.seek(2.5);
                e.run(e.done + (stopped ? 2 : 1));
                if (stopped) e.engine.service();
            }
            e.engine.service();
            if (stopped) e.engine.play();
            const std::int64_t from = e.done;
            e.run(e.done + 4);
            e.engine.service();
            CHECK(e.node() == e.plays());
            CHECK(e.plays() == "clip cl_1");
            e.run(e.done + 3000);
            e.engine.service();
            CHECK(cl1(e.engine.launchLog()) == 1);
            const std::uint32_t latency = e.engine.outputLatency();
            e.engine.stop();
            const auto& out = e.backend.capture().channels[0];
            return std::vector<float>(out.begin() + latency + std::size_t(from) * 32,
                                      out.begin() + latency + std::size_t(from + 2900) * 32);
        };
        for (const bool stopped : {false, true}) {
            INFO((stopped ? "H3: scrubbing while stopped" : "H: seeks before a service"));
            const auto many = seeksThen(stopped ? 70 : 65, stopped);
            const auto few = seeksThen(stopped ? 10 : 62, stopped);
            INFO(differences(many, 0, few, few.size()));
            CHECK(many == few);
            CHECK(std::any_of(few.begin(), few.end(), [](float v) { return v != 0.0f; }));
        }
    }
}

TEST_CASE("a capture over the frames a late renderer leave rendered is not as heard" *
          doctest::description("rt")) {
    // As the late-leave test: cl_1 applied ahead and unheard (2990 cycles),
    // the renderer's leave late at a seek to 2.5 s. A capture armed just
    // before the seek (pending across it) or turned on just after starts in
    // the new epoch, over frames the renderer rendered with cl_1 before it
    // settled: not as heard. The in-callback run's same captures are.
    Project p;
    twoAudioClips(p);
    const model::Session s = p.app->head();
    for (const bool before : {true, false}) {
        INFO(std::string(before ? "armed before the seek" : "turned on after it"));
        for (const bool ahead : {false, true}) {
            INFO(std::string(ahead ? "anticipative, its leave late" : "in-callback"));
            Manual e(s, p.app->projectDir(), ahead ? EngineOptions{.workers = 0} : kInCallback, 32,
                     48000 * 6);
            e.engine.play();
            e.run(20);
            (void)e.place(request("tr_1", "cl_1"), model::LaunchQuantize::Bar);
            e.run(2990);
            e.engine.service();
            EngineTestAccess::rendererLeaveLate(e.engine, ahead);
            if (before) REQUIRE(e.engine.captureLaunches(true));
            e.engine.seek(2.5);
            if (!before) REQUIRE(e.engine.captureLaunches(true));
            e.run(e.done + 1);
            e.engine.service();
            EngineTestAccess::rendererLeaveLate(e.engine, false);
            e.run(e.done + 400);
            e.engine.service();
            const auto capture = e.engine.launchCapture();
            REQUIRE(capture);
            REQUIRE(capture->placed);
            CHECK(capture->facts.launchUnsettled == ahead);
            e.engine.stop();
        }
    }
}

TEST_CASE("a long play without a stop never runs out of launch slots" *
          doctest::description("rt")) {
    // cl_1 and cl_2 launched on tr_1 in turn on sixteenths, played past each
    // placed switch and serviced after each, 300 times in one play: a heard
    // launch's slot is free again while its epoch runs on (the 257th was
    // refused with launch.queue at e9aabe53). Both executors.
    Project p;
    twoAudioClips(p);
    const model::Session s = p.app->head();
    for (const bool ahead : {false, true}) {
        INFO(std::string(ahead ? "anticipative" : "in-callback"));
        Manual e(s, p.app->projectDir(), ahead ? EngineOptions{.workers = 0} : kInCallback, 32,
                 48000 * 82);
        e.engine.play();
        e.run(20);
        int refused = 0;
        for (int i = 0; i < 300; ++i) {
            e.engine.service();
            // At rest: a launch placed while the renderer fills its span can
            // miss, wait for the next boundary and be replaced by the next.
            e.settle();
            const LaunchRequest r = request("tr_1", i % 2 ? "cl_2" : "cl_1");
            const auto placed = e.engine.launch(std::span(&r, 1), model::LaunchQuantize::Sixteenth);
            if (!placed) {
                INFO("launch " << i + 1 << ": " << placed.error().toString());
                CHECK(placed);
                if (++refused > 3) break;
                e.run(e.done + 400);
            } else {
                // Near the full render-ahead span a sixteenth can quantize past
                // 400 cycles (12,800 frames); play past it so the next launch
                // cannot supersede a still-pending one.
                e.runPast(placed->stream);
            }
        }
        e.engine.service();
        CHECK(refused == 0);
        CHECK(e.engine.launchLog().size() == 300);
        CHECK(EngineTestAccess::slotsHeld(e.engine) == 0);
        e.engine.stop();
    }
}

TEST_CASE("a launch made after many unserviced seeks keeps a heard launch" *
          doctest::description("rt")) {
    // cl_1 heard on bar 2, no service from there (its ack unread), then 70
    // seeks of one cycle each (epoch 0's ring entry reused), then cl_2
    // launched on the next bar before any service: the launch reads the
    // acks first, and the heard
    // launch's slot, reused, has its entry settled as heard. The log keeps
    // cl_1, launch.state and the node agree, and a capture started then
    // lists cl_1. Controls: 62 seeks, and 70 with a service before the
    // launch. Both executors.
    Project p;
    twoAudioClips(p);
    const model::Session s = p.app->head();
    for (const bool ahead : {false, true})
        for (const auto& [seeks, serviced] :
             {std::pair{70, false}, std::pair{62, false}, std::pair{70, true}}) {
            INFO((ahead ? "anticipative, " : "in-callback, ")
                 << seeks << " seeks" << (serviced ? ", serviced" : ""));
            Manual e(s, p.app->projectDir(), ahead ? EngineOptions{.workers = 0} : kInCallback, 32,
                     48000 * 8);
            e.engine.play();
            e.run(20);
            (void)e.place(request("tr_1", "cl_1"), model::LaunchQuantize::Bar);
            e.run(3100);  // heard; no service from here, so its ack is not read
            for (int i = 0; i < seeks; ++i) {
                e.engine.seek(2.5);
                e.run(e.done + 1);
            }
            if (serviced) e.engine.service();
            const LaunchRequest r = request("tr_1", "cl_2");
            REQUIRE(e.engine.launch(std::span(&r, 1), model::LaunchQuantize::Bar));
            e.engine.service();
            REQUIRE(e.engine.captureLaunches(true));
            e.run(e.done + 50);
            e.engine.service();
            std::size_t cl1 = 0;
            for (const LaunchLogEntry& le : e.engine.launchLog()) cl1 += le.clip == id("cl_1");
            CHECK(cl1 == 1);
            CHECK(e.plays() == "clip cl_1");
            CHECK(e.node() == e.plays());
            const auto capture = e.engine.launchCapture();
            REQUIRE(capture);
            REQUIRE(capture->launches.size() == 1);
            CHECK(capture->launches[0].clip == id("cl_1"));
            CHECK(capture->facts == CaptureFacts{});
            e.engine.stop();
        }
}

TEST_CASE("a seek while a late renderer leave is pending moves the late span on" *
          doctest::description("rt")) {
    // cl_1 applied ahead and unheard (2990 cycles); the renderer's leave
    // late at a seek to 2.5 s, then a second seek to 3 s while it is still
    // pending. A capture started in the second epoch, over frames the
    // renderer rendered before it settled, is not as heard; the launch is
    // placed again and logged once. In-callback, the same capture is as
    // heard.
    Project p;
    twoAudioClips(p);
    const model::Session s = p.app->head();
    for (const bool ahead : {false, true}) {
        INFO(std::string(ahead ? "anticipative, its leave late" : "in-callback"));
        Manual e(s, p.app->projectDir(), ahead ? EngineOptions{.workers = 0} : kInCallback, 32,
                 48000 * 8);
        e.engine.play();
        e.run(20);
        (void)e.place(request("tr_1", "cl_1"), model::LaunchQuantize::Bar);
        e.run(2990);
        e.engine.service();
        EngineTestAccess::rendererLeaveLate(e.engine, ahead);
        e.engine.seek(2.5);
        e.run(e.done + 1);
        e.engine.seek(3.0);
        REQUIRE(e.engine.captureLaunches(true));
        e.run(e.done + 1);
        e.engine.service();
        EngineTestAccess::rendererLeaveLate(e.engine, false);
        e.run(e.done + 400);
        e.engine.service();
        const auto capture = e.engine.launchCapture();
        REQUIRE(capture);
        REQUIRE(capture->placed);
        CHECK(capture->facts.launchUnsettled == ahead);
        e.run(e.done + 3000);
        e.engine.service();
        std::size_t cl1 = 0;
        for (const LaunchLogEntry& le : e.engine.launchLog()) cl1 += le.clip == id("cl_1");
        CHECK(cl1 == 1);
        CHECK(e.node() == e.plays());
        CHECK(EngineTestAccess::slotsHeld(e.engine) == 0);
        e.engine.stop();
    }
}

TEST_CASE("a launch taken back that a newer launch on its track replaced is not placed again" *
          doctest::description("rt")) {
    // Launches on tr_1, each run one cycle (applied ahead by the renderer,
    // not heard) and followed by a seek, with no service between; then a last
    // launch and services. As the in-callback executor, which never ran
    // ahead, would hold it: the newest launch plays, alone, logged once in
    // the epochs after the first seek; nothing replaced plays first or
    // restarts, every taken-back launch settles in one service, and no slot
    // stays held. Sequences: cl_1 then cl_2 on Bar; cl_1, cl_2, cl_1; both
    // executors.
    Project p;
    twoAudioClips(p);
    const model::Session s = p.app->head();
    struct Case {
        std::vector<const char*> seeked;
        const char* last;
        model::LaunchQuantize quantize;
    };
    const Case cases[] = {{{"cl_1"}, "cl_2", model::LaunchQuantize::Bar},
                          {{"cl_1"}, "cl_2", model::LaunchQuantize::None},
                          {{"cl_1", "cl_2"}, "cl_1", model::LaunchQuantize::Bar},
                          {{"cl_1", "cl_2", "cl_1"}, nullptr, model::LaunchQuantize::None}};
    for (const bool ahead : {false, true})
        for (const Case& c : cases) {
            std::string name;
            for (const char* clip : c.seeked) name += std::string(clip) + ", seek, ";
            name += c.last ? c.last : "(none)";
            INFO(std::string(ahead ? "anticipative: " : "in-callback: ") << name);
            Manual e(s, p.app->projectDir(), ahead ? EngineOptions{.workers = 0} : kInCallback, 32,
                     48000 * 12);
            e.engine.play();
            e.run(20);
            e.engine.service();
            const std::uint64_t first = EngineTestAccess::epoch(e.engine) + 1;
            for (const char* clip : c.seeked) {
                const LaunchRequest r = request("tr_1", clip);
                REQUIRE(e.engine.launch(std::span(&r, 1), model::LaunchQuantize::None));
                e.run(e.done + 1);
                e.engine.seek(2.5);
                e.run(e.done + 2);
            }
            const char* newest = c.last ? c.last : c.seeked.back();
            if (c.last) {
                const LaunchRequest r = request("tr_1", c.last);
                REQUIRE(e.engine.launch(std::span(&r, 1), c.quantize));
            }
            // Before any service, launch.state lists the newest launch on
            // tr_1 only: one it replaced is not.
            for (const auto& waiting : e.engine.launchesPending())
                if (waiting.request.track == id("tr_1"))
                    CHECK(waiting.request.clip.str() == newest);
            e.engine.service();
            e.run(e.done + 400);
            e.run(e.done + 3500);  // past the next bar
            e.engine.service();
            CHECK(e.engine.launchesPending().empty());
            CHECK(tr1From(e.engine, first) == newest);
            CHECK(e.plays() == std::string("clip ") + newest);
            CHECK(e.node() == e.plays());
            CHECK(EngineTestAccess::slotsHeld(e.engine) == 0);
            e.engine.stop();
        }
}

TEST_CASE("launches each followed by a seek, with or without a service, hold few slots" *
          doctest::description("rt")) {
    // A launch, one or three cycles, a seek (or a pause and play), 300 times:
    // with a service after each, after every tenth, or never, no launch is
    // refused, the slots held stay few, and once serviced the newest launch
    // plays with no slot held. Both executors.
    Project p;
    twoAudioClips(p);
    const model::Session s = p.app->head();
    for (const bool ahead : {false, true})
        for (const int every : {1, 10, 0})
            for (const bool pause : {false, true}) {
                INFO(std::string(ahead ? "anticipative" : "in-callback")
                     << ", service every " << every << (pause ? ", pause and play" : ", seek"));
                Manual e(s, p.app->projectDir(), ahead ? EngineOptions{.workers = 0} : kInCallback,
                         32, 48000 * 12);
                e.engine.play();
                e.run(20);
                e.engine.service();
                int refused = 0;
                std::size_t most = 0;
                for (int i = 0; i < 300; ++i) {
                    const LaunchRequest r = request("tr_1", i % 2 ? "cl_2" : "cl_1");
                    const auto placed =
                        e.engine.launch(std::span(&r, 1), model::LaunchQuantize::None);
                    if (!placed) {
                        INFO("launch " << i + 1 << ": " << placed.error().toString());
                        CHECK(placed);
                        if (++refused > 3) break;
                    }
                    e.run(e.done + (i % 3 ? 1 : 3));
                    if (pause) {
                        e.engine.pause();
                        e.run(e.done + 1);
                        e.engine.play();
                    } else {
                        e.engine.seek(2.5);
                    }
                    e.run(e.done + 1);
                    if (every && (i + 1) % every == 0) e.engine.service();
                    most = std::max(most, EngineTestAccess::slotsHeld(e.engine));
                }
                CHECK(refused == 0);
                INFO("most held: " << most);
                CHECK(most <= 3);
                e.engine.service();
                e.run(e.done + 800);
                e.engine.service();
                e.run(e.done + 400);
                e.engine.service();
                CHECK(e.engine.launchesPending().empty());
                CHECK(e.plays() == "clip cl_2");
                CHECK(e.node() == e.plays());
                CHECK(EngineTestAccess::slotsHeld(e.engine) == 0);
                e.engine.stop();
            }
}

TEST_CASE(
    "a launch while stopped that starts the transport sounds from the play start in every"
    " order of a late renderer leave and the service" *
    doctest::description("rt")) {
    // The journey's shape (launch.scene while stopped answers started at beat
    // 0): playing, a launch heard, stop, seek to 0, capture on, cl_1 launched
    // while stopped, play. The renderer's leave of the epoch it played is
    // held late (the callback's end unknown: a relocation before the
    // callback's next cycle) or not; the main thread's service runs before
    // the launch, between it and play, after play, or not at all. Every
    // order: cl_1 is logged once, at the play start (its running frame where
    // it was placed, anchor beat 0), the capture is as heard, nothing was
    // missed.
    Project p;
    twoAudioClips(p);
    const model::Session s = p.app->head();
    enum Service { Before, Between, After, None };
    for (const bool leaveLate : {false, true}) {
        for (const Service service : {Before, Between, After, None}) {
            for (const bool ahead : {false, true}) {
                INFO("leave late " << leaveLate << ", service " << int(service) << ", "
                                   << (ahead ? "anticipative" : "in-callback"));
                Manual e(s, p.app->projectDir(), ahead ? EngineOptions{.workers = 0} : kInCallback,
                         32, 48000 * 8);
                e.engine.play();
                e.run(20);
                e.engine.service();
                REQUIRE(e.engine.captureLaunches(true));
                (void)e.place(request("tr_1", "cl_2"), model::LaunchQuantize::Bar);
                e.run(3000);
                e.engine.service();
                EngineTestAccess::rendererLeaveLate(e.engine, leaveLate);
                e.engine.pause();
                e.engine.seek(0.0);  // the stop's return to the play start
                e.engine.seek(0.0);  // and the journey's seek to beat 0
                if (service == Before) e.engine.service();
                REQUIRE(e.engine.captureLaunches(true));
                const auto r = request("tr_1", "cl_1");
                const auto placed =
                    requireValue(e.engine.launch(std::span(&r, 1), model::LaunchQuantize::Bar));
                CHECK(placed.anchorSample == 0);
                if (service == Between) e.engine.service();
                e.engine.play();
                e.run(e.done + 4);
                if (service == After) e.engine.service();
                if (leaveLate) {
                    // Held before the launch; the callback, waiting for its
                    // pre-roll, misses nothing.
                    if (ahead) CHECK(EngineTestAccess::rendererLaunchHeld(e.engine));
                    EngineTestAccess::rendererLeaveLate(e.engine, false);
                }
                e.run(e.done + 400);
                if (service != None) e.engine.service();
                e.run(e.done + 3000);
                e.engine.service();
                const auto capture = e.engine.launchCapture();
                REQUIRE(capture);
                CHECK(capture->startSample == 0);
                CHECK_FALSE(capture->facts.launchUnsettled);
                CHECK_FALSE(capture->facts.dropout);
                CHECK(e.engine.anticipationMisses() == 0);
                CHECK(EngineTestAccess::playStartMissed(e.engine) == 0);
                CHECK(EngineTestAccess::passedPending(e.engine) == 0);
                const auto log = e.engine.launchLog();
                INFO("log:" << describe(log));
                int cl1 = 0;
                for (const LaunchLogEntry& le : log)
                    if (le.clip == id("cl_1")) {
                        ++cl1;
                        CHECK(le.runningFrame == placed.stream);
                        CHECK(le.anchorSample == 0);
                    }
                CHECK(cl1 == 1);
                CHECK(e.node() == "clip cl_1");
                e.engine.stop();
            }
        }
    }
}

TEST_CASE(
    "in-callback, a launch and a capture made inside the cycle that takes a stopped seek "
    "begin where the seek goes" *
    doctest::description("rt")) {
    // Played to 2 s, paused, a seek to 5 s; the callback's next cycle takes
    // the seek, and inside it (the hook, after the take) a capture is
    // switched on and cl_1 launched while stopped. Both begin at 5 s, and
    // cl_1 plays from the play start: the callback publishes its position
    // with the epoch, not at the end of the cycle.
    Project p;
    twoAudioClips(p);
    const model::Session s = p.app->head();
    constexpr std::int64_t kTo = 48000 * 5;
    Manual e(s, p.app->projectDir(), kInCallback, 32, 48000 * 12);
    e.engine.play();
    e.run(3000);
    e.engine.service();
    e.engine.pause();
    e.run(e.done + 5);
    e.engine.service();
    struct Inside {
        Engine* engine;
        int calls = 0;
        std::optional<LaunchPlaced> placed;
        std::string error;
    } inside;
    inside.engine = &e.engine;
    EngineTestAccess::afterEpochTaken(
        e.engine,
        [](void* c) {
            [[maybe_unused]] const rt::ScopedRtsanDisabler off;  // main-thread work, in the cycle
            auto& in = *static_cast<Inside*>(c);
            if (in.calls++ > 0) return;
            if (!in.engine->captureLaunches(true)) in.error = "capture";
            const auto r = request("tr_1", "cl_1");
            const auto placed = in.engine->launch(std::span(&r, 1), model::LaunchQuantize::Bar);
            if (placed)
                in.placed = *placed;
            else
                in.error = placed.error().toString();
        },
        &inside);
    e.engine.seek(double(kTo) / 48000);
    e.run(e.done + 1);  // takes the seek, the hook inside
    EngineTestAccess::afterEpochTaken(e.engine, nullptr, nullptr);
    REQUIRE(inside.calls == 1);
    REQUIRE_MESSAGE(inside.placed, inside.error);
    CHECK(inside.placed->anchorSample == kTo);
    e.engine.service();
    e.engine.play();
    e.run(e.done + 2400);
    e.engine.service();
    const auto capture = e.engine.launchCapture();
    REQUIRE(capture);
    CHECK(capture->startSample == kTo);
    const auto log = e.engine.launchLog();
    INFO("log:" << describe(log));
    int cl1 = 0;
    for (const LaunchLogEntry& le : log)
        if (le.clip == id("cl_1")) {
            ++cl1;
            CHECK(le.anchorSample == kTo);
        }
    CHECK(cl1 == 1);
    CHECK(e.node() == "clip cl_1");
    e.engine.stop();
}

TEST_CASE(
    "a capture begun while playing inside a switch's crossfade replays the crossfade from"
    " what was going out" *
    doctest::description("rt")) {
    // In-callback (the anticipative executor places a capture at a later
    // service, past a 5 ms crossfade): cl_1 on bar 2, cl_2 on bar 3
    // (192000); the capture switched on 96 frames into the switch begins
    // there. Its replay begins in cl_2 as the relocation would, by its
    // phase, its crossfade over, unless it lists what was going out: cl_1,
    // then cl_2 at frame 0 crossfading from it on the switch's clock. It
    // sounds as live (tr_1 audio only: no history begins with it); also on a
    // shifted channel, whose switch is 64 frames behind its target.
    for (const bool shifted : {false, true}) {
        INFO("shifted channel " << shifted);
        Project p;
        twoAudioClips(p, 300000);
        if (shifted) shiftedChannel(p);
        const model::Session s = p.app->head();
        Manual e(s, p.app->projectDir(), kInCallback, 32, 48000 * 8);
        e.engine.play();
        e.run(100);
        CHECK(e.place(request("tr_1", "cl_1"), model::LaunchQuantize::Bar) == 96000);
        e.run(3500);
        CHECK(e.place(request("tr_1", "cl_2"), model::LaunchQuantize::Bar) == 192000);
        e.run((192000 + 96) / 32);
        e.engine.service();
        REQUIRE(e.engine.captureLaunches(true));
        e.run(e.done + 1000);
        e.engine.service();
        const auto capture = e.engine.launchCapture();
        REQUIRE(capture);
        INFO("capture from " << capture->startSample << ":" << describe(capture->launches));
        REQUIRE(capture->startSample > 192000);
        REQUIRE(capture->startSample < 192000 + 240);
        CHECK(capture->launches.size() == 2);
        if (capture->launches.size() == 2) {
            CHECK(capture->launches[0].clip == id("cl_1"));
            CHECK(capture->launches[1].clip == id("cl_2"));
            CHECK(capture->launches[1].runningFrame == 0);
        }
        constexpr std::size_t kN = 9600;
        const auto offline = replay(s, p.app->projectDir(), capture->launches, kN,
                                    double(capture->startSample) / 48000);
        const std::uint32_t latency = e.engine.outputLatency();
        e.engine.stop();
        const auto& out = e.backend.capture().channels[0];
        const std::size_t at = latency + std::size_t(capture->startSample);
        INFO(differences(out, at, offline, kN));
        CHECK(maxDiff(out, at, offline, kN) == 0.0);
    }
}

TEST_CASE(
    "under the loop, a capture lists what a switch fades from only inside that switch's "
    "own crossfade, not at its song position a pass later" *
    doctest::description("rt")) {
    // In-callback (as above), the loop over bars 2-3 (96000-288000): cl_1
    // on bar 2, cl_2 on song 192000, the capture switched on 96 frames past
    // song 192000. In the switch's own pass it lists cl_1, then cl_2 at
    // frame 0; a pass later the crossfade is long over: cl_2 alone. A switch
    // made after a wrap (running 384000), the capture in that pass: cl_1,
    // then cl_2. Each replays as live sounded (the folded position alone
    // listed cl_1 a pass later; the anchor against the running count missed
    // it after a wrap: 144 frames off either way).
    struct Case {
        const char* what;
        bool afterWrap;       // cl_2 launched only after the first wrap
        std::int64_t passes;  // passes from the switch's to the capture's
        bool listsFrom;
    };
    const Case cases[] = {{"in the switch's pass", false, 0, true},
                          {"one pass later", false, 1, false},
                          {"two passes later", false, 2, false},
                          {"a switch made after a wrap, in its pass", true, 0, true}};
    for (const Case& k : cases) {
        INFO(k.what);
        Project p;
        twoAudioClips(p, 300000);
        const model::Session s = p.app->head();
        Manual e(s, p.app->projectDir(), kInCallback, 32, 48000 * 16);
        e.engine.setLoop(2.0, 6.0, true);  // 96000-288000
        e.engine.play();
        e.run(100);
        CHECK(e.place(request("tr_1", "cl_1"), model::LaunchQuantize::Bar) == 96000);
        e.run(k.afterWrap ? (288000 + 4000) / 32 : 3500);
        const std::int64_t switched = e.place(request("tr_1", "cl_2"), model::LaunchQuantize::Bar);
        const std::int64_t switchRunning = k.afterWrap ? 384000 : 192000;
        CHECK(switched == switchRunning);
        const std::int64_t running = switchRunning + k.passes * 192000;  // song 192000
        e.run((running + 96) / 32);
        e.engine.service();
        REQUIRE(e.engine.captureLaunches(true));
        e.run(e.done + 1000);
        e.engine.service();
        const auto capture = e.engine.launchCapture();
        REQUIRE(capture);
        INFO("capture from " << capture->startSample << ":" << describe(capture->launches));
        REQUIRE(capture->startSample > 192000);
        REQUIRE(capture->startSample < 192000 + 240);
        REQUIRE(capture->launches.size() == (k.listsFrom ? 2u : 1u));
        CHECK(capture->launches.back().clip == id("cl_2"));
        CHECK(capture->launches.back().runningFrame == 0);
        if (k.listsFrom) CHECK(capture->launches[0].clip == id("cl_1"));
        constexpr std::size_t kN = 9600;  // before the next wrap
        const auto offline = replay(s, p.app->projectDir(), capture->launches, kN,
                                    double(capture->startSample) / 48000);
        const std::uint32_t latency = e.engine.outputLatency();
        e.engine.stop();
        const auto& out = e.backend.capture().channels[0];
        const std::size_t at =
            latency + std::size_t(running - 192000 + capture->startSample);  // its output frame
        INFO(differences(out, at, offline, kN));
        CHECK(maxDiff(out, at, offline, kN) == 0.0);
    }
}

TEST_CASE("a launch on a live track is not listed queued once it plays, anticipative" *
          doctest::description("rt")) {
    // The callback switches a launch on a live track alone; the renderer,
    // with no target of it, marks it done at its next pass. launch.state read
    // after every cycle never says tr_1 plays a clip and has it queued.
    Project p;
    const model::Session s = liveTrack(p);
    Manual e(s, p.app->projectDir(), EngineOptions{.workers = 0}, 32, 48000 * 12);
    e.engine.play();
    e.run(20);
    e.engine.service();
    REQUIRE(tr1Live(e.engine));
    int both = 0, playing = 0;
    for (int k = 0; k < 20; ++k) {
        const char* clip = k % 2 == 0 ? "cl_1" : "cl_2";
        (void)e.place(request("tr_1", clip), model::LaunchQuantize::None);
        for (int c = 0; c < 15; ++c) {
            e.run(e.done + 1);
            e.engine.service();
            for (const TrackLaunch& t : e.engine.launchState())
                if (t.track == id("tr_1") && t.plays == TrackLaunch::Plays::Clip &&
                    t.clip == id(clip)) {
                    ++playing;
                    if (t.queued && t.queued->request.clip == id(clip)) ++both;
                }
        }
    }
    INFO("polls playing the launched clip: " << playing);
    CHECK(playing > 0);
    CHECK(both == 0);
    CHECK(EngineTestAccess::passedPending(e.engine) == 0);
    e.engine.stop();
}

TEST_CASE(
    "a launch on a live track made while the renderer's leave is pending is not counted "
    "as passed, and the capture stays as heard" *
    doctest::description("rt")) {
    // tr_1 live; a seek while playing with the renderer's leave held late
    // (the hook), a capture on and cl_1 launched meanwhile. The renderer,
    // with no target of the launch, passes it in its pending branch; that
    // lacks nothing (the callback switches it), so it is not counted and the
    // capture is not marked.
    Project p;
    const model::Session s = liveTrack(p);
    for (const bool unquantized : {true, false}) {
        INFO(std::string(unquantized ? "unquantized" : "on the bar"));
        Manual e(s, p.app->projectDir(), EngineOptions{.workers = 0}, 32, 48000 * 12);
        e.engine.play();
        e.run(20);
        e.engine.service();
        REQUIRE(tr1Live(e.engine));
        EngineTestAccess::rendererLeaveLate(e.engine, true);
        e.engine.seek(2.5);
        e.run(e.done + 2);
        REQUIRE(e.engine.captureLaunches(true));
        const auto r = request("tr_1", "cl_1");
        const auto q = unquantized ? model::LaunchQuantize::None : model::LaunchQuantize::Bar;
        const auto placed = e.engine.launch(std::span(&r, 1), q);
        REQUIRE(placed);
        CHECK(EngineTestAccess::leavePending(e.engine));
        e.run(e.done + 200);
        EngineTestAccess::rendererLeaveLate(e.engine, false);
        e.run(e.done + 3000);
        e.engine.service();
        CHECK(EngineTestAccess::passedPending(e.engine) == 0);
        CHECK(EngineTestAccess::playStartMissed(e.engine) == 0);
        CHECK(e.node() == "clip cl_1");
        const auto capture = e.engine.launchCapture();
        REQUIRE(capture);
        CHECK_FALSE(capture->facts.launchUnsettled);
        e.engine.stop();
    }
}

TEST_CASE(
    "a launch or capture made at a play start before the first cycle begins where the "
    "transport is, after a seek while stopped, in both executors" *
    doctest::description("rt")) {
    // Played to 2 s, paused, a seek to 5 s that each executor has taken
    // while stopped (the callback's cycles ran), then play and, before the
    // first cycle plays, a capture switched on and cl_1 launched
    // unquantized: both begin at 5 s, or after it where the anticipative
    // executor places them later. (In-callback they began where it last
    // played, 2 s: its launch clock read the position it stores only while
    // playing; the sequence test's seeds 3 and 4.)
    Project p;
    twoAudioClips(p);
    const model::Session s = p.app->head();
    constexpr std::int64_t kTo = 48000 * 5;
    for (const bool ahead : {false, true}) {
        INFO(std::string(ahead ? "anticipative" : "in-callback"));
        Manual e(s, p.app->projectDir(), ahead ? EngineOptions{.workers = 0} : kInCallback, 32,
                 48000 * 12);
        e.engine.play();
        e.run(3000);  // 2 s
        e.engine.service();
        e.engine.pause();
        e.run(e.done + 5);
        e.engine.seek(double(kTo) / 48000);
        e.run(e.done + 5);
        e.engine.service();
        e.engine.play();
        REQUIRE(e.engine.captureLaunches(true));
        const auto r = request("tr_1", "cl_1");
        const auto placed = e.engine.launch(std::span(&r, 1), model::LaunchQuantize::None);
        REQUIRE(placed);
        CHECK(placed->anchorSample >= kTo);
        CHECK(placed->anchorSample < kTo + 48000);
        e.run(e.done + 400);
        e.engine.service();
        e.run(e.done + 2000);
        e.engine.service();
        const auto capture = e.engine.launchCapture();
        REQUIRE(capture);
        // (The anticipative one is placed at the service after the
        // renderer's first block, and begins where that service hears.)
        if (ahead)
            CHECK((capture->startSample >= kTo && capture->startSample < kTo + 48000));
        else
            CHECK(capture->startSample == kTo);
        const auto log = e.engine.launchLog();
        INFO("log:" << describe(log));
        int cl1 = 0;
        for (const LaunchLogEntry& le : log)
            if (le.clip == id("cl_1")) {
                ++cl1;
                CHECK(le.anchorSample == placed->anchorSample);
            }
        CHECK(cl1 == 1);
        CHECK(e.node() == "clip cl_1");
        e.engine.stop();
    }
}

TEST_CASE(
    "a launch made before any of a new stretch is heard goes to the boundary after where it "
    "begins, in both executors, with and without a master playrate" *
    doctest::description("rt")) {
    // Nothing runs between the transport's move and the launch, so the callback
    // cannot have reached the new place: only where the transport goes says
    // where the launch belongs.
    constexpr std::int64_t kTo = 48000 * 5, kNextBar = 48000 * 6;
    enum class Move { SeekPlaying, SeekStopped, Resume };
    for (const double rate : {1.0, 0.75}) {
        Project p;
        twoAudioClips(p);
        if (rate != 1.0)
            p.run("transport.playrate.set", R"({"rate": 0.75, "preserve_pitch": false})");
        const model::Session s = p.app->head();
        for (const bool ahead : {false, true})
            for (const Move move : {Move::SeekPlaying, Move::SeekStopped, Move::Resume}) {
                CAPTURE(rate);
                CAPTURE(ahead);
                CAPTURE(int(move));
                Manual e(s, p.app->projectDir(), ahead ? EngineOptions{.workers = 0} : kInCallback,
                         32, 48000 * 12);
                if (move == Move::Resume) e.engine.seek(double(kTo) / 48000);
                e.engine.play();
                e.run(100);
                e.engine.service();
                if (move != Move::SeekPlaying) {
                    e.engine.pause();
                    e.run(e.done + 5);
                }
                if (move != Move::Resume) e.engine.seek(double(kTo) / 48000);
                if (move != Move::SeekPlaying) e.engine.play();
                const auto r = request("tr_1", "cl_1");
                const auto placed = e.engine.launch(std::span(&r, 1), model::LaunchQuantize::Bar);
                REQUIRE(placed);
                CHECK(placed->anchorSample == kNextBar);
                e.run(e.done + 4000);  // past the bar at either rate
                e.engine.service();
                const auto log = e.engine.launchLog();
                INFO("log:" << describe(log));
                REQUIRE(log.size() == 1);
                CHECK(log[0].anchorSample == kNextBar);
                CHECK(e.node() == "clip cl_1");
                e.engine.stop();
            }
    }
}

TEST_CASE("a launch is placed again when the renderer passes its frame as it is published" *
          doctest::description("rt")) {
    // Placed just after a seek, before the renderer has rendered any of the new
    // stretch. The main thread is then preempted, before the slot can be seen,
    // before it is decided or while it is, while the renderer goes as far as it
    // can, past the frame picked.
    Project p;
    twoAudioClips(p);
    const model::Session s = p.app->head();
    for (const auto preempt :
         {&EngineTestAccess::whileLaunchWritten, &EngineTestAccess::beforeLaunchCommit,
          &EngineTestAccess::whileLaunchCommits}) {
        CAPTURE(preempt == &EngineTestAccess::whileLaunchWritten);
        CAPTURE(preempt == &EngineTestAccess::whileLaunchCommits);
        Manual e(s, p.app->projectDir(), EngineOptions{.workers = 0}, 32, 48000 * 8);
        e.engine.play();
        e.run(100);
        e.engine.service();
        e.engine.holdRenderer(true);
        while (!e.engine.awaitRendererHeld()) {
        }
        e.engine.seek(5);
        struct Preempted {
            Manual* m;
            int calls = 0;
        } preempted{&e};
        preempt(
            e.engine,
            [](void* c) {
                auto& w = *static_cast<Preempted*>(c);
                if (++w.calls > 1) return;
                w.m->engine.holdRenderer(false);
                w.m->settle();
            },
            &preempted);
        const auto r = request("tr_1", "cl_1");
        const auto placed = e.engine.launch(std::span(&r, 1), model::LaunchQuantize::None);
        preempt(e.engine, nullptr, nullptr);
        REQUIRE(placed);
        CHECK(preempted.calls == 2);  // missed there, and placed where it can be reached
        CHECK(placed->stream >= EngineTestAccess::aheadFrames(e.engine));
        e.runPast(placed->stream + 4096);
        e.engine.service();
        const auto log = e.engine.launchLog();
        INFO("log:" << describe(log));
        REQUIRE(log.size() == 1);
        CHECK(log[0].runningFrame == placed->stream);
        CHECK(log[0].anchorSample == placed->anchorSample);
        CHECK(e.node() == "clip cl_1");
        CHECK(EngineTestAccess::passedPending(e.engine) == 0);
        CHECK(e.engine.anticipationMisses() == 0);
        e.engine.stop();
    }
}

TEST_CASE("a launch is taken where it was placed when it is decided as the renderer meets it" *
          doctest::description("rt")) {
    // Found in time, with the renderer still before its frame. The renderer then comes to that
    // frame and reads the launch as undecided, and before it can mark it missed the main thread
    // commits it.
    Project p;
    twoAudioClips(p);
    const model::Session s = p.app->head();
    Manual e(s, p.app->projectDir(), EngineOptions{.workers = 0}, 32, 48000 * 8);
    e.engine.play();
    e.run(100);
    e.engine.service();
    e.engine.holdRenderer(true);
    while (!e.engine.awaitRendererHeld()) {
    }
    e.engine.seek(5);
    struct Meeting {
        Engine& engine;
        std::atomic<bool> met{false}, decided{false};
    } meeting{e.engine};
    EngineTestAccess::onPendingLaunchMet(
        e.engine,
        [](void* c) {
            auto& m = *static_cast<Meeting*>(c);
            const rt::ScopedSanctionedSyscall waits;
            m.met = true;
            m.met.notify_all();
            m.decided.wait(false);
        },
        &meeting);
    EngineTestAccess::whileLaunchCommits(
        e.engine,
        [](void* c) {
            auto& m = *static_cast<Meeting*>(c);
            m.engine.holdRenderer(false);
            m.met.wait(false);
        },
        &meeting);
    const auto r = request("tr_1", "cl_1");
    const auto placed = e.engine.launch(std::span(&r, 1), model::LaunchQuantize::None);
    EngineTestAccess::whileLaunchCommits(e.engine, nullptr, nullptr);
    meeting.decided = true;
    meeting.decided.notify_all();
    REQUIRE(placed);
    e.runPast(placed->stream + 48000);
    e.engine.service();
    const auto log = e.engine.launchLog();
    INFO("log:" << describe(log));
    REQUIRE(log.size() == 1);
    CHECK(log[0].runningFrame == placed->stream);
    CHECK(log[0].anchorSample == placed->anchorSample);
    CHECK(e.engine.anticipationMisses() == 0);
    e.engine.stop();
}

TEST_CASE("a launch made as the renderer begins a new stretch is not placed by the one before" *
          doctest::description("rt")) {
    // The renderer has read far into the first stretch, further than anything is played of the
    // second when the launch comes.
    Project p;
    twoAudioClips(p);
    const model::Session s = p.app->head();
    Manual e(s, p.app->projectDir(), EngineOptions{.workers = 0}, 32, 48000 * 8);
    e.engine.play();
    e.run(3000);
    e.engine.service();
    struct Beginning {
        std::atomic<bool> met{false}, placed{false};
    } beginning;
    EngineTestAccess::onLaunchEpochStored(
        e.engine,
        [](void* c) {
            auto& b = *static_cast<Beginning*>(c);
            const rt::ScopedSanctionedSyscall waits;
            b.met = true;
            b.met.notify_all();
            b.placed.wait(false);
        },
        &beginning);
    e.engine.seek(5);
    beginning.met.wait(false);
    const auto r = request("tr_1", "cl_1");
    const auto placed = e.engine.launch(std::span(&r, 1), model::LaunchQuantize::None);
    beginning.placed = true;
    beginning.placed.notify_all();
    REQUIRE(placed);
    CHECK(placed->stream == 1024);
    CHECK(placed->anchorSample == 48000 * 5 + 1024);
    e.runPast(placed->stream + 48000);
    e.engine.service();
    const auto log = e.engine.launchLog();
    INFO("log:" << describe(log));
    REQUIRE(log.size() == 1);
    CHECK(log[0].anchorSample == placed->anchorSample);
    e.engine.stop();
}

TEST_CASE("the renderer holds for a launch published as it is about to pass its frame" *
          doctest::description("rt")) {
    // After a seek the renderer doesn't know what was heard before it until the callback's next
    // cycle, and holds before any launch. cl_1 is placed before anything of the new stretch is
    // rendered, on its frame 1024, and published after the renderer rendered up to there and saw
    // nothing to hold for.
    Project p;
    twoAudioClips(p);
    const model::Session s = p.app->head();
    Manual e(s, p.app->projectDir(), EngineOptions{.workers = 0}, 32, 48000 * 12);
    e.engine.play();
    e.run(100);
    e.engine.service();
    e.engine.holdRenderer(true);
    while (!e.engine.awaitRendererHeld()) {
    }
    EngineTestAccess::rendererLeaveLate(e.engine, true);
    e.engine.seek(5);
    struct Renderer {
        Engine& engine;
        std::atomic<int> blocks{0};
        std::atomic<bool> goOn{false};
    } renderer{e.engine};
    EngineTestAccess::beforeRenderedBlock(
        e.engine,
        [](void* c) {
            auto& r = *static_cast<Renderer*>(c);
            if (++r.blocks != 2) return;
            const rt::ScopedSanctionedSyscall waits;
            r.blocks.notify_all();
            r.goOn.wait(false);
        },
        &renderer);
    EngineTestAccess::whileLaunchWritten(
        e.engine,
        [](void* c) {
            auto& r = *static_cast<Renderer*>(c);
            r.engine.holdRenderer(false);
            for (int now = r.blocks; now < 2; now = r.blocks) r.blocks.wait(now);
        },
        &renderer);
    const auto r = request("tr_1", "cl_1");
    const auto placed = e.engine.launch(std::span(&r, 1), model::LaunchQuantize::None);
    EngineTestAccess::whileLaunchWritten(e.engine, nullptr, nullptr);
    CHECK(EngineTestAccess::leavePending(e.engine));
    renderer.goOn = true;
    renderer.goOn.notify_all();
    REQUIRE(placed);
    CHECK(placed->stream == 1024);
    e.run(e.done + 1);
    EngineTestAccess::rendererLeaveLate(e.engine, false);
    e.runPast(placed->stream + 48000);
    e.engine.service();
    const auto log = e.engine.launchLog();
    INFO("log:" << describe(log));
    REQUIRE(log.size() == 1);
    CHECK(log[0].anchorSample == placed->anchorSample);
    CHECK(e.engine.anticipationMisses() == 0);
    e.engine.stop();
}

TEST_CASE("a scene stays together when the renderer passes one track's frame as it is published" *
          doctest::description("rt")) {
    // tr_1 is armed, so the callback plays its clip and could take the launch where it was placed.
    // The renderer, which plays tr_2's, is past that frame by the time the launch is decided.
    Project p;
    (void)sceneOfTwo(p);
    p.run("track.set", R"({"track": "tr_1", "armed": true, "record_midi": "*", "monitor": "on"})");
    const model::Session s = p.app->head();
    Manual e(s, p.app->projectDir(), EngineOptions{.workers = 0}, 32, 48000 * 8);
    e.engine.play();
    e.run(100);
    e.engine.service();
    REQUIRE(tr1Live(e.engine));
    e.engine.holdRenderer(true);
    while (!e.engine.awaitRendererHeld()) {
    }
    e.engine.seek(5);
    EngineTestAccess::beforeLaunchCommit(
        e.engine,
        [](void* c) {
            auto& m = *static_cast<Manual*>(c);
            m.engine.holdRenderer(false);
            m.settle();
        },
        &e);
    const LaunchRequest scene[] = {request("tr_1", "cl_1"), request("tr_2", "cl_3")};
    const auto placed = e.engine.launch(scene, model::LaunchQuantize::None);
    EngineTestAccess::beforeLaunchCommit(e.engine, nullptr, nullptr);
    REQUIRE(placed);
    e.runPast(placed->stream + 4096);
    e.engine.service();
    e.runPast(placed->stream + 48000);
    e.engine.service();
    startedTogether(e.engine, placed->anchorSample);
    e.engine.stop();
}

TEST_CASE("a scene's tracks start together when an executor passes their frame as they are taken" *
          doctest::description("rt")) {
    // Found in time, and the main thread is then held up: before the scene is taken, or with the
    // first of its tracks committed and the second not. The executor meanwhile goes past the frame.
    Project p;
    const model::Session s = sceneOfTwo(p);
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}})
        for (const auto heldUp :
             {&EngineTestAccess::whileLaunchCommits, &EngineTestAccess::afterLaunchCommit}) {
            CAPTURE(options.anticipative);
            CAPTURE(heldUp == &EngineTestAccess::afterLaunchCommit);
            Manual e(s, p.app->projectDir(), options, 32, 48000 * 8);
            e.engine.play();
            e.run(100);
            e.engine.service();
            if (options.anticipative) {
                e.engine.holdRenderer(true);
                while (!e.engine.awaitRendererHeld()) {
                }
                e.engine.seek(5);
            }
            struct HeldUp {
                Manual* m;
                int calls = 0;
            } main{&e};
            heldUp(
                e.engine,
                [](void* c) {
                    auto& h = *static_cast<HeldUp*>(c);
                    if (++h.calls > 1) return;
                    if (h.m->anticipative) {
                        h.m->engine.holdRenderer(false);
                        h.m->settle();
                    } else {
                        h.m->run(h.m->done + 4);
                    }
                },
                &main);
            const LaunchRequest scene[] = {request("tr_1", "cl_1"), request("tr_2", "cl_3")};
            const auto placed = e.engine.launch(scene, model::LaunchQuantize::None);
            heldUp(e.engine, nullptr, nullptr);
            REQUIRE(placed);
            CHECK(main.calls >= 1);
            e.engine.service();
            e.runPast(placed->stream + 48000);
            e.engine.service();
            startedTogether(e.engine, placed->anchorSample);
            CHECK(EngineTestAccess::launchesQueued(e.engine) == 0);
            CHECK(EngineTestAccess::passedPending(e.engine) == 0);
            e.engine.stop();
        }
}

TEST_CASE("a scene that a seek takes back before it was heard is placed again together" *
          doctest::description("rt")) {
    // Rendered ahead at its frame and not heard yet. The second clip needs a lead of 64 frames for
    // its effect. With the first track armed, the callback plays that one and had not come to it.
    for (const bool armed : {false, true}) {
        CAPTURE(armed);
        Project p;
        (void)sceneOfTwo(p);
        auto fx = j(R"({"plugin": "com.suppleaudio.test.gain"})");
        fx["take"] = takeOf(p, "cl_3");
        auto patch = j(R"({"patch": {"params": {"latency": "short"}}})");
        patch["fx"] = p.runArgs("fx.add", fx)["fx"].asString();
        p.runArgs("fx.patch.merge", patch);
        if (armed)
            p.run("track.set",
                  R"({"track": "tr_1", "armed": true, "record_midi": "*", "monitor": "on"})");
        Manual e(p.app->head(), p.app->projectDir(), EngineOptions{.workers = 0}, 32, 48000 * 8);
        e.engine.play();
        e.run(100);
        e.engine.service();
        CHECK(tr1Live(e.engine) == armed);
        const LaunchRequest scene[] = {request("tr_1", "cl_1"), request("tr_2", "cl_3")};
        const auto first = e.engine.launch(scene, model::LaunchQuantize::None);
        REQUIRE(first);
        e.settle();
        CHECK(EngineTestAccess::playedStream(e.engine) < first->stream);
        e.engine.seek(3);
        e.run(e.done + 1);
        e.engine.service();
        e.run(e.done + 4);
        e.engine.service();
        e.run(e.done + 3000);
        e.engine.service();
        const auto log = e.engine.launchLog();
        INFO("log:" << describe(log));
        REQUIRE(log.size() == 2);
        CHECK(log[0].anchorSample >= 48000 * 3);
        startedTogether(e.engine, log[0].anchorSample);
        e.engine.stop();
    }
}

TEST_CASE("a launch that a seek takes back stays taken back on a track that is armed beside it" *
          doctest::description("rt")) {
    // Rendered ahead at its frame and not heard yet, as the track is armed: the renderer hands its
    // node to the callback, which takes it only in the epoch the seek begins. What it was launched
    // with is no more heard there than on a track the renderer keeps. In either order: armed after
    // the seek, the renderer has taken it back itself.
    for (const bool seekFirst : {false, true}) {
        CAPTURE(seekFirst);
        Project p;
        twoAudioClips(p);
        const model::Session before = p.app->head();
        p.run("track.set",
              R"({"track": "tr_1", "armed": true, "record_midi": "*", "monitor": "on"})");
        const model::Session after = p.app->head();
        Manual e(before, p.app->projectDir(), EngineOptions{.workers = 0}, 32, 48000 * 8);
        e.engine.play();
        e.run(100);
        e.settle();  // all rendered that may be: the launch is as far ahead
        const std::int64_t unheard = e.place(request("tr_1", "cl_1"), model::LaunchQuantize::None);
        e.run(e.done + 100);
        e.settle();
        CHECK(EngineTestAccess::playedStream(e.engine) < unheard);
        CHECK(e.node() == "clip cl_1");
        if (seekFirst) e.engine.seek(3);
        REQUIRE(e.engine.load(after, p.app->projectDir()));
        REQUIRE(e.engine.awaitPlan());  // the renderer has taken it
        REQUIRE(tr1Live(e.engine));
        if (!seekFirst) {
            CHECK(e.node() == "clip cl_1");
            e.engine.seek(3);
        }
        e.run(e.done + 1);
        CHECK(e.node() == "arrangement");
        for (int k = 0; k < 40; ++k) {
            e.engine.service();
            e.run(e.done + 30);
        }
        e.engine.service();
        const auto log = e.engine.launchLog();
        INFO("log:" << describe(log));
        REQUIRE(log.size() == 1);  // placed again
        CHECK(log[0].anchorSample >= 48000 * 3);
        CHECK(e.node() == "clip cl_1");
        e.engine.stop();
    }
}

TEST_CASE("a launch that no attempt could place says so, and names its frame once it has one" *
          doctest::description("rt")) {
    // The main thread stands still before each attempt is decided, for longer than the frame it
    // picked was away: every one is past when the executor could take it.
    Project p;
    twoAudioClips(p);
    const model::Session s = p.app->head();
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
        CAPTURE(options.anticipative);
        Manual e(s, p.app->projectDir(), options, 32, 48000 * 8);
        e.engine.play();
        e.run(100);
        e.engine.service();
        struct Late {
            Manual* m;
            int calls = 0;
        } late{&e};
        EngineTestAccess::beforeLaunchCommit(
            e.engine,
            [](void* c) {
                auto& w = *static_cast<Late*>(c);
                ++w.calls;
                w.m->run(w.m->done + 1000);
            },
            &late);
        const auto r = request("tr_1", "cl_1");
        const auto placed = e.engine.launch(std::span(&r, 1), model::LaunchQuantize::None);
        EngineTestAccess::beforeLaunchCommit(e.engine, nullptr, nullptr);
        REQUIRE(placed);
        CHECK(late.calls == 3);
        CHECK(placed->placing);
        const auto queued = [&]() -> std::optional<LaunchPending> {
            for (const auto& t : e.engine.launchState())
                if (t.track == id("tr_1")) return t.queued;
            return {};
        };
        const auto waiting = queued();
        REQUIRE(waiting);
        CHECK(waiting->placed.placing);

        e.engine.service();
        auto found = queued();
        // The renderer may take it as soon as it is placed. The next service reads that it has.
        if (!found) {
            e.engine.service();
            found = queued();
        }
        REQUIRE(found);
        CHECK_FALSE(found->placed.placing);
        CHECK(found->placed.anchorSample > placed->anchorSample);
        e.runPast(found->placed.stream + 4096);
        e.engine.service();
        const auto log = e.engine.launchLog();
        INFO("log:" << describe(log));
        REQUIRE(log.size() == 1);
        CHECK(log[0].anchorSample == found->placed.anchorSample);
        CHECK(e.node() == "clip cl_1");
        e.engine.stop();
    }
}

TEST_CASE("a playrate moved before a launch's stretch is heard moves the launch's frame with it" *
          doctest::description("rt")) {
    Project p;
    twoAudioClips(p);
    p.run("transport.playrate.set", R"({"rate": 0.75, "preserve_pitch": false})");
    const model::Session before = p.app->head();
    p.run("transport.playrate.set", R"({"rate": 0.6, "preserve_pitch": false})");
    const model::Session slower = p.app->head();
    for (const bool ahead : {false, true}) {
        CAPTURE(ahead);
        Manual e(before, p.app->projectDir(), ahead ? EngineOptions{.workers = 0} : kInCallback, 32,
                 48000 * 12);
        e.engine.play();
        e.run(100);
        e.engine.service();
        e.engine.seek(5);
        const auto r = request("tr_1", "cl_1");
        const auto placed = e.engine.launch(std::span(&r, 1), model::LaunchQuantize::Bar);
        REQUIRE(placed);
        REQUIRE(e.engine.load(slower, p.app->projectDir()));
        e.engine.service();
        const auto waiting = e.engine.launchesPending();
        REQUIRE(waiting.size() == 1);
        CHECK(waiting[0].placed.anchorSample == placed->anchorSample);
        CHECK(waiting[0].placed.stream > placed->stream);  // the same bar, reached later
        e.engine.stop();
    }
}

TEST_CASE(
    "a newest launch an edit makes unplayable cancels only itself: a replaced launch that"
    " was heard plays on, an unheard one stays dropped" *
    doctest::description("rt")) {
    // tr_1 cl_1 launched with the renderer settled, run 1 or 6 cycles (heard
    // or not, by executor: the renderer applies it ahead) or past its switch
    // (heard by both), a seek, then the newest launch on Bar:
    // tr_1 cl_2 alone or with tr_2 cl_4, and cl_2 removed by an edit before
    // any service. Whatever was heard of cl_1 keeps playing (the log says
    // whether it was), what was not stays dropped (the arrangement), and the
    // dropped cl_2 takes nothing else with it: tr_2 still switches to cl_4.
    Project p;
    twoAudioClips(p);
    p.run("track.add", R"({"name": "Second"})");
    for (const char* scene : {"sc_1", "sc_2"}) {
        auto args = j(R"({"track": "tr_2"})");
        args["scene"] = scene;
        args["audio_file"] = p.ramp((std::string("tr2-") + scene + ".wav").c_str(), 36000).string();
        p.runArgs("clip.add", args);
    }
    const model::Session s = p.app->head();
    for (const bool ahead : {false, true})
        for (const int cycles : {1, 6, 0})  // 0: past its switch
            for (const bool both : {false, true}) {
                INFO(std::string(ahead ? "anticipative" : "in-callback")
                     << ", "
                     << (cycles ? std::to_string(cycles) + " cycles"
                                : std::string("past its switch"))
                     << " before the seek" << std::string(both ? ", with tr_2" : ""));
                Manual e(s, p.app->projectDir(), ahead ? EngineOptions{.workers = 0} : kInCallback,
                         32, 48000 * 12);
                e.engine.play();
                e.run(20);
                e.engine.service();
                const std::uint64_t before = EngineTestAccess::epoch(e.engine);
                const LaunchRequest r1 = request("tr_1", "cl_1");
                e.settle();
                const auto first =
                    requireValue(e.engine.launch(std::span(&r1, 1), model::LaunchQuantize::None));
                if (cycles)
                    e.run(e.done + cycles);
                else
                    e.runPast(first.stream);
                e.engine.seek(2.5);
                e.run(e.done + 2);
                std::vector<LaunchRequest> newest{request("tr_1", "cl_2")};
                if (both) newest.push_back(request("tr_2", "cl_4"));
                REQUIRE(e.engine.launch(newest, model::LaunchQuantize::Bar));
                p.run("clip.remove", R"({"clip": "cl_2"})");
                REQUIRE(e.engine.load(p.app->head(), p.app->projectDir()));
                e.run(e.done + 2);
                e.engine.service();
                e.run(e.done + 400);
                e.engine.service();
                e.run(e.done + 3500);  // past the next bar
                e.engine.service();
                bool heard = false;
                for (const LaunchLogEntry& le : e.engine.launchLog())
                    if (le.track == id("tr_1") && le.clip == id("cl_1") && le.epoch == before)
                        heard = true;
                INFO("cl_1 heard: " << heard << "; log tr_1 " << tr1From(e.engine, 0));
                if (!cycles) CHECK(heard);  // both executors heard it by then
                CHECK(e.plays() == std::string(heard ? "clip cl_1" : "arrangement"));
                CHECK(e.node() == e.plays());
                CHECK(tr1From(e.engine, 0).find("cl_2") == std::string::npos);
                if (both) {
                    std::string tr2;
                    for (const auto& t : e.engine.launchState())
                        if (t.track == id("tr_2") && t.plays == TrackLaunch::Plays::Clip)
                            tr2 = t.clip.str();
                    CHECK(tr2 == "cl_4");
                }
                CHECK(e.engine.launchesPending().empty());
                CHECK(EngineTestAccess::slotsHeld(e.engine) == 0);
                e.engine.stop();
                REQUIRE(p.app->history().undo());  // cl_2 back for the next case
            }
}

TEST_CASE(
    "a launch frees the launches still waiting on its track, and launch.state lists only "
    "it, with the renderer's leave held late too" *
    doctest::description("rt")) {
    // cl_1 then cl_2 on Bar on tr_1 with no cycle between: one slot held
    // (cl_2 takes cl_1's waiting slot), only cl_2 listed and played. Then,
    // anticipative with the renderer's leave held late: cl_1 unquantized,
    // applied ahead by the renderer, a seek (its leave pending, so cl_1 is
    // neither heard nor voided yet, and cl_2 cannot free it), and cl_2 on
    // Bar: launch.state lists cl_2 alone, not cl_1 it replaced, and cl_2
    // plays.
    Project p;
    twoAudioClips(p);
    const model::Session s = p.app->head();
    const auto tr1Waiting = [](const Engine& engine) {
        std::string out;
        for (const auto& w : engine.launchesPending())
            if (w.request.track == id("tr_1"))
                out += (out.empty() ? "" : " ") + w.request.clip.str();
        return out;
    };
    for (const bool ahead : {false, true}) {
        INFO(std::string(ahead ? "anticipative" : "in-callback"));
        Manual e(s, p.app->projectDir(), ahead ? EngineOptions{.workers = 0} : kInCallback, 32,
                 48000 * 8);
        e.engine.play();
        e.run(20);
        e.engine.service();
        (void)e.place(request("tr_1", "cl_1"), model::LaunchQuantize::Bar);
        const LaunchRequest r2 = request("tr_1", "cl_2");
        REQUIRE(e.engine.launch(std::span(&r2, 1), model::LaunchQuantize::Bar));
        CHECK(EngineTestAccess::slotsHeld(e.engine) == 1);
        CHECK(tr1Waiting(e.engine) == "cl_2");
        e.run(e.done + 3500);  // past the bar
        e.engine.service();
        CHECK(e.plays() == "clip cl_2");
        CHECK(tr1From(e.engine, 0) == "cl_2");
        e.engine.stop();
    }
    {
        INFO("anticipative, the renderer's leave held late");
        Manual e(s, p.app->projectDir(), EngineOptions{.workers = 0}, 32, 48000 * 8);
        e.engine.play();
        e.run(20);
        e.engine.service();
        EngineTestAccess::rendererLeaveLate(e.engine, true);
        const LaunchRequest r1 = request("tr_1", "cl_1");
        e.settle();
        REQUIRE(e.engine.launch(std::span(&r1, 1), model::LaunchQuantize::None));
        // Applied ahead by the renderer, not yet heard (by condition, a cycle
        // at a time, each followed by a settle: a full renderer applies it
        // once a cycle has made room and it renders the next block, within a
        // render block of cycles; its switch is then about the render-ahead
        // span ahead of the callback).
        const int bound = int(EngineOptions{}.renderBlock / e.block) + 2;
        for (int i = 0; i < bound && !EngineTestAccess::appliedAhead(e.engine, id("tr_1").n); ++i) {
            e.run(e.done + 1);
            e.settle();
        }
        REQUIRE(EngineTestAccess::appliedAhead(e.engine, id("tr_1").n));
        e.engine.seek(2.5);
        e.run(e.done + 2);
        REQUIRE(EngineTestAccess::leavePending(e.engine));
        const LaunchRequest r2 = request("tr_1", "cl_2");
        REQUIRE(e.engine.launch(std::span(&r2, 1), model::LaunchQuantize::Bar));
        CHECK(tr1Waiting(e.engine) == "cl_2");
        EngineTestAccess::rendererLeaveLate(e.engine, false);
        e.run(e.done + 3500);
        e.engine.service();
        CHECK(e.plays() == "clip cl_2");
        CHECK(e.node() == e.plays());
        e.engine.stop();
    }
}

TEST_CASE(
    "anticipative, with a live track, a capture switched on just after a seek while "
    "playing begins at its song position" *
    doctest::description("rt")) {
    // tr_1 live (liveTrack): the callback renders it and publishes the heard
    // clock, whose count is the epoch's start plus its stream frame. The
    // start was set only by the consumed first chunk of the epoch, after
    // the live render's publish: a capture placed in between began at the
    // previous epoch's count (here the play from 0: its stream frame).
    // Switched on 0 to 4 cycles after the seek to 2.5 s, it begins there.
    constexpr std::int64_t kTo = 120000;
    for (int k = 0; k <= 4; ++k) {
        INFO("switched on " << k << " cycles after the seek");
        Project p;
        const model::Session s = liveTrack(p);
        Manual e(s, p.app->projectDir(), EngineOptions{.workers = 0}, 32, 48000 * 8);
        e.engine.play();
        e.run(300);
        e.engine.service();
        REQUIRE(tr1Live(e.engine));
        e.engine.seek(double(kTo) / 48000);
        e.run(e.done + k);
        REQUIRE(e.engine.captureLaunches(true));
        std::optional<LaunchCapture> capture = e.engine.launchCapture();
        for (int again = 0; again < 64 && !(capture && capture->placed); ++again) {
            e.run(e.done + 1);
            e.engine.service();
            capture = e.engine.launchCapture();
        }
        REQUIRE(capture);
        REQUIRE(capture->placed);
        CHECK(capture->startSample >= kTo);
        CHECK(capture->startSample < kTo + 48000);
        e.engine.stop();
    }
}

TEST_CASE(
    "anticipative, a renderer holding for its leave counts as rendered only until the "
    "callback enters an epoch after it held" *
    doctest::description("rt")) {
    // Playing with a launch heard, the renderer's leave held late (the test
    // hook: as a timed-out wait leaves it), pause, a seek off the bar, an
    // unquantized launch for the play start at once, play: the renderer
    // holds before the launch. Released before the callback's first cycle,
    // it holds again: the end it waits for is not recorded yet. The
    // callback's first cycle records it, while the renderer is kept from
    // looking (holdRenderer): the hold decided before that entry is not
    // known any more, so awaitRendered does not take it for full (it did,
    // and a test played its pre-roll through, the launch not yet logged).
    // Then the launch is logged once at the play start, anchored at the
    // seek.
    Project p;
    twoAudioClips(p, 300000);
    const model::Session s = p.app->head();
    Manual e(s, p.app->projectDir(), EngineOptions{.workers = 0}, 32, 48000 * 4);
    e.engine.play();
    e.run(40);
    (void)e.place(request("tr_1", "cl_2"), model::LaunchQuantize::None);
    e.run(340);
    e.engine.service();
    EngineTestAccess::rendererLeaveLate(e.engine, true);
    e.engine.pause();
    const std::int64_t to = 37500 + 375 * 7;  // off the bar
    e.engine.seek(double(to) / 48000);
    const LaunchRequest r = request("tr_1", "cl_1");
    const auto placed =
        requireValue(e.engine.launch(std::span(&r, 1), model::LaunchQuantize::None));
    e.engine.play();
    // Held for the launch (awaitRendered says so), then released, and held
    // again: no cycle has run since the pause.
    REQUIRE(e.engine.awaitRendered(4096));
    REQUIRE(EngineTestAccess::rendererLaunchHeld(e.engine));
    EngineTestAccess::rendererLeaveLate(e.engine, false);
    REQUIRE(e.engine.awaitRendered(4096));
    REQUIRE(EngineTestAccess::rendererLaunchHeld(e.engine));
    CHECK(EngineTestAccess::playedStream(e.engine) == 0);
    // Kept from looking again, the renderer cannot settle or render: the
    // callback's cycle records the end, and the hold is no longer known.
    e.engine.holdRenderer(true);
    REQUIRE(e.engine.awaitRendererHeld());
    e.backend.run(1);
    ++e.done;
    CHECK(EngineTestAccess::playedStream(e.engine) == 0);  // its pre-roll
    // (Decided by state: the renderer renders nothing while held, so no
    // bound makes this true.)
    CHECK_FALSE(e.engine.awaitRendered(4096, 0.2));
    e.engine.holdRenderer(false);
    e.run(e.done + 200);
    e.engine.service();
    int entries = 0;
    for (const LaunchLogEntry& le : e.engine.launchLog())
        if (le.epoch == placed.epoch && le.clip == r.clip) {
            ++entries;
            CHECK(le.runningFrame == placed.stream);
            CHECK(le.anchorSample == to);
        }
    CHECK(entries == 1);
    CHECK(EngineTestAccess::playedStream(e.engine) > 0);
    CHECK(EngineTestAccess::passedPending(e.engine) == 0);
    CHECK(EngineTestAccess::playStartMissed(e.engine) == 0);
    e.engine.stop();
}

TEST_CASE(
    "a launch waiting at a seek inside the lookahead before its boundary lands on that "
    "boundary, on both executors, with the renderer refilled before any service" *
    doctest::description("rt")) {
    // cl_2 on Bar, its boundary B ahead; played to within the render-ahead
    // span before B (applied ahead by the renderer) or to just outside it
    // (committed, not applied); a seek to where the callback is; the
    // renderer settled (it refills its whole span, past B, unless it holds)
    // before any service; then the service. The launch switches at B's song
    // frame on both executors, the run sounds as its log replays, and no
    // hold was given up.
    Project p;
    twoAudioClips(p, 300000);
    const model::Session s = p.app->head();
    struct Landed {
        std::int64_t anchor = -1, sinceSeek = -1;
    };
    for (const bool applied : {true, false}) {
        Landed landed[2];
        for (const bool ahead : {false, true}) {
            const std::string what =
                std::string(ahead ? "anticipative" : "in-callback") +
                (applied ? ", applied ahead" : ", outside the span (committed)");
            INFO(what);
            Manual e(s, p.app->projectDir(), ahead ? EngineOptions{.workers = 0} : kInCallback, 32,
                     48000 * 8);
            e.engine.play();
            e.run(20);
            e.engine.service();
            e.settle();
            const std::int64_t at = e.place(request("tr_1", "cl_2"), model::LaunchQuantize::Bar);
            const auto queued = e.engine.launchesPending();
            REQUIRE(queued.size() == 1);
            const std::int64_t anchor = queued[0].placed.anchorSample;
            // Applied ahead: the settled renderer is at least its span ahead.
            e.runPast(at - (applied ? 8000 : 12000));
            e.settle();
            if (ahead) CHECK(EngineTestAccess::appliedAhead(e.engine, id("tr_1").n) == applied);
            const std::uint64_t before = EngineTestAccess::epoch(e.engine);
            const double where = e.engine.transport().seconds;
            const std::int64_t seekDone = e.done;
            e.engine.seek(where);
            e.settle();         // refilled, or held, before any service
            e.run(e.done + 2);  // the callback enters the new epoch
            e.settle();
            e.engine.service();  // the verdict in, placed again
            e.runPast(EngineTestAccess::playedStream(e.engine) + 20000);
            e.engine.service();
            std::vector<LaunchLogEntry> after;
            for (const LaunchLogEntry& le : e.engine.launchLog())
                if (le.epoch > before) after.push_back(le);
            std::string pending;
            for (const auto& w : e.engine.launchesPending())
                pending += " " + w.request.clip.str() + "@" + std::to_string(w.placed.epoch) + ":" +
                           std::to_string(w.placed.stream) + "/" +
                           std::to_string(w.placed.anchorSample);
            INFO("queued at " << at << " anchor " << anchor << "; epoch before " << before
                              << "; log tr_1 " << tr1From(e.engine, 0) << "; pending" << pending
                              << "; played " << EngineTestAccess::playedStream(e.engine)
                              << " epoch " << EngineTestAccess::epoch(e.engine));
            CHECK(after.size() == 1);
            if (after.size() != 1) {
                e.engine.stop();
                continue;
            }
            CHECK(after[0].clip == id("cl_2"));
            CHECK(after[0].anchorSample == anchor);  // the boundary it was queued for
            landed[ahead] = {after[0].anchorSample, after[0].runningFrame};
            CHECK(EngineTestAccess::launchAgainOutlasted(e.engine) == 0);
            CHECK(EngineTestAccess::passedPending(e.engine) == 0);
            CHECK(EngineTestAccess::playStartMissed(e.engine) == 0);
            CHECK(e.engine.anticipationMisses() == 0);
            CHECK(e.plays() == "clip cl_2");
            CHECK(e.node() == e.plays());
            // As its log replays from the seek: the epoch's first heard frame
            // follows the cycles it played none of (a pre-roll).
            const std::int64_t played = EngineTestAccess::playedStream(e.engine);
            const std::int64_t silent = (e.done - seekDone) * 32 - played;
            const std::size_t from =
                std::size_t(e.engine.outputLatency()) + std::size_t(seekDone * 32 + silent);
            const std::size_t frames = std::size_t(played - 4096);
            const auto out = e.backend.capture().channels[0];
            const auto offline = replay(s, p.app->projectDir(), after, frames, where);
            REQUIRE(out.size() >= from + frames);
            CHECK(maxDiff(out, from, offline, frames) == 0.0);
            e.engine.stop();
        }
        // Both executors land it on the same frame of the new epoch.
        CHECK(landed[0].anchor == landed[1].anchor);
        CHECK(landed[0].sinceSeek == landed[1].sinceSeek);
    }
}

TEST_CASE("a renderer holding for a launch placed again lets go when its reason goes" *
          doctest::description("rt")) {
    // Held before B (applied ahead, a seek inside the span, no service):
    // a newer launch on the track (the slot replaced), an edit removing its
    // clip (unplayable) or its track, a stop, a pause: each lets the
    // renderer go (it renders its span again, or stops), and none counts a
    // hold given up. engine.stop returns while it holds.
    enum class Reason { Replaced, ClipRemoved, TrackRemoved, Paused, Stopped };
    for (const Reason why : {Reason::Replaced, Reason::ClipRemoved, Reason::TrackRemoved,
                             Reason::Paused, Reason::Stopped}) {
        INFO("reason " << int(why));
        Project p;
        twoAudioClips(p, 300000);
        p.run("track.add", R"({"name": "Second"})");
        Manual e(p.app->head(), p.app->projectDir(), EngineOptions{.workers = 0}, 32, 48000 * 8);
        e.engine.play();
        e.run(20);
        e.engine.service();
        e.settle();
        const std::int64_t at = e.place(request("tr_1", "cl_2"), model::LaunchQuantize::Bar);
        e.runPast(at - 8000);
        e.settle();
        REQUIRE(EngineTestAccess::appliedAhead(e.engine, id("tr_1").n));
        e.engine.seek(e.engine.transport().seconds);
        e.settle();
        e.run(e.done + 2);
        e.settle();
        REQUIRE(EngineTestAccess::rendererAgainHeld(e.engine));
        switch (why) {
            case Reason::Replaced:
                (void)e.place(request("tr_1", "cl_1"), model::LaunchQuantize::Bar);
                break;
            case Reason::ClipRemoved:
                p.run("clip.remove", R"({"clip": "cl_2"})");
                REQUIRE(e.engine.load(p.app->head(), p.app->projectDir()));
                e.engine.service();
                break;
            case Reason::TrackRemoved:
                p.run("track.remove", R"({"track": "tr_1"})");
                REQUIRE(e.engine.load(p.app->head(), p.app->projectDir()));
                e.engine.service();
                break;
            case Reason::Paused:
                e.engine.pause();
                break;
            case Reason::Stopped:
                e.engine.stop();  // returns while held
                CHECK(EngineTestAccess::launchAgainOutlasted(e.engine) == 0);
                continue;
        }
        e.settle();
        CHECK_FALSE(EngineTestAccess::rendererAgainHeld(e.engine));
        if (why != Reason::Paused) CHECK(e.engine.renderedAhead() >= 9600);
        CHECK(EngineTestAccess::launchAgainOutlasted(e.engine) == 0);
        e.engine.stop();
    }
}
