// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A capture's commit under a master playrate for a clip played through its
// take's FX chain (ADR-0097, review round 113 T3). Split from
// test_clip_player_rate.cpp so no ctest entry runs much past a minute (CI
// 45118821222 timed the file out at 600 s on Linux).
#include "clip_player_support.h"

using namespace supple;
using namespace supple::engine;
using namespace clip_player_test;

TEST_CASE("a capture of a clip with a take chain under a master playrate commits as heard" *
          doctest::description("rt")) {
    // Round 113 T3: tr_1's clip cl_1 (the ramp, 0.25 s) plays through its
    // take's chain (the gain fixture, -6 dB, 64 samples of latency) over an
    // arrangement of audio, its period 0.3 s. Launched on bar 2, back to the arrangement on
    // bar 3, launched again on bar 4, under a constant 0.75 and under the
    // envelope: the commit meets the standard to the capture's last sample,
    // except within the kernel's reach of it (bounded at its measure).
    // Variant 1: the envelope. Blocks 128 and 512, both executors, pairwise
    // (each combination with SUPPLE_TESTS_FULL=1).
    for (const Combo& c : pairwise(2, {128u, 512u})) {
        const bool envelope = c.variant == 1;
        INFO("envelope " << envelope << ", block " << c.block << ", anticipative "
                         << c.options.anticipative);
        Project p;
        latentClip(p);
        // 0.3 s, so no period wrap falls in a switch's fade-out.
        p.run("clip.set", R"({"clip": "cl_1", "length": 0.3})");
        auto item = j(R"({"track": "tr_1", "bar": 1})");
        item["audio_file"] = p.ramp("item.wav", 240000).string();
        p.runArgs("item.add", item);
        underRate(p, envelope);
        const Captured cap =
            captureAndCommit(p, c.options, c.block, 12.0, false, [&](AppLive& live) {
                p.run("launch.clip", R"({"clip": "cl_1"})");  // bar 2
                live.untilLogged(1, 48000 * 10);
                p.run("launch.arrangement", R"({"track": "tr_1"})");  // bar 3
                live.untilLogged(2, 48000 * 10);
                p.run("launch.clip", R"({"clip": "cl_1"})");  // bar 4
                live.untilLogged(3, 48000 * 10);
            });
        for (std::size_t k = 0; k < 3; ++k)
            CHECK(cap.log[k].songFrame == std::int64_t(96000 * (k + 1)));
        const double rate = envelope ? 0.6 : 0.75;
        const std::int64_t end = cap.end(288000, rate);
        REQUIRE(end + std::int64_t(cap.latency) <= std::int64_t(cap.heard.size()));
        REQUIRE(end <= std::int64_t(cap.committed.size()));
        REQUIRE(end > cap.log.back().runningFrame + 20000);
        const CommitResidual r = commitResidual(cap.heard, cap.latency, cap.committed, cap.log, 0,
                                                end, std::llround(128 / rate) + 64);
        MESSAGE("worst within the crossfades " << r.fading << ", at the capture's end " << r.edges);
        CHECK(r.away == 0.0);
        CHECK(r.fading <= 1e-6);
        CHECK(r.edges > 0.0);
        CHECK(r.edges <= 0.004);  // measured 0.0037 (the cut audio's level)
    }
}
