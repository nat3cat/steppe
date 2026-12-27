// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Automation that goes along with items.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

#include "supple/model/automation_move.h"
#include "supple/test/result.h"

using namespace supple;
using namespace supple::model;

namespace {
OwnValueOf levels(const Session& s) {
    return [&s](const EnvTarget& target) { return mixerValue(s, target); };
}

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
            AutomationMove move(before, {}, levels(before));
            auto pieces = automationOver(before, from, {});
            for (auto& piece : pieces) {
                if (copy)
                    piece.itemIds.clear();
                else
                    move.clear(piece.target, from.from, from.to);
            }
            for (auto& piece : pieces) {
                piece.target.object = to;
                if (at) REQUIRE(move.lay(piece, *at));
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

TEST_CASE("what is laid down takes the place of the automation items there, and only there") {
    Song song;
    const Id env = song.envelope({{0, -10}, {4, 0}, {8, -10}});
    const auto item = [&](double position, double length, double source, PointShape shape,
                          int pool = 0) {
        return song.edit([&](EditTxn& txn) {
            AutomationItem ai;
            ai.envelope = env;
            ai.position = position;
            ai.length = length;
            ai.sourceLength = source;
            ai.points = {{0, -30, shape}, {source / 2, -20, shape}, {source, -40}};
            ai.pool = pool;
            return txn.create(ai);
        });
    };
    // The curve between 0 and 8 laid down at 40, and what was heard around it.
    const auto lay = [&] {
        const auto played = [&] { return playedPiece(song.session, env, 0, 70); };
        const auto at = [&](const std::vector<EnvPoint>& points, double beat) {
            return EnvCurve(points, *song.session.timeMap, Timebase::Beats).at(beat, 99);
        };
        const auto before = played();
        song.move({song.track, 0, 8}, 40, true, song.track);
        REQUIRE(checkInvariants(song.session));
        const auto after = played();
        for (double beat = 20.05; beat < 70; beat += 0.1) {
            CAPTURE(beat);
            const double expected =
                beat > 40 && beat < 48 ? -2.5 * std::abs(beat - 44) : at(before, beat);
            CHECK(std::abs(at(after, beat) - expected) < 0.02);
        }
    };
    const auto items = [&] { return song.session.autoItems.size(); };
    SUBCASE("those inside go") {
        item(40, 8, 8, PointShape::Linear);
        lay();
        CHECK(items() == 0);
    }
    SUBCASE("one that reaches in ends before it") {
        const Id reaches = item(37, 6, 8, PointShape::Linear, 1);
        lay();
        CHECK(items() == 1);
        CHECK(song.session.autoItems.find(reaches)->length == doctest::Approx(3));
        CHECK(song.session.autoItems.find(reaches)->pool == 1);
    }
    SUBCASE("one that reaches out begins behind it, in the middle of its curve") {
        for (const auto shape : {PointShape::Linear, PointShape::Square, PointShape::FastStart}) {
            item(46, 6, 6, shape);
            lay();
        }
        CHECK(items() == 1);
    }
    SUBCASE("a loop goes on behind it, with the passes that were not touched") {
        const Id loop = item(36, 24, 5, PointShape::Linear, 3);
        lay();
        CHECK(items() == 3);
        CHECK(song.session.autoItems.find(loop)->length == doctest::Approx(4));
        const auto rest =
            std::find_if(song.session.autoItems.begin(), song.session.autoItems.end(),
                         [&](const auto& e) { return e.id != loop && e.value->pool == 3; });
        REQUIRE(rest != song.session.autoItems.end());
        CHECK(rest->value->position == doctest::Approx(51));
        CHECK(rest->value->length == doctest::Approx(9));
    }
    SUBCASE("one that another hides stays hidden") {
        item(36, 20, 20, PointShape::Linear);
        item(41, 4, 4, PointShape::Linear);
        lay();
        CHECK(items() == 1);
    }
    SUBCASE("the passes hold what is scaled") {
        const Id scaled = item(36, 24, 5, PointShape::Slow);
        song.edit([&](EditTxn& txn) {
            txn.modify<AutomationItem>(scaled, [](AutomationItem& ai) {
                ai.baseline = -20;
                ai.amplitude = 0.5;
            });
            return Id{};
        });
        lay();
    }
}

namespace {
// A lane of one track, and what it plays.
struct Lane {
    Song song;
    Id env;
    ScaleOf scale;
    double near = 1e-6;  // on the scale: a piece of an S-shape misses it a little

    explicit Lane(std::vector<EnvPoint> points = {}) : env(song.envelope(std::move(points))) {}
    Id item(double position, double length, double source, std::vector<EnvPoint> points,
            bool loop = false) {
        return song.edit([&](EditTxn& txn) {
            AutomationItem ai;
            ai.envelope = env;
            ai.position = position;
            ai.length = length;
            ai.sourceLength = source;
            ai.points = std::move(points);
            ai.loop = loop;
            return txn.create(ai);
        });
    }
    std::vector<EnvPoint> played() const {
        return playedPiece(song.session, env, 0, 40, scale ? scale({}) : EvenScale{});
    }
    double at(const std::vector<EnvPoint>& points, double beat) const {
        return EnvCurve(points, *song.session.timeMap, Timebase::Beats,
                        scale ? scale({}) : EvenScale{})
            .at(beat, 99);
    }
    // Runs an edit, after which the lane plays what `there` says, and elsewhere what it did.
    void edit(const std::function<void(AutomationMove&)>& run,
              const std::function<std::optional<double>(double)>& there) {
        const auto before = played();
        song.edit([&](EditTxn& txn) {
            const Session was = song.session;
            AutomationMove move(was, scale, levels(was));
            run(move);
            move.commit(txn);
            return Id{};
        });
        REQUIRE(checkInvariants(song.session));
        const auto after = played();
        for (double beat = 0.05; beat < 40; beat += 0.1) {
            CAPTURE(beat);
            const double was = at(before, beat), expected = there(beat).value_or(was);
            const auto even = [&](double v) { return scale ? scale({}).to(v) : v; };
            CHECK(std::abs(even(at(after, beat)) - even(expected)) < near);
        }
    }
    // Lays a level over [from, to].
    void lay(double from, double to, double value) {
        edit(
            [&](AutomationMove& move) {
                REQUIRE(move.lay({{song.track, "volume"},
                                  Timebase::Beats,
                                  to - from,
                                  {{0, value}, {to - from, value}},
                                  {},
                                  {}},
                                 from));
            },
            [&](double beat) {
                return beat > from && beat < to ? std::optional(value) : std::nullopt;
            });
    }
};
}  // namespace

TEST_CASE("what is left of an automation item that ends inside a segment plays on as it did") {
    std::function<void(Lane&, const std::vector<EnvPoint>&)> items;
    SUBCASE("its edge was dragged in") {
        items = [](Lane& lane, const auto& curve) { lane.item(0, 3, 4, curve); };
    }
    SUBCASE("a later one cuts it") {
        items = [](Lane& lane, const auto& curve) {
            lane.item(0, 4, 4, curve);
            lane.item(3, 4, 4, {{0, 5}});
        };
    }
    SUBCASE("the last pass of a loop") {
        items = [](Lane& lane, const auto& curve) {
            lane.item(0, 7, 4, curve, true);
            lane.lay(5, 6, 3);
        };
    }
    SUBCASE("it has a point behind its end") {
        items = [](Lane& lane, auto curve) {
            curve.back().pos = 5;
            lane.item(0, 3, 4, curve);
        };
    }
    SUBCASE("it goes on behind its source") {
        items = [](Lane& lane, const auto& curve) {
            lane.item(0, 8, 2, curve);
            lane.lay(5, 6, 3);
        };
    }
    for (const auto shape : {PointShape::Linear, PointShape::Square, PointShape::Slow,
                             PointShape::FastStart, PointShape::Bezier})
        for (const bool logarithmic : {false, true}) {
            CAPTURE(static_cast<int>(shape));
            CAPTURE(logarithmic);
            Lane lane({{0, 1}, {40, 1}});
            lane.near = 0.18;
            if (logarithmic) {
                lane.scale = [](const EnvTarget&) {
                    return EvenScale{[](double v) { return std::log(v); },
                                     [](double v) { return std::exp(v); }};
                };
                lane.near = 0.0046 * 2;
            }
            items(lane, {{0, 1, shape, 0.6}, {4, 100}});
            lane.lay(1, 2, 2);
            lane.lay(2.2, 2.5, 3);  // into what the first left
        }
}

TEST_CASE("an automation item of a take plays on where the song's start cuts it") {
    Song song;
    Id take, env, ai;
    song.edit([&](EditTxn& txn) {
        FxInstance fx;
        fx.plugin.id = "test.synth";
        Take t;
        t.chain = {txn.create(fx)};
        Item item;
        item.track = song.track;
        item.position = 4;
        item.length = 8;
        take = txn.create(t);
        item.takes = {take};
        item.activeTake = take;
        txn.create(item);
        env = txn.create(Envelope{.target = {t.chain[0], "clap:0"}, .points = {}});
        AutomationItem lane;
        lane.envelope = env;
        lane.position = 2;
        lane.length = 7;
        lane.sourceLength = 4;
        lane.points = {{0, -20, PointShape::Slow}, {4, -4}};
        lane.loop = true;
        return ai = txn.create(lane);
    });
    const auto played = [&](double beat) {
        return EnvCurve(playedPiece(song.session, env, 0, 11, {}), *song.session.timeMap,
                        Timebase::Beats)
            .at(beat, 99);
    };
    std::vector<double> was;
    for (double beat = 3.25; beat < 9; beat += 0.5) was.push_back(played(beat));
    song.edit([&](EditTxn& txn) {
        const Session before = song.session;
        moveTakeLanes(txn, before, {take}, 4, 1, Timebase::Beats, *before.timeMap, {});
        return Id{};
    });
    CHECK(song.session.autoItems.find(ai)->position == 3);  // the passes that begin after it
    for (std::size_t i = 0; i < was.size(); ++i) {
        CAPTURE(i);
        CHECK(std::abs(played(0.25 + 0.5 * static_cast<double>(i)) - was[i]) < 0.02);
    }
}

TEST_CASE("what a later automation item hides stays hidden when that is taken away") {
    Lane lane({{0, -10}, {40, -10}});
    lane.item(0, 12, 12, {{0, -30}});
    std::optional<Id> moves;
    const auto take = [&](double from, double to) {
        // Their edges: what is drawn under them.
        lane.edit([&](AutomationMove& move) { move.clear({lane.song.track, "volume"}, from, to); },
                  [&](double beat) {
                      return beat > from && beat < to ? std::optional(-10) : std::nullopt;
                  });
    };
    SUBCASE("the rest of an earlier one") {
        moves = lane.item(4, 4, 4, {{0, -20}});
        take(4, 8);
    }
    SUBCASE("which begins where it does") {
        lane.item(4, 10, 10, {{0, -40}});
        moves = lane.item(4, 4, 4, {{0, -20}});
        take(4, 8);
    }
    SUBCASE("but one that the earlier itself hides stays") {
        moves = lane.item(4, 4, 4, {{0, -20}});
        lane.item(6, 8, 8, {{0, -40}});
        lane.edit(
            [&](AutomationMove& move) { move.clear({lane.song.track, "volume"}, 4, 8); },
            [&](double beat) { return beat > 4 && beat < 6 ? std::optional(-10) : std::nullopt; });
        CHECK(lane.song.session.autoItems.size() == 2);
    }
    CHECK_FALSE(lane.song.session.autoItems.contains(*moves));
}

TEST_CASE("an automation item goes along as far as it plays") {
    Lane lane({{0, -10}, {40, -10}});
    const Id moves = lane.item(4, 4, 4, {{0, -20}, {4, -24}});
    const Id later = lane.item(6, 8, 8, {{0, -40}});
    const auto item = [&](Id id) { return *lane.song.session.autoItems.find(id); };
    double to = 8;
    SUBCASE("without the one that cuts it") {
        SUBCASE("") {}
        SUBCASE("a copy") { lane.song.move({lane.song.track, 4, 8}, 30, true, lane.song.track); }
        CHECK(item(moves).length == 4);
    }
    SUBCASE("where one that never plays stays") {
        const Id hidden = lane.item(6, 1, 1, {{0, -50}});
        const Id hides = lane.item(6, 9, 9, {{0, -40}});
        lane.song.move({lane.song.track, 4, 8}, 20, false, lane.song.track);
        CHECK(item(hidden).position == 6);
        CHECK(item(hides).position == 6);
        return;
    }
    SUBCASE("whole, with the one that cuts it") { to = 14; }
    lane.song.move({lane.song.track, 4, to}, 20, false, lane.song.track);
    CHECK(item(moves).position == 20);
    CHECK(item(moves).length == (to == 8 ? 2 : 4));
    CHECK(item(later).position == (to == 8 ? 6 : 22));
    const auto played = lane.played();
    CHECK(lane.at(played, 21) == doctest::Approx(-21));
    CHECK(lane.at(played, 23) == (to == 8 ? -10 : -40));
    if (lane.song.session.autoItems.size() > 2) CHECK(lane.at(played, 33) == -10);
}

TEST_CASE("a lane that automation items alone hold plays on around what is laid on it") {
    Lane lane;
    const std::vector<EnvPoint> curve{{0, -20}, {4, -12}};
    SUBCASE("in one, at the control's own value") {
        lane.item(0, 8, 8, curve);
        lane.lay(2, 4, -30);
    }
    SUBCASE("behind the last") {
        lane.item(0, 4, 4, curve);
        lane.lay(8, 10, -5);
    }
    SUBCASE("before the first") {
        lane.item(8, 4, 4, curve);
        lane.lay(2, 4, -5);
    }
    SUBCASE("over an edge, and the way to the next") {
        lane.item(0, 4, 4, curve);
        lane.item(12, 4, 4, curve, true);
        lane.item(20, 9, 4, curve, true);
        lane.lay(3, 6, -5);
        lane.lay(16, 18, -5);
        lane.lay(25, 26, -5);
    }
    SUBCASE("what it plays there anyway") {
        lane.item(0, 4, 4, curve);
        lane.lay(8, 10, -12);
        CHECK(lane.song.session.envelopes.find(lane.env)->points.empty());
        CHECK(lane.song.session.autoItems.size() == 1);
    }
}

TEST_CASE("an automation item that is laid on a control nobody drew on leaves it around") {
    Lane lane;
    AutomationItem ai;
    ai.position = 1;
    ai.length = ai.sourceLength = 2;
    ai.points = {{0, -5}};
    AutomationPiece piece{{lane.song.track, "volume"}, Timebase::Beats, 4, {}, {ai}, {}};
    SUBCASE("alone") {}
    SUBCASE("with the points around it") { piece.points = {{0, -30}, {4, -30}}; }
    lane.edit([&](AutomationMove& move) { REQUIRE(move.lay(piece, 8)); },
              [](double beat) { return beat > 9 && beat < 11 ? -5.0 : -30.0; });
}

TEST_CASE("an automation item that moves onto another one takes its place") {
    Song song;
    const Id env = song.envelope({});
    const auto item = [&](double position, double value) {
        return song.edit([&](EditTxn& txn) {
            AutomationItem ai;
            ai.envelope = env;
            ai.position = position;
            ai.points = {{0, value}};
            return txn.create(ai);
        });
    };
    const Id moves = item(0, -5);
    item(8, -50);
    song.move({song.track, 0, 4}, 8, false, song.track);
    CHECK(song.session.autoItems.size() == 1);
    CHECK(song.session.autoItems.find(moves)->position == 8);
    song.move({song.track, 8, 12}, 10, true, song.track);  // half onto itself
    CHECK(song.session.autoItems.size() == 2);
    CHECK(song.session.autoItems.find(moves)->length == doctest::Approx(2));
}

TEST_CASE("automation that comes and goes leaves no points where the curve is as it was") {
    const auto wander = [](Song& song, double from, double to) {
        for (const double at : {to, from, to + 7, from + 1, from}) {
            song.move({song.track, from, from + 4}, at, false, song.track);
            from = at;
        }
    };
    for (const auto timebase : {Timebase::Beats, Timebase::Time}) {
        CAPTURE(timebase == Timebase::Time);
        for (const auto& around : {std::vector<EnvPoint>{{0, -10}, {40, -10}},
                                   {{0, -20}, {40, 0}},  // across the tempo change
                                   {{0, -4, PointShape::Square}, {40, -8}}}) {
            Song song;
            const Id env = song.envelope(around, timebase);
            const auto before = song.session.envelopes.find(env)->points;
            song.edit([&](EditTxn& txn) {  // a ride over beats 4 to 8
                const Session was = song.session;
                AutomationMove move(was, {}, levels(was));
                REQUIRE(move.lay({{song.track, "volume"},
                                  Timebase::Beats,
                                  4,
                                  {{0, -30}, {2, -1}, {4, -30}},
                                  {},
                                  {}},
                                 4));
                move.commit(txn);
                return Id{};
            });
            const auto once = song.session.envelopes.find(env)->points;
            // (A curve that holds until its next point needs none where the ride begins.)
            CHECK(once.size() ==
                  before.size() + (around.front().shape == PointShape::Square ? 4 : 5));
            wander(song, 4, 20);
            const auto& points = song.session.envelopes.find(env)->points;
            REQUIRE(points.size() == once.size());
            for (std::size_t i = 0; i < points.size(); ++i) {
                CHECK(points[i].pos == doctest::Approx(once[i].pos));
                CHECK(points[i].value == doctest::Approx(once[i].value));
                CHECK(points[i].shape == once[i].shape);
            }
            song.move({song.track, 4, 8}, std::nullopt, false, song.track);
            CHECK(song.session.envelopes.find(env)->points.size() == before.size());
        }
    }
    // A lane that had nothing but the ride is a level again.
    Song song;
    const Id env = song.envelope({{4, -30}, {4, -20}, {6, -1}, {8, -20}, {8, -30}});
    song.move({song.track, 4, 8}, 20, false, song.other);
    CHECK(levelEnvelope(song.session, env));
}

TEST_CASE("a control without an envelope plays its own value around what is laid on it") {
    Song song;
    const EnvTarget knob{song.track, "pan"};
    const auto lay = [&](const AutomationPiece& piece, std::optional<double> own) {
        const Session before = song.session;
        EditTxn txn(before, before.version + 1);
        AutomationMove move(before, {}, [&](const EnvTarget&) { return own; });
        if (!move.lay(piece, 8)) return false;
        move.commit(txn);
        song.session = requireValue(txn.commit());
        return true;
    };
    AutomationItem ai;
    ai.position = 1;
    ai.length = ai.sourceLength = 2;
    ai.points = {{0, 50}};
    AutomationPiece piece{knob, Timebase::Beats, 4, {}, {ai}, {}};
    SUBCASE("points") { piece.points = {{0, 50}, {1, 50}, {3, 50}, {4, 50}}; }
    SUBCASE("automation items alone") {}
    SUBCASE("points at its own value") { piece.points = {{0, -40}, {4, -40}}; }
    CHECK_FALSE(lay(piece, std::nullopt));
    CHECK(song.session.envelopes.empty());
    REQUIRE(lay(piece, -40));
    REQUIRE(song.session.envelopes.size() == 1);
    const auto played = playedPiece(song.session, song.session.envelopes.begin()->id, 0, 20);
    const EnvCurve curve(played, *song.session.timeMap, Timebase::Beats);
    for (const auto& [beat, value] :
         {std::pair{0.0, -40.0}, {7.9, -40.0}, {9.5, 50.0}, {12.1, -40.0}, {19.0, -40.0}}) {
        CAPTURE(beat);
        CHECK(curve.at(beat, 99) == value);
    }
}
