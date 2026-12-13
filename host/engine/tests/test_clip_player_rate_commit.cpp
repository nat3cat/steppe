// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A capture's commit under a master playrate (ADR-0097, S3 B and review
// round 113): the positions and the equality to what played. Split from
// test_clip_player_rate.cpp so no ctest entry runs much past a minute (CI
// 45118821222 timed the file out at 600 s on Linux).
#include "clip_player_support.h"

using namespace supple;
using namespace supple::engine;
using namespace clip_player_test;

TEST_CASE("a capture under a master playrate commits by the song positions heard" *
          doctest::description("rt")) {
    // S3 B: the capture's running time is the song's, in samples. twoTracks'
    // scene on bar 2, tr_1 back to the arrangement and tr_2 stopped on bar 3,
    // cl_2 again on bar 4, under a constant 0.75 and under the envelope
    // (tape): the performance holds the launches at song samples 96000,
    // 192000 and 288000, and the committed arrangement, rendered offline at
    // the same rate, is what played live to the rate-1 commit's standard:
    // exact away from the switches' crossfades, through cl_2's period wraps
    // (0.75 s of a 1 s ramp, one item per period, at song 132000 and
    // 168000), and within 1e-6 through them, the float32 rounding of the
    // switch gain (the live gain is a float, an item's fade a double). To
    // the capture's last sample: within the kernel's reach of it, where the
    // committed items end while the performance went on, the commit differs
    // by up to the level cut there (a stated limit, bounded at its measure).
    // Variant 1: the envelope. Blocks 128 and 512, both executors, pairwise
    // (each combination with SUPPLE_TESTS_FULL=1).
    for (const Combo& c : pairwise(2, {128u, 512u})) {
        const bool envelope = c.variant == 1;
        INFO("envelope " << envelope << ", block " << c.block << ", anticipative "
                         << c.options.anticipative);
        Project p;
        twoTracks(p);
        underRate(p, envelope);
        const Captured cap =
            captureAndCommit(p, c.options, c.block, 12.0, false, [&](AppLive& live) {
                p.run("launch.scene", R"({"scene": "sc_1"})");  // bar 2
                live.untilLogged(2, 48000 * 10);
                p.run("launch.arrangement", R"({"track": "tr_1"})");  // bar 3
                p.run("launch.stop", R"({"track": "tr_2"})");
                live.untilLogged(4, 48000 * 10);
                p.run("launch.clip", R"({"clip": "cl_2"})");  // bar 4
                live.untilLogged(5, 48000 * 10);
            });
        CHECK(cap.done.find("from")->asDouble() == 0);
        json::Value history = p.run("log.list", R"({"limit": 1})");
        const json::Value& last = history["entries"].at(history["entries"].size() - 1);
        REQUIRE(last.find("command")->asString() == "launch.commit");
        const json::Value& launches = *last.find("args")->find("performance")->find("launches");
        REQUIRE(launches.size() == 5);
        for (std::size_t k = 0; k < 5; ++k) {
            const std::int64_t want = k < 2 ? 96000 : k < 4 ? 192000 : 288000;
            CHECK(launches.at(k).find("frame")->asInt() == want);
            CHECK(launches.at(k).find("anchor")->asInt() == want);
        }
        // The capture's last device frame: after the last launch (song
        // 288000) the rate is constant, 0.75, or 0.6 past the envelope.
        const double rate = envelope ? 0.6 : 0.75;
        const std::int64_t end = cap.end(288000, rate);
        REQUIRE(end + std::int64_t(cap.latency) <= std::int64_t(cap.heard.size()));
        REQUIRE(end <= std::int64_t(cap.committed.size()));
        // Past cl_2's second wrap (song 168000: device 224000 at 0.75, about
        // 206800 under the envelope).
        REQUIRE(end > 230000);
        const CommitResidual r = commitResidual(cap.heard, cap.latency, cap.committed, cap.log, 0,
                                                end, std::llround(128 / rate) + 64);
        MESSAGE("worst within the crossfades " << r.fading << ", at the capture's end " << r.edges);
        CHECK(r.away == 0.0);
        CHECK(r.fading <= 1e-6);  // the float32 rounding of the switch gain
        CHECK(r.edges > 0.0);     // the cut is there, and compared
        CHECK(r.edges <= 0.03);   // measured 0.028 (the cut audio's level)
    }
}
