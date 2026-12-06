// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Launches taken back under a master playrate (ADR-0097, dated 2026-11-26):
// an audio launch's warm-up under a pitch-keeping playrate (F6), and one
// waiting at a seek inside the lookahead, placed again from the plan the
// seek prepared (round 227). Its own entry so test_launch_unheard fits a
// native CI runner (round 227); the helpers are launch_unheard_support.h.
#include "launch_unheard_support.h"

using namespace supple;
using namespace supple::engine;
using namespace clip_player_test;
using namespace launch_unheard_test;

TEST_CASE("an audio launch's warm-up taken back under a pitch-keeping playrate (F6)" *
          doctest::description("rt")) {
    // Rate 0.75, pitch kept: cl_2 on tr_2 switches at stream 128000 (bar 2)
    // and is applied from its warm-up, 2944 frames before (prewarm, in both
    // executors). Stopped between the warm-up's start and the switch: the
    // warm-up is taken back with the launch; at the next play both
    // executors warm and switch it again alike.
    Project p;
    twoTracks(p);
    p.run("transport.playrate.set", R"({"rate": 0.75, "preserve_pitch": true})");
    const model::Session s = p.app->head();
    for (const Interrupt how : {Interrupt::Pause, Interrupt::Locate}) {
        INFO("interrupt " << int(how));
        Run r;
        r.block = 128;
        r.launches = {{20, {request("tr_2", "cl_2")}, model::LaunchQuantize::Bar}};
        r.stopCycle = (128000 - 1000) / 128;
        r.how = how;
        r.relaunch = nullptr;
        r.relaunchAfter = 2000;
        r.frames = 300000;
        const Interrupted cb = executorsAgree(s, p.app->projectDir(), r);
        onlyHeard(cb, r.stopCycle * 128, 0);
    }
}

TEST_CASE(
    "under a master playrate, a launch waiting at a seek inside the lookahead lands on its "
    "boundary on both executors, as its log replays (round 227, rate)" *
    doctest::description("rt")) {
    // As the plain case above, on a playrate plan: the seek prepares the new
    // epoch's plan, whose own timeline at stream 0 places the launch taken
    // back, the frame the in-callback executor lands it on. At 0.75, with a
    // rate envelope, and at 0.75 under an off-grid tempo; applied ahead.
    struct Rate {
        const char* name;
        bool envelope, offGrid;
    };
    for (const Rate r : {Rate{"0.75", false, false}, Rate{"envelope", true, false},
                         Rate{"0.75, off-grid tempo", false, true}}) {
        Project p;
        twoAudioClips(p, 300000);
        if (r.offGrid) p.run("tempo.set", R"({"points": [{"beat": 0, "bpm": 113}]})");
        p.run("transport.playrate.set", R"({"rate": 0.75})");
        if (r.envelope)
            p.run("env.add", R"({"track": "tr_0", "param": "playrate", "points": [)"
                             R"({"beat": 0, "value": 0.75}, {"beat": 40, "value": 0.95}]})");
        const model::Session s = p.app->head();
        struct Landed {
            std::int64_t anchor = -1, sinceSeek = -1;
        };
        Landed landed[2];
        std::int64_t switchStream = -1;
        for (const bool ahead : {false, true}) {
            const std::string what =
                std::string(r.name) + (ahead ? ", anticipative" : ", in-callback");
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
            e.runPast(at - 8000);
            e.settle();
            if (ahead) CHECK(EngineTestAccess::appliedAhead(e.engine, id("tr_1").n));
            const std::uint64_t before = EngineTestAccess::epoch(e.engine);
            const double where = e.engine.transport().seconds;
            const std::int64_t seekDone = e.done;
            e.engine.seek(where);
            e.settle();         // refilled, or held, before any service
            e.run(e.done + 2);  // the callback enters the new epoch
            e.settle();
            // Anticipative: the main thread preempted as it places the launch
            // again, its slot written and not yet pending; the renderer,
            // woken there, looks again and still holds before the frame. (It
            // once took the slot's new epoch for placed and rendered past the
            // frame: the launch went to the next bar, and nothing was logged
            // here; a rare dev failure under load, 2026-12-05.)
            struct Preempted {
                Manual* m;
                int calls = 0;
            } preempted{&e};
            if (ahead)
                EngineTestAccess::whileLaunchWritten(
                    e.engine,
                    [](void* c) {
                        auto& w = *static_cast<Preempted*>(c);
                        ++w.calls;
                        EngineTestAccess::wakeRenderer(w.m->engine);
                        w.m->settle();
                    },
                    &preempted);
            e.engine.service();  // the verdict in, placed again
            EngineTestAccess::whileLaunchWritten(e.engine, nullptr, nullptr);
            CHECK(preempted.calls == (ahead ? 1 : 0));
            // Its switch in the epoch, as the in-callback executor (run
            // first; it switches only in the callback, after this) has it:
            // the anticipative renderer may have switched it already.
            if (!ahead)
                for (const auto& w : e.engine.launchesPending())
                    if (w.request.track == id("tr_1")) switchStream = w.placed.stream;
            REQUIRE(switchStream > 0);
            e.runPast(EngineTestAccess::playedStream(e.engine) + 20000);
            e.engine.service();
            std::vector<LaunchLogEntry> after;
            for (const LaunchLogEntry& le : e.engine.launchLog())
                if (le.epoch > before) after.push_back(le);
            INFO("queued at " << at << " anchor " << anchor << "; log tr_1 "
                              << tr1From(e.engine, 0));
            REQUIRE(after.size() == 1);
            CHECK(after[0].clip == id("cl_2"));
            CHECK(after[0].anchorSample == anchor);  // the boundary it was queued for
            landed[ahead] = {after[0].anchorSample, after[0].runningFrame};
            CHECK(EngineTestAccess::launchAgainOutlasted(e.engine) == 0);
            CHECK(EngineTestAccess::launchPlacedLater(e.engine) == std::array<std::uint64_t, 3>{});
            CHECK(EngineTestAccess::passedPending(e.engine) == 0);
            CHECK(e.engine.anticipationMisses() == 0);
            CHECK(e.engine.processErrors() == 0);
            CHECK(e.plays() == "clip cl_2");
            CHECK(e.node() == e.plays());
            // As its log replays from the seek, after the cycles the epoch
            // played none of (a pre-roll).
            const std::int64_t played = EngineTestAccess::playedStream(e.engine);
            const std::int64_t silent = (e.done - seekDone) * 32 - played;
            const std::size_t from =
                std::size_t(e.engine.outputLatency()) + std::size_t(seekDone * 32 + silent);
            const std::size_t frames = std::size_t(played - 4096);
            const auto out = e.backend.capture().channels[0];
            const auto offline = replay(s, p.app->projectDir(), after, frames, where);
            REQUIRE(out.size() >= from + frames);
            // Under the envelope too, past the switch: the seek's timeline
            // once began at its seconds' unrounded frame, and the launched
            // clip read about 1e-7 off its replay from there (round 229).
            INFO("from " << where << " s; " << differences(out, from, offline, frames));
            CHECK(maxDiff(out, from, offline, frames) == 0.0);
            e.engine.stop();
        }
        const std::string name = r.name;
        INFO(name);
        CHECK(landed[0].anchor == landed[1].anchor);
        CHECK(landed[0].sinceSeek == landed[1].sinceSeek);
    }
}
