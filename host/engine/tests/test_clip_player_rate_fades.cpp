// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Clips with their own fades captured under a master playrate (S3 step C):
// the commit and the replay against what played. Split from
// test_clip_player_rate_commit.cpp so no ctest entry runs much past a minute
// in dev (the two cases together ran past 600 s under ThreadSanitizer).
#include "clip_player_support.h"

using namespace supple;
using namespace supple::engine;
using namespace clip_player_test;

TEST_CASE("a capture of clips with fades under a playrate commits as heard" *
          doctest::description("rt")) {
    // S3 step C: fadingPerformance under a constant 0.75 and under the
    // envelope (tape), which is constant (0.6) from song 192000: cl_1's fades
    // apply on the converter's output at each frame's song position, as an
    // item's do, so the commit is exact away from the crossfades, its
    // stand-in included, and within 1e-6 through them. Variant 1: the
    // envelope. Blocks 128 and 512, both executors, pairwise (each
    // combination with SUPPLE_TESTS_FULL=1).
    for (const Combo& c : pairwise(2, {128u, 512u})) {
        const bool envelope = c.variant == 1;
        INFO("envelope " << envelope << ", block " << c.block << ", anticipative "
                         << c.options.anticipative);
        Project p;
        fadingClips(p);
        underRate(p, envelope);
        const double rate = envelope ? 0.6 : 0.75;  // from song 192000
        const Captured cap =
            captureAndCommit(p, c.options, c.block, 14.0, true, [&](AppLive& live) {
                fadingPerformance(p, [&](int n) {
                    if (n < 0) {  // until song sample -n, after the third launch
                        const LaunchLogEntry& third = p.app->engine()->launchLog().at(2);
                        live.until(third.runningFrame +
                                   std::llround(double(-n - third.anchorSample) / rate));
                        return;
                    }
                    live.untilLogged(std::size_t(n), 48000 * 13);
                });
            });
        const std::vector<LaunchLogEntry>& log = cap.log;
        REQUIRE(log.size() == 4);
        CHECK(log[1].anchorSample == 192000);
        CHECK(log[3].anchorSample == 360000);
        const std::int64_t end = cap.end(360000, rate);
        REQUIRE(end + std::int64_t(cap.latency) <= std::int64_t(cap.heard.size()));
        REQUIRE(end <= std::int64_t(cap.committed.size()));
        // Live is the replay of its log, bit for bit.
        CHECK(compare(cap.heard, cap.latency, cap.replayed, 0, end).first == 0.0);
        const CommitResidual r = commitResidual(cap.heard, cap.latency, cap.committed, log, 0, end,
                                                std::llround(128 / rate) + 64);
        MESSAGE("worst within the crossfades " << r.fading << ", at the capture's end " << r.edges);
        CHECK(r.away == 0.0);
        CHECK(r.fading <= 1e-6);
        CHECK(r.edges <= 0.03);
    }
}
