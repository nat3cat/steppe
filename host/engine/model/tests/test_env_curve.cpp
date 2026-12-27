// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Curves read and cut as they play.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

#include "supple/model/automation_item.h"
#include "supple/model/env_curve.h"
#include "supple/test/result.h"

using namespace supple;
using namespace supple::model;

namespace {
time::TimeMap changing() {
    return requireValue(time::TimeMap::create({{0, 120}, {6, 60}, {10, 150}}, {{1, 4, 4}}));
}
// A filter's range: even steps are octaves.
const EvenScale kOctaves{[](double hz) { return std::log2(hz); },
                         [](double octaves) { return std::exp2(octaves); }};
}  // namespace

TEST_CASE("a piece of a curve plays what the curve plays there") {
    const auto map = changing();
    for (const auto timebase : {Timebase::Beats, Timebase::Time})
        for (const auto& scale : {EvenScale{}, kOctaves})
            for (const auto shape :
                 {PointShape::Linear, PointShape::Square, PointShape::Slow, PointShape::FastStart,
                  PointShape::FastEnd, PointShape::Bezier}) {
                CAPTURE(static_cast<int>(shape));
                CAPTURE(static_cast<int>(timebase));
                const std::vector<EnvPoint> points{{2, 100, shape, 0.7},
                                                   {8, 6400, shape, -0.4},
                                                   {8, 200},
                                                   {9, 800, shape, 0.2},
                                                   {12, 50, shape}};
                const EnvCurve curve(points, map, timebase, scale);
                for (const auto [from, to] : {std::pair{0.0, 14.0},
                                              {3.0, 7.5},
                                              {1.0, 5.0},
                                              {8.0, 12.0},
                                              {5.0, 8.0},
                                              {9.5, 11.0},
                                              {12.5, 13.0},
                                              {0.5, 1.5}}) {
                    CAPTURE(from);
                    CAPTURE(to);
                    const auto piece = curve.piece(from, to);
                    REQUIRE(piece.size() >= 2);
                    CHECK(piece.front().pos == from);
                    CHECK(piece.back().pos == to);
                    CHECK(std::ranges::is_sorted(piece, {}, &EnvPoint::pos));
                    CHECK(piece.back().value == doctest::Approx(curve.before(to, 0)));
                    const EnvCurve cut(piece, map, timebase, scale);
                    for (int i = 0; i < 200; ++i) {
                        const double pos = from + (to - from) * i / 200;
                        const double value = curve.at(pos, 0), played = cut.at(pos, 0);
                        // A thousandth of the largest segment, in the scale it moves in.
                        if (scale.to)
                            CHECK(std::abs(scale.to(value) - scale.to(played)) < 0.007);
                        else
                            CHECK(std::abs(value - played) < 6.4);
                        if (shape != PointShape::Slow)
                            CHECK(played == doctest::Approx(value).epsilon(1e-9));
                    }
                }
            }
}

TEST_CASE("a curve moves evenly in time across a tempo change, and a step has two sides") {
    const auto map = changing();
    const std::vector<EnvPoint> points{{4, 0}, {8, 30}, {8, 10}};
    const EnvCurve curve(points, map, Timebase::Beats);
    // Two beats at 120 and two at 60: the change of tempo is a third of the way.
    CHECK(curve.at(6, 0) == doctest::Approx(10));
    CHECK(curve.before(8, 0) == 30);
    CHECK(curve.at(8, 0) == 10);
    CHECK(curve.at(0, -1) == 0);
    CHECK(curve.at(20, -1) == 10);
    const std::vector<EnvPoint> none;
    CHECK(EnvCurve(none, map, Timebase::Beats).at(3, -7) == -7);
    CHECK(EnvCurve(none, map, Timebase::Beats).piece(0, 4).empty());
}

TEST_CASE("what an envelope plays with its automation items is one curve again") {
    for (const auto timebase : {Timebase::Beats, Timebase::Time})
        for (const auto& scale : {EvenScale{}, kOctaves})
            for (const auto shape : {PointShape::Linear, PointShape::Square, PointShape::Slow,
                                     PointShape::FastEnd, PointShape::Bezier}) {
                CAPTURE(static_cast<int>(timebase));
                CAPTURE(static_cast<int>(shape));
                EditTxn txn(Session::create(), 1);
                txn.create(TempoPointObj{6, 60, false});
                Envelope env;
                env.target = {kMaster, "volume"};
                env.timebase = timebase;
                env.points = {{0, 5, shape, 0.6}, {14, 320, shape, -0.5}, {20, 2.5}};
                if (timebase == Timebase::Time)
                    for (auto& p : env.points) p.pos = p.pos / 2 + std::max(0.0, p.pos - 6) / 2;
                const Id id = txn.create(env);
                AutomationItem ai;
                ai.envelope = id;
                ai.position = 3;
                ai.length = 6.5;  // cut in the second pass, and by the next one
                ai.sourceLength = 4;
                ai.points = {{0.5, 20, shape, 0.3}, {3, 160, shape}, {4, 10}};
                txn.create(ai);
                ai.position = 9;
                ai.length = 6;
                ai.loop = false;
                txn.create(ai);
                const Session s = requireValue(txn.commit());
                const auto domain = [&](double v) { return scale.to ? scale.to(v) : v; };
                const auto played = [&](double beat) {
                    const EnvCurve under(env.points, *s.timeMap, timebase, scale);
                    if (beat < 3 || beat >= 15)
                        return domain(under.at(
                            timebase == Timebase::Time ? s.timeMap->secondsAt(beat) : beat, 0));
                    const double start = beat < 9 ? 3 + 4 * std::floor((beat - 3) / 4) : 9;
                    return automationPassValueAt(
                        ai.points, 4, 0, beat - start, domain,
                        [&](double x) { return s.timeMap->secondsAt(start + x); });
                };
                for (const auto& [from, to] : {std::pair{0.0, 20.0}, {4.0, 8.2}, {8.0, 12.0}}) {
                    auto piece = playedPiece(s, id, from, to, scale);
                    REQUIRE(piece.size() >= 2);
                    CHECK(piece.front().pos == 0);
                    CHECK(piece.back().pos == to - from);
                    CHECK(std::ranges::is_sorted(piece, {}, &EnvPoint::pos));
                    for (auto& p : piece) p.pos += from;
                    const EnvCurve again(piece, *s.timeMap, Timebase::Beats, scale);
                    // A piece of an S-shape is within a thousandth of what the whole one moves.
                    const double most = scale.to ? 0.007 : 0.35;
                    for (double beat = from + 0.03; beat < to; beat += 0.1) {
                        CAPTURE(beat);
                        CHECK(std::abs(domain(again.at(beat, 0)) - played(beat)) <
                              (shape == PointShape::Slow ? most : most * 1e-6));
                    }
                }
                if (scale.to) continue;  // points alone are read on a linear scale
                const auto points = playedPoints(s, id);
                CHECK(std::ranges::is_sorted(points, {}, &EnvPoint::pos));
                const EnvCurve whole(points, *s.timeMap, timebase);
                for (double beat = 0.03; beat < 20; beat += 0.1) {
                    CAPTURE(beat);
                    const double pos =
                        timebase == Timebase::Time ? s.timeMap->secondsAt(beat) : beat;
                    CHECK(std::abs(whole.at(pos, 0) - played(beat)) <
                          (shape == PointShape::Slow ? 0.35 : 0.35e-6));
                }
            }
}

TEST_CASE("an automation item that doesn't loop holds its last value") {
    EditTxn txn(Session::create(), 1);
    Envelope env;
    env.target = {kMaster, "volume"};
    const Id id = txn.create(env);
    AutomationItem ai;
    ai.envelope = id;
    ai.position = 2;
    ai.length = 6;
    ai.sourceLength = 2;
    ai.loop = false;
    ai.points = {{0, -20}, {2, -10}, {2, -4}};
    txn.create(ai);
    const auto points = effectivePoints(requireValue(txn.commit()), id);
    CHECK(pointsValueAt(points, 3, 0) == doctest::Approx(-15));
    CHECK(pointsValueAt(points, 4.1, 0) == doctest::Approx(-4));
    CHECK(pointsValueAt(points, 7, 0) == doctest::Approx(-4));
    const auto pass = [&](double at) {
        return automationPassValueAt(
            ai.points, ai.sourceLength, 0, at, [](double v) { return v; },
            [](double x) { return x; });
    };
    CHECK(pass(1) == doctest::Approx(-15));
    CHECK(pass(5) == doctest::Approx(-4));
}
