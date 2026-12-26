// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Automation that goes along with items.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

#include "supple/model/automation_move.h"
#include "supple/test/result.h"

using namespace supple;
using namespace supple::model;

namespace {
// Two channels and, from beat 12 on, half the tempo.
struct Song {
    Session session;
    Id track, other;

    Song() {
        EditTxn txn(Session::create(), 1);
        txn.create(TempoPointObj{12, 60, false});
        for (Id* made : {&track, &other}) {
            Track strip;
            strip.parent = kMaster;
            strip.volumeDb = -30;
            *made = txn.create(strip);
            txn.modify<Track>(kMaster, [&](Track& m) { m.children.push_back(*made); });
        }
        session = requireValue(txn.commit());
    }
    double seconds(double beat) const { return session.timeMap->secondsAt(beat); }
    // An envelope with points at these beats.
    Id envelope(std::vector<EnvPoint> points, Timebase timebase = Timebase::Beats) {
        if (timebase == Timebase::Time)
            for (auto& point : points) point.pos = seconds(point.pos);
        return edit([&](EditTxn& txn) {
            return txn.create(
                Envelope{.target = {track, "volume"}, .timebase = timebase, .points = points});
        });
    }
    template <class Fn>
    Id edit(Fn&& fn) {
        EditTxn txn(session, session.version + 1);
        const Id made = fn(txn);
        session = requireValue(txn.commit());
        return made;
    }
    // Reads `from`, takes it away unless it is a copy, and lays it down at `at` of `to`.
    void move(const AutomationStretch& from, std::optional<double> at, bool copy, Id to) {
        const Session before = session;
        edit([&](EditTxn& txn) {
            AutomationMove move(before, {});
            auto pieces = automationOver(before, from, {});
            for (auto& piece : pieces) {
                if (copy)
                    piece.itemIds.clear();
                else
                    move.clear(piece.target, from.from, from.to);
            }
            for (auto& piece : pieces) {
                piece.target.object = to;
                if (at) move.lay(piece, *at);
            }
            move.commit(txn);
            return Id{};
        });
    }
    double value(Id env, double beat) const { return value(session, env, beat); }
    static double value(const Session& s, Id env, double beat) {
        const Envelope& e = *s.envelopes.find(env);
        return EnvCurve(e.points, *s.timeMap, e.timebase)
            .at(e.timebase == Timebase::Time ? s.timeMap->secondsAt(beat) : beat, 99);
    }
};
}  // namespace

TEST_CASE("a stretch of automation plays the same somewhere else, and the rest stays as it was") {
    for (const auto timebase : {Timebase::Beats, Timebase::Time})
        for (const auto keeps : {Timebase::Beats, Timebase::Time})
            for (const auto shape : {PointShape::Linear, PointShape::Square, PointShape::Slow,
                                     PointShape::FastStart, PointShape::Bezier})
                for (const bool copy : {false, true}) {
                    CAPTURE(static_cast<int>(timebase));
                    CAPTURE(static_cast<int>(keeps));
                    CAPTURE(static_cast<int>(shape));
                    CAPTURE(copy);
                    Song song;
                    const Id env = song.envelope({{0, -20, shape, 0.6},
                                                  {5, -2, shape, -0.4},
                                                  {5, -9, shape},
                                                  {7, -14, shape, 0.3},
                                                  {11, -4, shape},
                                                  {30, -18, shape}},
                                                 timebase);
                    const Session before = song.session;
                    // Its edges cut a segment each.
                    song.move({song.track, 3, 9, keeps}, 14, copy, song.track);
                    REQUIRE(checkInvariants(song.session));
                    const double half = keeps == Timebase::Time ? 0.5 : 1;  // the tempo there
                    const auto was = [&](double beat) { return Song::value(before, env, beat); };
                    // A piece of an S-shape misses it by a thousandth of what it moves.
                    const auto near = [](double x, double y) { return std::abs(x - y) < 0.018; };
                    for (double beat = 0.05; beat < 6; beat += 0.1) {
                        CAPTURE(beat);
                        CHECK(near(song.value(env, 14 + beat * half), was(3 + beat)));
                    }
                    for (double beat = 0.05; beat < 32; beat += 0.1) {
                        CAPTURE(beat);
                        if (beat > 14 && beat < 14 + 6 * half) continue;
                        double value = was(beat);
                        if (!copy && beat > 3 && beat < 9)  // straight from edge to edge
                            value = shape == PointShape::Square
                                        ? was(3)
                                        : was(3) + (was(9) - was(3)) * (beat - 3) / 6;
                        CHECK(near(song.value(env, beat), value));
                    }
                }
}

TEST_CASE("a stretch that goes a little further lies over where it was") {
    Song song;
    const Id env = song.envelope({{0, -10}, {4, 0}, {8, -10}});
    song.move({song.track, 2, 6}, 3, false, song.track);
    for (const auto& [beat, value] : {std::pair{1.0, -7.5},
                                      {2.0, -5.0},
                                      {2.9, -5.0},
                                      {3.1, -4.75},
                                      {5.0, 0.0},
                                      {6.9, -4.75},
                                      {7.5, -8.75},
                                      {9.0, -10.0}}) {
        CAPTURE(beat);
        CHECK(song.value(env, beat) == doctest::Approx(value));
    }
}

TEST_CASE("taking automation away leaves its edges, and a stretch nothing is drawn in as it is") {
    Song song;
    const Id env = song.envelope({{0, -10}, {4, 0}, {8, -10}});
    song.move({song.track, 4.5, 7}, std::nullopt, false, song.track);
    CHECK(song.session.envelopes.find(env)->points ==
          std::vector<EnvPoint>{{0, -10}, {4, 0}, {8, -10}});
    song.move({song.track, 2, 6}, std::nullopt, false, song.track);
    CHECK(song.session.envelopes.find(env)->points ==
          std::vector<EnvPoint>{{0, -10}, {2, -5}, {6, -5}, {8, -10}});
}

TEST_CASE("automation laid on another track is at that track's own level around it") {
    Song song;
    song.envelope({{0, -10}, {4, 0}, {8, -10}});
    song.move({song.track, 2, 6}, 20, true, song.other);
    REQUIRE(song.session.envelopes.size() == 2);
    const auto& made = *std::prev(song.session.envelopes.end());
    CHECK(made.value->target == EnvTarget{song.other, "volume"});
    for (const auto& [beat, value] : {std::pair{0.0, -30.0},
                                      {19.9, -30.0},
                                      {20.0, -5.0},
                                      {22.0, 0.0},
                                      {23.9, -4.75},
                                      {24.1, -30.0},
                                      {40.0, -30.0}}) {
        CAPTURE(beat);
        CHECK(song.value(made.id, beat) == doctest::Approx(value));
    }
    // A level nobody drew on is the track's, not a stretch's.
    Song level;
    level.envelope({{0, -10}});
    CHECK_FALSE(hasAutomation(level.session, level.track));
    CHECK(automationOver(level.session, {level.track, 0, 8}, {}).empty());
}

TEST_CASE("the automation items that lie wholly in a stretch go along") {
    Song song;
    const Id env = song.envelope({});
    const auto item = [&](double position, double length) {
        return song.edit([&](EditTxn& txn) {
            AutomationItem ai;
            ai.envelope = env;
            ai.position = position;
            ai.length = ai.sourceLength = length;
            ai.points = {{0, -10}, {length, 0}};
            return txn.create(ai);
        });
    };
    const Id inside = item(4, 2), across = item(7, 4);
    song.move({song.track, 4, 8}, 20, false, song.track);
    CHECK(song.session.autoItems.find(inside)->position == 20);
    CHECK(song.session.autoItems.find(across)->position == 7);
    song.move({song.track, 20, 24}, 30, true, song.track);
    CHECK(song.session.autoItems.size() == 3);
    CHECK(song.session.autoItems.find(inside)->position == 20);
    song.move({song.track, 20, 24}, 0, false, song.other);
    CHECK(song.session.envelopes.find(song.session.autoItems.find(inside)->envelope)->target ==
          EnvTarget{song.other, "volume"});
}
