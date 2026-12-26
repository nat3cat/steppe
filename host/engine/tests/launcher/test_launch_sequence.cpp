// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Launches (clips, returns, stops, scenes; audio and MIDI, a Notes feed
// following the MIDI track), stops, seeks, the transport loop, plan swaps,
// plays, services or none, late renderer leaves and captures (ended by
// turning them off, a seek, a stop or a loop change) in seeded sequences, run
// on both executors in lockstep, with the launch invariants checked after
// every step (ADR-0097): launch.state agrees with what the node plays, and on
// both executors; what a track plays, settled, is the newest launch made on
// it; no launch is refused while few are pending; a slot is held only while
// its launch waits or its switch is ahead; each epoch sounds as its log
// replays, and as the other executor's where their logs agree; a capture that
// is as heard sounds as its own replay. The steps come from a fixed seed (no
// clock decides them), and the anticipative renderer is let run until it can
// hold no more before every step's actions and every service, so a run
// repeats from its seed on both executors (checked, a live seed too). So it is
// before every launch, and before a capture is read after a relocation, which
// is a service too: a launch is placed past what the renderer has rendered. A
// failure prints the seed and the step. No check here may decide by thread
// timing: the anticipative engine's cycles play only what the renderer has
// rendered, a cycle with nothing rendered while playing runs with the
// renderer held (one pre-roll cycle on every run), and the late-leave hook,
// released, is waited on before the next cycle (runRendered: under load a
// seed's repeat once differed by a cycle at play starts, the logs equal). A
// service places a launch taken back unheard again at the renderer's horizon,
// so it too waits for the renderer to settle (one run straight after a step's
// cycles placed it a render block early or late, as the renderer's thread had
// got). The timings a device gives that this rules out are driven by hook
// instead, from a second generator of the seed (so the steps stay those of
// the seed): a late leave released with the renderer held part of the way
// ahead, and cycles run after a release before the renderer settles; a
// relocation's renderer kept short until the next cycles, so the service,
// launch or capture after it finds it part of the way ahead, and a capture
// switched on in a late leave's hold, before it settles. By default a short
// set runs, sized for a native CI runner, and tools/ci/clean-clone.sh runs it
// too; SUPPLE_TESTS_FULL=1 runs the full set (tools/ci/run-all.sh sets it for
// release), and under a sanitizer a reduced set runs unless
// SUPPLE_TESTS_FULL=sanitizer. The short set gives up, against the full:
// Notes seeds 2-8 (seed 1 runs 100 steps, not 400; seed 8 caught a launch
// that did not free its track's waiting launches), the long play's 1200 steps
// (100), seed 3's repeat at 200 (50), and live seeds 9-11 (seed 12 runs its
// 400 and seed 10 its repeat at 200, the two that caught faults). The harness
// is launch_sequence_support.h; the live seeds are
// test_launch_sequence_live.cpp and test_launch_sequence_repeat.cpp.

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <random>
#include <set>

#include "launcher/launch_sequence_support.h"

using namespace supple;
using namespace supple::engine;
using namespace clip_player_test;
using namespace launch_sequence_test;

TEST_CASE("seeded sequences of launches, stops, seeks and captures keep the launch invariants" *
          doctest::description("rt")) {
    // The Notes-feed project: seeds 1..n (seed 8 catches a launch that does
    // not free its track's waiting launches), a long play (more launches
    // heard in one epoch than there are slots) and seed 3 run twice, each on
    // both executors in lockstep. The live-feed seeds are
    // test_launch_sequence_live and _repeat (one entry each, so each fits a
    // native CI runner). Sizes: launch_sequence_support.h's sets().
    const Sets n = sets();
    // SUPPLE_SEQUENCE_SEED=n runs that seed alone (to reproduce a failure).
    if (const char* only = std::getenv("SUPPLE_SEQUENCE_SEED")) {
        const std::uint64_t seed = std::strtoull(only, nullptr, 10);
        Project p;
        project(p, seed >= 9 && seed <= 12);
        const model::Session s = p.app->head();
        p.run("track.add", R"({"name": "Spare"})");
        (void)runSequence(s, p.app->head(), p.app->projectDir(), seed, seed > 100 ? 1200 : 400,
                          seed > 100, seed >= 9 && seed <= 12);
        return;
    }
    Project p;
    project(p, false);
    const model::Session s = p.app->head();
    p.run("track.add", R"({"name": "Spare"})");
    const model::Session edited = p.app->head();
    const fs::path dir = p.app->projectDir();
    INFO("Notes feed");
    for (std::uint64_t seed = 1; seed <= n.lastNotes; ++seed)
        (void)runSequence(s, edited, dir, seed, n.seedSteps, false, false);
    (void)runSequence(s, edited, dir, 101, n.longSteps, true, false);
    // A run repeats from its seed, the anticipative one included.
    const auto first = runSequence(s, edited, dir, 3, n.notesRepeat, false, false);
    const auto again = runSequence(s, edited, dir, 3, n.notesRepeat, false, false);
    CHECK(first.first == again.first);
    CHECK((first.second == again.second));
}

TEST_CASE(
    "a loop clip a seek back carries before its anchor plays by its phase, live and in "
    "the replay" *
    doctest::description("rt")) {
    // tr_1's cl_1, tr_2's modulated cl_3 and tr_3's cl_6 launched on the bar
    // (96000), then a seek back to before it (0.6 s, off the grid), while
    // playing or (`stopped`) a pause, the seek and a play. Live plays each
    // by its phase there (launcher.md, "Phase"); the replay of the
    // epoch, beginning in them with their anchors after its start, does too
    // (it once left them silent up to the anchor).
    for (const bool stopped : {false, true}) {
        INFO(std::string(stopped ? "pause, seek, play" : "seek while playing"));
        Project p;
        project(p, false);
        const model::Session s = p.app->head();
        Sequence a(s, p.app->projectDir(), kInCallback, 1),
            b(s, p.app->projectDir(), EngineOptions{.workers = 0}, 1);
        const auto each = [&](auto&& f) {
            f(a);
            f(b);
        };
        each([](Sequence& q) {
            q.play();
            q.run(20);
            q.engine.service();
            q.settle();
        });
        for (Sequence* q : {&a, &b}) {
            std::vector<LaunchRequest> r{request("tr_1", "cl_1"), request("tr_2", "cl_3"),
                                         request("tr_3", "cl_6")};
            REQUIRE(q->engine.launch(r, model::LaunchQuantize::Bar));
        }
        each([&](Sequence& q) {
            q.run(3500);  // past the anchor
            q.engine.service();
            q.settle();
            if (stopped) {
                q.pause();
                q.run(3);
                q.engine.service();
            }
            q.seek(28811);  // before the anchor, off the grid
            if (stopped) {
                q.run(3);
                q.engine.service();
                q.play();
            }
            q.run(900);
            q.engine.service();
            q.settle();
            q.pause();
            q.run(5);
            q.engine.service();
        });
        for (Sequence* q : {&a, &b}) {
            INFO(std::string(q->anticipative ? "anticipative" : "in-callback"));
            const Segment& back = q->segments.back();
            REQUIRE(back.song == 28811);
            const Counts n = judge(*q, s, p.app->projectDir());
            CHECK(n.comparedEpochs >= 2);
            // Live sounds there (each clip by its phase), not silence.
            const auto& out = q->backend.capture().channels[0];
            double peak = 0;
            for (std::int64_t i = back.out; i < back.out + 4800; ++i)
                peak = std::max(peak,
                                double(std::fabs(out[std::size_t(i) + q->engine.outputLatency()])));
            CHECK(peak > 0.01);
        }
        CHECK(compareExecutors(a, b) >= 2);
        each([](Sequence& q) { q.engine.stop(); });
    }
}

TEST_CASE(
    "a play start inside a crossfade, carried from before the stop or a switch there from"
    " a clip the stop kept, sounds as its replay and its capture's" *
    doctest::description("rt")) {
    // cl_1, the modulated cl_3 and cl_6 launched on the bar (96000). Either
    // (`switchAt`) paused 96 frames into their crossfade and played again
    // (live ends the crossfade at the relocation: the replay, beginning in
    // them, once faded them in from silence); or paused once faded, with
    // cl_2, cl_4 and cl_5 launched while stopped and played (the switch at
    // the play start fades from what the stop kept: a capture beginning
    // there once listed the kept clips' entries and faded from silence;
    // seed 9, one at the switch's own frame). A capture switched on while
    // stopped begins at the play start; each executor's epoch and capture
    // equal their replays, and the two executors each other.
    for (const bool switchAt : {false, true}) {
        INFO(std::string(switchAt ? "a switch at the play start from what the stop kept"
                                  : "a play start inside a carried crossfade"));
        Project p;
        project(p, false);
        const model::Session s = p.app->head();
        Sequence a(s, p.app->projectDir(), kInCallback, 1),
            b(s, p.app->projectDir(), EngineOptions{.workers = 0}, 1);
        const auto each = [&](auto&& f) {
            f(a);
            f(b);
        };
        each([](Sequence& q) {
            q.play();
            q.run(20);
            q.engine.service();
            q.settle();
        });
        for (Sequence* q : {&a, &b}) {
            std::vector<LaunchRequest> r{request("tr_1", "cl_1"), request("tr_2", "cl_3"),
                                         request("tr_3", "cl_6")};
            REQUIRE(q->engine.launch(r, model::LaunchQuantize::Bar));
        }
        each([&](Sequence& q) {
            q.run((switchAt ? 3200 : 3003) - q.done);  // 96 frames into the crossfade, or past it
            q.pause();
            q.run(3);
            q.engine.service();
            q.captureOn();
        });
        if (switchAt)
            for (Sequence* q : {&a, &b}) {
                std::vector<LaunchRequest> r{request("tr_1", "cl_2"), request("tr_2", "cl_4"),
                                             request("tr_3", "cl_5")};
                REQUIRE(q->engine.launch(r, model::LaunchQuantize::None));
            }
        each([](Sequence& q) {
            q.play();
            q.run(900);
            q.engine.service();
            q.settle();
            q.captureOff();
            q.pause();
            q.run(5);
            q.engine.service();
        });
        for (Sequence* q : {&a, &b}) {
            INFO(std::string(q->anticipative ? "anticipative" : "in-callback"));
            REQUIRE(q->segments.size() >= 2);
            CHECK(q->segments.back().playStart);
            const Counts n = judge(*q, s, p.app->projectDir());
            CHECK(n.comparedEpochs >= 2);
            CHECK(n.comparedCaptures == 1);
            CHECK(n.faults.empty());
        }
        CHECK(compareExecutors(a, b) >= 2);
        each([](Sequence& q) { q.engine.stop(); });
    }
}

TEST_CASE(
    "the in-callback executor starts an epoch as the renderer and the replay do: at a "
    "loop change while playing and a pause and play with no block between" *
    doctest::description("rt")) {
    // From off the 32-frame grid, tr_2's modulated cl_3 and tr_3's cl_6
    // launched on the bar
    // (inside its held G3) playing, with tr_4's Notes feed following tr_3
    // (live, with a device, or not): a loop change while playing, just before
    // the end of the loop there was, or a pause and a play with no block
    // between. Each executor's epoch from there equals its log's replay, and
    // the two executors equal each other. A loop change with no end near
    // begins none: the song plays on as if the loop had always been there.
    // The in-callback executor once kept what ran before: the modulation's
    // run up to the next grid point (C), the held note (G), the live gate
    // (H), where the renderer and the replay start afresh.
    // Each class alone: C, cl_3 alone; G, cl_6 alone; H, cl_6 with the live
    // feed (its gate follows tr_3's note, so G's note sounds there too).
    for (const char cls : {'C', 'G', 'H'})
        for (const std::string how :
             {"a loop change past an end", "a pause and play", "a loop change with no end near"}) {
            const bool liveFeed = cls == 'H';
            INFO(std::string(1, cls) << ": " << how);
            const bool loopChange = how != "a pause and play";
            const bool epoch = how != "a loop change with no end near";
            Project p;
            project(p, liveFeed);
            const model::Session s = p.app->head();
            Sequence a(s, p.app->projectDir(), kInCallback, 1),
                b(s, p.app->projectDir(), EngineOptions{.workers = 0}, 1);
            a.liveFeed = b.liveFeed = liveFeed;
            const auto each = [&](auto&& f) {
                f(a);
                f(b);
            };
            each([&](Sequence& q) {
                if (loopChange && epoch) q.setLoop({0, 96000 + 8041 + kBlock, true});
                q.seek(1001);  // off the grid
                q.play();
                q.run(20);
                q.engine.service();
                q.settle();
            });
            for (Sequence* q : {&a, &b}) {
                std::vector<LaunchRequest> r;
                if (cls == 'C') r.push_back(request("tr_2", "cl_3"));
                if (cls != 'C') r.push_back(request("tr_3", "cl_6"));
                REQUIRE(q->engine.launch(r, model::LaunchQuantize::Bar));  // at 96000 in both
            }
            each([](Sequence& q) {
                q.run(3200);  // 8041 frames into cl_6's first note, cl_3 sounding
                q.engine.service();
                q.settle();
            });
            each([&](Sequence& q) {
                if (loopChange) {
                    q.setLoop({0, 48000 * 30, true});
                } else {
                    q.pause();
                    q.play();
                }
            });
            each([](Sequence& q) {
                q.run(400);
                q.engine.service();
                q.settle();
                q.pause();
                q.run(5);
                q.engine.service();
            });
            for (Sequence* q : {&a, &b}) {
                INFO(std::string(q->anticipative ? "anticipative" : "in-callback"));
                REQUIRE(q->segments.size() == (epoch ? 2 : 1));
                CHECK(q->segments.back().continuous == epoch);
                const Counts n = judge(*q, s, p.app->projectDir());
                CHECK(n.comparedEpochs == int(q->segments.size()));
            }
            CHECK(compareExecutors(a, b) == int(a.segments.size()));
            each([](Sequence& q) { q.engine.stop(); });
        }
}

TEST_CASE(
    "a launch for the play start while the renderer's leave is held late reaches both "
    "executors' targets there" *
    doctest::description("rt")) {
    // Anticipative, tr_3's launches switching both tr_3 (the renderer) and
    // tr_4's live Notes feed (the callback). The renderer's leave held late
    // across a pause; cl_5 launched while stopped, for the play start; play:
    // the renderer, its leave pending, holds before the launch instead of
    // rendering past it, and the callback waits for its pre-roll. Released at
    // once (`midEpoch`) or only after a later pause and play, the renderer
    // settles and switches tr_3 at the play start. Meanwhile launch.state
    // says cl_5 is queued; after, tr_3 plays cl_5 from the play start, holds
    // no slot, no anticipation was missed, and a capture from the play start
    // is as heard.
    for (const bool midEpoch : {true, false}) {
        INFO(std::string(midEpoch ? "released mid-epoch" : "released after a pause and play"));
        Project p;
        project(p, true);
        const model::Session s = p.app->head();
        Sequence q(s, p.app->projectDir(), EngineOptions{.workers = 0}, 1);
        q.play();
        q.run(20);
        q.engine.service();
        REQUIRE(q.engine.launch(std::vector{request("tr_3", "cl_6")}, model::LaunchQuantize::None));
        q.run(400);
        q.engine.service();
        q.settle();
        EngineTestAccess::rendererLeaveLate(q.engine, true);
        q.pause();
        q.run(2);
        q.engine.service();
        REQUIRE(q.engine.launch(std::vector{request("tr_3", "cl_5")}, model::LaunchQuantize::Bar));
        q.engine.service();
        REQUIRE(q.engine.captureLaunches(true));
        q.play();
        q.run(20);
        q.engine.service();
        CHECK(q.queued("tr_3"));
        if (!midEpoch) {
            q.pause();
            q.run(2);
            q.engine.service();
            CHECK(q.queued("tr_3"));
            CHECK(q.plays("tr_3") == "clip cl_6");
            q.play();
            q.run(5);
        }
        EngineTestAccess::rendererLeaveLate(q.engine, false);
        q.run(q.done + 400 - q.done);
        q.engine.service();
        q.settle();
        q.run(300);
        q.engine.service();
        CHECK_FALSE(q.queued("tr_3"));
        CHECK(q.plays("tr_3") == "clip cl_5");
        (void)q.engine.captureLaunches(false);
        q.engine.service();
        const auto capture = q.engine.launchCapture();
        REQUIRE(capture);
        CHECK_FALSE(capture->facts.launchUnsettled);
        CHECK_FALSE(capture->facts.dropout);
        CHECK(q.engine.anticipationMisses() == 0);
        CHECK(q.node("tr_3") == "clip cl_5");
        CHECK(EngineTestAccess::slotsHeld(q.engine) == 0);
        CHECK(EngineTestAccess::playStartMissed(q.engine) == 0);
        CHECK(EngineTestAccess::passedPending(q.engine) == 0);
        // cl_5 logged once, at the play start (the capture's first frame).
        const auto log = q.engine.launchLog();
        INFO("log:" << describe(log));
        int cl5 = 0;
        for (const LaunchLogEntry& e : log)
            if (e.clip == id("cl_5")) {
                ++cl5;
                CHECK(e.anchorSample == capture->startSample);
            }
        CHECK(cl5 == 1);
        q.engine.stop();
    }
}

TEST_CASE(
    "a renderer that holds for a launch longer than its lead while playing: the callback "
    "plays silence, counted and marked, and the launch still switches at its frame" *
    doctest::description("rt")) {
    // The defined fallback when the hold outlasts what the renderer has
    // rendered ahead (the test hook keeps its leave unsettled for as long as
    // it is on; without it, the callback's next cycle settles it): the
    // callback lacks frames, plays silence for them and counts an
    // anticipation miss, the stream does not move past what was rendered,
    // and a capture over it is not as heard (a dropout). Never a silent miss
    // of the launch: it switches at its frame once the renderer goes on.
    Project p;
    project(p, false);
    const model::Session s = p.app->head();
    Sequence q(s, p.app->projectDir(), EngineOptions{.workers = 0}, 1);
    q.play();
    q.run(20);
    q.run(200);
    q.engine.service();
    // A seek with the leave late: the renderer goes on in the new epoch
    // (nothing of it to hold for yet), and the callback hears it; a
    // capture from there.
    EngineTestAccess::rendererLeaveLate(q.engine, true);
    q.seek(96000);
    q.run(40);
    q.engine.service();
    REQUIRE(q.engine.captureLaunches(true));
    q.run(10);
    REQUIRE(EngineTestAccess::leavePending(q.engine));
    const auto placed =
        q.engine.launch(std::vector{request("tr_3", "cl_5")}, model::LaunchQuantize::Beat);
    REQUIRE(placed);
    // Held before it, for longer than its lead: the callback runs dry.
    const auto misses = q.engine.anticipationMisses();
    for (int i = 0; i < 1500; ++i) {  // 48000 frames, past the launch at 24000
        while (!q.engine.awaitRendered(4096)) {
        }
        q.backend.run(1);
        ++q.done;
    }
    CHECK(EngineTestAccess::rendererLaunchHeld(q.engine));
    CHECK(q.engine.anticipationMisses() > misses);
    EngineTestAccess::rendererLeaveLate(q.engine, false);
    q.run(600);
    q.engine.service();
    (void)q.engine.captureLaunches(false);
    q.engine.service();
    const auto capture = q.engine.launchCapture();
    REQUIRE(capture);
    CHECK(capture->facts.dropout);  // not as heard
    const auto log = q.engine.launchLog();
    INFO("log:" << describe(log));
    bool found = false;
    for (const LaunchLogEntry& e : log)
        if (e.clip == id("cl_5")) {
            found = true;
            CHECK(e.runningFrame == placed->stream);  // at its frame, not placed again
        }
    CHECK(found);
    CHECK(q.node("tr_3") == "clip cl_5");
    CHECK(EngineTestAccess::playStartMissed(q.engine) == 0);
    CHECK(EngineTestAccess::passedPending(q.engine) == 0);
    q.engine.stop();
}

TEST_CASE(
    "a capture begun before a late leave settled keeps launch_unsettled once a later "
    "epoch's leave has settled" *
    doctest::description("rt")) {
    // Anticipative: a launch the renderer applies ahead, unheard when a seek
    // comes with the leave held late (the test hook), so the renderer renders
    // the new epoch still holding a switch the listener may not have heard; a
    // capture switched on there, before the leave settles; then the leave
    // settles, a second seek ends the capture, and the next epoch's leave
    // settles in its turn at that epoch's first frame (as on a device) before
    // the capture is read. The capture began over frames rendered before the
    // late leave settled: not as heard, whenever it is read: the late span's
    // end stays with its epoch, whatever the next settle brings.
    Project p;
    project(p, false);
    const model::Session s = p.app->head();
    Sequence q(s, p.app->projectDir(), EngineOptions{.workers = 0}, 1);
    q.play();
    q.run(220);
    q.settle();
    q.engine.service();
    REQUIRE(q.engine.launch(std::vector{request("tr_1", "cl_2")}, model::LaunchQuantize::None));
    q.run(120);  // the renderer applies it in a block it renders ahead of the callback
    q.settle();
    REQUIRE(EngineTestAccess::slotsAhead(q.engine) > 0);
    EngineTestAccess::rendererLeaveLate(q.engine, true);
    q.engine.seek(2.0);
    q.settle();
    REQUIRE(EngineTestAccess::leavePending(q.engine));
    q.run(40);
    q.settle();
    q.engine.service();  // what was counted before the capture is read before it
    REQUIRE(q.engine.captureLaunches(true));
    q.settle();
    q.engine.service();
    q.run(10);
    const std::uint64_t late = EngineTestAccess::epoch(q.engine);
    REQUIRE(EngineTestAccess::launchLateEpoch(q.engine) == late);
    EngineTestAccess::rendererLeaveLate(q.engine, false);
    q.run(100);
    q.settle();
    q.engine.service();
    const std::int64_t settledAt = EngineTestAccess::launchLateEnd(q.engine);
    {
        const auto running = q.engine.launchCapture();
        REQUIRE(running);
        REQUIRE(running->placed);
        INFO("settled at " << settledAt);
        CHECK(running->facts.launchUnsettled);
    }
    // The second seek ends the capture, and the next epoch's leave settles
    // before the capture is read: at that epoch's first frame, as on a
    // device, whose callback has not entered the new epoch when the
    // renderer relocates (here: held late, the renderer kept at that frame
    // for a pre-roll cycle, then both let go); or after a span of its own
    // (a launch applied ahead first, so that leave has a switch to take
    // back too).
    SUBCASE("the next leave settles at its epoch's first frame") {
        q.engine.holdRendererFrom(0);
        EngineTestAccess::rendererLeaveLate(q.engine, true);
        q.engine.seek(5.0);
        q.settle();
        EngineTestAccess::rendererLeaveLate(q.engine, false);
        q.backend.run(1);  // a pre-roll cycle: the callback enters the epoch, nothing rendered
        ++q.done;
        q.engine.holdRendererFrom(std::numeric_limits<std::int64_t>::max());
        q.settle();
        CHECK_FALSE(EngineTestAccess::leavePending(q.engine));
        // The span's record is still its own: a settle in a later epoch is
        // not its end.
        CHECK(EngineTestAccess::launchLateEpoch(q.engine) == late);
        CHECK(EngineTestAccess::launchLateEnd(q.engine) == settledAt);
    }
    SUBCASE("the next epoch has a late span of its own") {
        REQUIRE(q.engine.launch(std::vector{request("tr_2", "cl_4")}, model::LaunchQuantize::None));
        q.run(120);
        q.settle();
        REQUIRE(EngineTestAccess::slotsAhead(q.engine) > 0);
        EngineTestAccess::rendererLeaveLate(q.engine, true);
        q.engine.seek(5.0);
        q.settle();
        q.run(10);
        CHECK(EngineTestAccess::launchLateEpoch(q.engine) > late);
        EngineTestAccess::rendererLeaveLate(q.engine, false);
        q.run(10);
        q.settle();
    }
    q.run(10);
    q.settle();
    q.engine.service();
    REQUIRE(EngineTestAccess::epoch(q.engine) > late);
    const auto capture = q.engine.launchCapture();
    REQUIRE(capture);
    REQUIRE(capture->placed);
    CHECK_FALSE(capture->on);
    INFO("late epoch " << late << " settled at " << settledAt << "; now the late end is "
                       << EngineTestAccess::launchLateEnd(q.engine) << " of epoch "
                       << EngineTestAccess::launchLateEpoch(q.engine));
    CHECK(capture->facts.launchUnsettled);
    q.engine.stop();
}
