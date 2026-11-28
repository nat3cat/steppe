// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The seeded launch sequences (test_launch_sequence.cpp describes them) on the
// project whose Notes feed is live (monitored: the callback's executor plays
// it). Seed 12 found the late-leave fault (round 209 F2) and is the only seed
// that catches its part M5d (a block rendered with a leave pending does not
// count as run): it runs its 400 steps in every set. Its own entry so it fits
// a native CI runner (round 227); sizes in launch_sequence_support.h's sets().
#include "launch_sequence_support.h"

using namespace supple;
using namespace supple::engine;
using namespace clip_player_test;
using namespace launch_sequence_test;

TEST_CASE("seeded sequences with a live Notes feed keep the launch invariants" *
          doctest::description("rt")) {
    const Sets n = sets();
    Project p;
    project(p, true);
    const model::Session s = p.app->head();
    p.run("track.add", R"({"name": "Spare"})");
    const model::Session edited = p.app->head();
    const fs::path dir = p.app->projectDir();
    INFO("live Notes feed");
    for (const std::uint64_t seed : n.live)
        (void)runSequence(s, edited, dir, seed, n.liveSteps, false, true);
}
