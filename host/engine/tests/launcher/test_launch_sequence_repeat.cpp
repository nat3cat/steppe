// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A seeded launch sequence with a live Notes feed repeats from its seed on
// both executors (test_launch_sequence.cpp describes the harness). Seed 10
// at 200 steps places a launch again while the renderer has yet to settle, so
// the default runs that. Its own entry so it fits a native CI runner;
// sizes in launch_sequence_support.h's sets().
#include "launcher/launch_sequence_support.h"

using namespace supple;
using namespace supple::engine;
using namespace clip_player_test;
using namespace launch_sequence_test;

TEST_CASE("a seeded sequence with a live Notes feed repeats from its seed" *
          doctest::description("rt")) {
    const Sets n = sets();
    Project p;
    project(p, true);
    const model::Session s = p.app->head();
    p.run("track.add", R"({"name": "Spare"})");
    const model::Session edited = p.app->head();
    const fs::path dir = p.app->projectDir();
    const auto first = runSequence(s, edited, dir, 10, n.liveRepeat, false, true);
    const auto again = runSequence(s, edited, dir, 10, n.liveRepeat, false, true);
    CHECK(first.first == again.first);
    CHECK((first.second == again.second));
}
