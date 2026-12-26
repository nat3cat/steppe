// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Where in the song a recording's frames were heard while the transport
// followed another machine.
#include <doctest/doctest.h>

#include <cmath>
#include <functional>
#include <vector>

#include "recording/song_map.h"

using namespace supple::engine;
using detail::SongMap;

namespace {
constexpr double kRate = 48000;

std::vector<RecordedAnchor> sampled(std::int64_t frames, std::int64_t step,
                                    const std::function<double(double)>& song) {
    std::vector<RecordedAnchor> out;
    for (std::int64_t f = 0; f < frames; f += step)
        out.push_back({f, std::round(song(static_cast<double>(f)))});
    return out;
}
}  // namespace

TEST_CASE("song map: a straight line needs two points, a bent one as many as its tolerance asks") {
    const auto straight =
        detail::thinned(sampled(480000, 4800, [](double f) { return f * 1.025; }), 12);
    CHECK(straight == std::vector<RecordedAnchor>{{0, 0}, {475200, 487080}});
    const auto song = [](double f) { return f + 400 * std::sin(f / 48000); };
    const auto all = sampled(480000, 4800, song);
    const auto kept = detail::thinned(all, 12);
    CHECK(kept.size() > 5);
    CHECK(kept.size() < all.size() / 2);
    const SongMap map(kept, kRate);
    for (const auto& a : all)
        CHECK(std::abs(map.songAt(static_cast<double>(a.fileFrame)) -
                       static_cast<double>(a.timeline)) <= 12.001);
}

TEST_CASE("song map: before the first point and after the last the song goes on at its speed") {
    const std::vector<RecordedAnchor> points{{4800, 10000}, {9600, 14900}, {14400, 19600}};
    const SongMap map(points, kRate);
    CHECK(map.songAt(0) == doctest::Approx(10000 - 4900));
    CHECK(map.songAt(7200) == doctest::Approx(12450));
    CHECK(map.songAt(19200) == doctest::Approx(19600 + 4700));
    // Of a clock that sways the speed over a longer way counts, if there is one.
    const std::vector<RecordedAnchor> close{{100, 1000}, {104, 1008}, {4900, 5808}};
    CHECK(SongMap(close, kRate).songAt(0) == doctest::Approx(1000 - 100 * 4808. / 4800));
    CHECK(SongMap(std::span(close).first(2), kRate).songAt(1104) == doctest::Approx(3008));
    CHECK(SongMap(RecordedAnchor{0, -300}).songAt(500) == 200);
}

TEST_CASE("song map: points the song cannot have moved to are passed over") {
    const std::vector<RecordedAnchor> points{
        {0, 0}, {4800, -5}, {9600, 0x1p48}, {14400, 14400}, {14400, 99999}};
    const SongMap map(points, kRate);
    CHECK(map.points().size() == 2);
    CHECK(map.songAt(7200) == 7200);
}

TEST_CASE("song map: each run of a file has its own, up to the loop's end where it wrapped") {
    // Captured from song frame 1000 on, 96 frames behind what was heard: two passes of
    // [1000, 13300) at 1.025, then a seek.
    const RecordedLoop loop{1000, 13300};
    const std::vector<RecordedSegment> captured{{12000, 1000, loop},
                                                {24000, 50000, RecordedLoop{}}};
    std::vector<RecordedAnchor> anchors;
    for (std::int64_t f = 0; f < 36000; f += 480)
        anchors.push_back(
            {f, double(f < 24000 ? 1000 + (f % 12000) * 41 / 40 : 50000 + (f - 24000))});
    const auto runs = detail::fileRuns(904, 96, 36000, kRate, captured, anchors, false);
    REQUIRE(runs.segments.size() == 3);
    CHECK(runs.segments[0].fileFrame == 0);
    CHECK(runs.segments[0].timeline == 904);
    CHECK(runs.segments[1].fileFrame == 12096);
    CHECK(runs.segments[2].fileFrame == 24096);
    // Two for the first run, and for a later one, whose start is known, the last.
    CHECK(runs.anchors.size() == 4);
    const auto run = [&](std::size_t k) {
        return detail::songMap(runs.segments, runs.anchors, k, kRate);
    };
    CHECK(run(0).songAt(96) == 1000);
    CHECK(run(0).songAt(0) == doctest::Approx(1000 - 96 * 1.025).epsilon(1e-4));
    CHECK(run(0).songAt(12096) == 13300);
    CHECK(run(1).songAt(12096) == 1000);
    CHECK(run(1).songAt(18096) == doctest::Approx(7150).epsilon(1e-4));
    CHECK(run(2).songAt(24096) == 50000);
    CHECK(run(2).songAt(36000) == 61904);
    // Without anchors, one frame per frame, and nothing about the loop.
    CHECK(detail::songMap(runs.segments, {}, 1, kRate).songAt(24096) == 13000);
    CHECK(detail::fileRuns(904, 96, 0, kRate, captured, anchors, false).segments.empty());
}
