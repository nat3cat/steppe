// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A launch applied ahead of the listener and not heard before a stop or a
// locate is taken back and placed again (ADR-0097, dated 2026-11-26): the
// whole matrix of interruptions, executors and timings (F6). Its own entry so
// it fits a native CI runner (round 227); the helpers are
// launch_unheard_support.h, the rest of the unheard cases
// test_launch_unheard.cpp.
#include "launch_unheard_support.h"

using namespace supple;
using namespace supple::engine;
using namespace clip_player_test;
using namespace launch_unheard_test;

TEST_CASE("a launch the listener did not hear before a stop or locate is placed again (F6)" *
          doctest::description("rt")) {
    // Block 32, cl_1 launched on bar 2 (stream 96000; plain, then through a
    // 64-sample latent take chain whose input switches 64 frames early, the
    // in-callback executor's early half). Stopped after 2990 cycles (both
    // undecided in the in-callback run, applied ahead by the renderer),
    // 2998 and 2999 (the latent chain's input switched in callback), 3000
    // (the switch at the very frame hearing ended: not heard), 3001 and
    // 3010 (heard). Each by a pause and play, a pause, a return and play,
    // and a locate. The renderer applies the launch up to 4096 frames ahead:
    // the review's F6 (round 192) had it play straight on, its log claiming
    // a launch never heard. Round 201 F3: each run sounds as its log
    // replays, and a channel shifted 64 frames by another track's latent FX
    // (its switch heard at 96064: stops after 3001 and 3002 do not hear it).
    for (const int setup : {0, 1, 2}) {
        Project p;
        if (setup == 1)
            latentClip(p);
        else
            twoAudioClips(p);
        if (setup == 2) shiftedChannel(p);
        const std::int64_t shift = setup == 2 ? 64 : 0;
        const model::Session s = p.app->head();
        const std::vector<std::int64_t> stops =
            setup == 2 ? std::vector<std::int64_t>{2990, 3001, 3002, 3003, 3010}
                       : std::vector<std::int64_t>{2990, 2998, 2999, 3000, 3001, 3010};
        for (const std::int64_t stop : stops)
            for (const Interrupt how :
                 {Interrupt::Pause, Interrupt::PauseAndReturn, Interrupt::Locate}) {
                INFO("setup " << setup << ", stopped after cycle " << stop << ", interrupt "
                              << int(how));
                Run r;
                r.launches = {{20, {request("tr_1", "cl_1")}, model::LaunchQuantize::Bar}};
                r.stopCycle = stop;
                r.how = how;
                const Interrupted cb = executorsAgree(s, p.app->projectDir(), r);
                onlyHeard(cb, stop * 32, shift);
                // While stopped, launch.state has an unheard launch queued.
                const auto tr1 = std::find_if(cb.stopped.begin(), cb.stopped.end(),
                                              [](const auto& t) { return t.track == id("tr_1"); });
                REQUIRE(tr1 != cb.stopped.end());
                const bool heard = stop * 32 > 96000 + shift;
                CHECK((tr1->plays == Engine::TrackLaunch::Plays::Clip) == heard);
                if (!heard && how != Interrupt::Locate) CHECK(tr1->queued.has_value());
                asReplayed(s, p.app->projectDir(), cb, stop, how, heard);
            }
    }
}
