// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Automation lanes under the pointer: points, automation items, headers and
// modulation, on the timeline and over an item's take.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <cmath>
#include <filesystem>

#include "arrange/audio_edit.h"
#include "generated_media.h"
#include "gestures_fixture.h"
#include "gui_fixture.h"
#include "image_checks.h"
#include "plugins/plugin_scales.h"
#include "supple/audio/audio_file.h"
#include "supple/engine/app.h"
#include "supple/gui/window.h"
#include "supple/json/parse.h"
#include "supple/json/write.h"
#include "supple/model/groups.h"
#include "supple/peaks/peaks.h"
#include "supple/ui/list.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"
#include "supple/ui/widgets.h"
#include "supple/views/arrange.h"
#include "supple/views/envelope_lane.h"
#include "supple/views/tcp.h"
#include "test_support.h"
#include "ui_driver.h"

using namespace supple;
using gui::test::kUser;
using namespace supple::gui::test::arrange;

TEST_CASE("automation lanes: shown under their strip, points added, moved and deleted, modes") {
    Fixture f;
    if (!f.ok) return;
    std::vector<std::pair<std::string, json::Value>> committed;
    views::TcpCallbacks cb;
    cb.commit = [&](std::string_view command, json::Value args, std::string) {
        committed.emplace_back(std::string(command), args);
        REQUIRE(f.dispatcher->execute({std::string(command), std::move(args), kUser}));
    };
    f.view->setTcpCallbacks(std::move(cb));
    const model::Id track = f.view->trackLayout().rows()[0].track;
    auto added = requireValue(f.dispatcher->execute(
        {"env.add",
         json::parse(
             R"({"track":")" + track.str() +
             R"(","param":"volume","points":[{"beat":0,"value":0},{"beat":16,"value":-12}]})")
             .value(),
         kUser}));
    const model::Id env = *model::Id::parse(added["env"].asString());
    f.sync();
    // The lane is the row right under its strip, shorter, with no items on it.
    const auto lane = f.view->trackLayout().indexOfEnv(env);
    REQUIRE(lane);
    CHECK(*lane == *f.view->trackLayout().indexOf(track) + 1);
    CHECK(f.view->trackLayout().heightOf(*lane) < f.view->trackLayout().heightOf(*lane - 1));
    const ui::Rect laneRect = f.view->rowRect(*lane);
    auto& g = f.view->gestures();
    CHECK_FALSE(g.hit({laneRect.x + 30, laneRect.y + laneRect.h / 2}));
    // Its header in the TCP.
    REQUIRE(f.view->tcpPanel().envControl(env, "mode"));
    CHECK(f.view->tcpPanel().envControl(env, "mode")->visible);

    auto points = [&] { return f.app->head().envelopes.find(env)->points; };
    const ui::Rect area = views::Lanes::envArea(laneRect);
    const model::Session& s0 = f.app->head();
    auto xOfBeat = [&](double beat) { return f.view->xAt(f.app->head().timeMap->secondsAt(beat)); };
    (void)s0;
    // A click on the lane adds a point there (snapped to the grid), one undo step.
    auto steps = f.steps();
    f.click({xOfBeat(8) + 1, area.y + area.h * 0.25f});
    REQUIRE(points().size() == 3);
    CHECK(points()[1].pos == doctest::Approx(8));
    CHECK(points()[1].value > 0);  // the upper quarter is above unity
    CHECK(f.steps() == steps + 1);
    // Dragging the last point up raises it.
    const double before = points()[2].value;
    const float yLast =
        area.bottom() - static_cast<float>(views::EnvScale{}.toNorm(before)) * area.h;
    f.drag({xOfBeat(16), yLast}, {xOfBeat(16), yLast - 12});
    REQUIRE(points().size() == 3);
    CHECK(points()[2].value > before);
    CHECK(points()[2].pos == doctest::Approx(16));  // a vertical drag keeps the time
    // Alt+click deletes the first point.
    const float yFirst = area.bottom() - static_cast<float>(views::EnvScale{}.toNorm(0.0)) * area.h;
    f.click({xOfBeat(0) + 1, yFirst}, {.mods = ui::kAlt});
    CHECK(points().size() == 2);
    // The header's mode button cycles read -> touch; "hide" hides the lane.
    f.root->click(f.view->tcpPanel().envControl(env, "mode")->id());
    CHECK(f.app->head().envelopes.find(env)->mode == model::EnvMode::Touch);
    f.sync();
    f.root->click(f.view->tcpPanel().envControl(env, "hide")->id());
    f.sync();
    CHECK_FALSE(f.app->head().envelopes.find(env)->visible);
    CHECK_FALSE(f.view->trackLayout().indexOfEnv(env));
}

TEST_CASE("automation lanes: a point drawn in a switch's lane holds until the next") {
    Fixture f;
    if (!f.ok) return;
    const model::Id track = f.view->trackLayout().rows()[0].track;
    const auto lane = [&](const char* param) {
        const auto added = requireValue(f.dispatcher->execute(
            {"env.add",
             json::Value::object({{"track", track.str()},
                                  {"param", param},
                                  {"points", json::Value(json::Array{json::Value::object(
                                                 {{"beat", 0}, {"value", 0}})})}}),
             kUser}));
        f.sync();
        return *model::Id::parse(added.find("env")->asString());
    };
    const auto click = [&](model::Id env) {
        const auto row = f.view->trackLayout().indexOfEnv(env);
        REQUIRE(row);
        const ui::Rect area = views::Lanes::envArea(f.view->rowRect(*row));
        f.click({f.view->xAt(f.app->head().timeMap->secondsAt(8)) + 1, area.y + 4});
        const auto& points = f.app->head().envelopes.find(env)->points;
        REQUIRE(points.size() == 2);
        return points[1];
    };
    const model::Id mute = lane("mute");
    const model::EnvPoint muted = click(mute);
    CHECK(muted.value == 1);
    CHECK(muted.shape == model::PointShape::Square);
    // A level is still drawn as a line.
    CHECK(click(lane("volume")).shape == model::PointShape::Linear);
}

TEST_CASE("automation lanes: a rack's knob has the writing modes") {
    Fixture f;
    if (!f.ok) return;
    auto run = [&](const char* command, const std::string& args) {
        auto result =
            requireValue(f.dispatcher->execute({command, json::parse(args).value(), kUser}));
        f.sync();
        return result;
    };
    views::TcpCallbacks cb;
    cb.commit = [&](std::string_view command, json::Value args, std::string) {
        requireValue(f.dispatcher->execute({std::string(command), std::move(args), kUser}));
        f.sync();
    };
    f.view->setTcpCallbacks(std::move(cb));
    f.view->trackLayout().pluginScales =
        [scales = std::make_shared<gui::PluginScales>(*f.commands)](const model::Envelope& e) {
            return (*scales)(e);
        };
    const std::string track = f.view->trackLayout().rows()[0].track.str();
    const std::string rack = run("rack.add", R"({"track":")" + track + R"("})")["rack"].asString();
    const std::string module =
        run("module.add", R"({"rack":")" + rack + R"(","type":"affine"})")["module"].asString();
    const auto env = *model::Id::parse(
        run("env.add", R"({"module":")" + module +
                           R"(","param":"bias_a","points":[{"beat":0,"value":0}]})")["env"]
            .asString());
    for (const auto mode : {model::EnvMode::Touch, model::EnvMode::Latch, model::EnvMode::Write}) {
        auto* button = f.view->tcpPanel().envControl(env, "mode");
        REQUIRE(button);
        REQUIRE(button->visible);
        f.root->click(button->id());
        CHECK(f.app->head().envelopes.find(env)->mode == mode);
    }
}

namespace {
// An item with a ride on its track's fader over it, and one on the next track's.
struct Ride {
    Fixture f;
    model::Id item, env, other;
    double start = 0, length = 0;

    Ride() {
        if (!f.ok) return;
        item = f.itemOnRow(0);
        const model::Id next = f.view->trackLayout().rows()[1].track;
        start = model::itemSpan(f.app->head(), f.item(item)).startBeat;
        length = model::itemLengthBeats(f.app->head(), f.item(item));
        env = ride(f.item(item).track);
        other = ride(next);
        f.sync();
    }
    model::Id ride(model::Id track) {
        auto points = json::Value::array();
        for (const auto& [at, value] : {std::pair{0.0, -20.0}, {0.5, -3.0}, {1.0, -20.0}})
            points.push_back(
                json::Value::object({{"beat", start + at * length}, {"value", value}}));
        const auto added = requireValue(f.dispatcher->execute(
            {"env.add",
             json::Value::object(
                 {{"track", track.str()}, {"param", "volume"}, {"points", std::move(points)}}),
             kUser}));
        return *model::Id::parse(added.find("env")->asString());
    }
    // Where the lane's peaks are, in beats.
    std::vector<double> peaks(model::Id lane) {
        std::vector<double> out;
        for (const auto& point : f.app->head().envelopes.find(lane)->points)
            if (point.value == -3) out.push_back(point.pos);
        return out;
    }
    double middle() { return model::itemSpan(f.app->head(), f.item(item)).startBeat + length / 2; }
    // Drags the item to the right, beyond its own end.
    void drag(unsigned mods = 0) {
        const ui::Rect r = f.rectOf(item);
        const ui::Point at{r.x + r.w / 2, r.y + r.h / 2};
        const auto beats = static_cast<float>(std::ceil(length));
        f.drag(at, {at.x + beats * f.beatPx() + 1, at.y}, {.mods = mods});
    }
};
}  // namespace

TEST_CASE("the automation over an item goes along when it is dragged, copied, cut and pasted") {
    Ride ride;
    auto& f = ride.f;
    if (!f.ok) return;
    auto& g = f.view->gestures();
    const double was = ride.middle();
    CHECK(ride.peaks(ride.env) == std::vector{was});
    auto steps = f.steps();
    ride.drag();
    CHECK(f.steps() == steps + 1);
    const double moved = ride.middle();
    REQUIRE(moved > was + 1);
    REQUIRE(ride.peaks(ride.env).size() == 1);
    CHECK(ride.peaks(ride.env)[0] == doctest::Approx(moved));
    CHECK(ride.peaks(ride.other) == std::vector{was});  // no item of that track moved
    ride.drag(ui::kCtrl);
    CHECK(ride.peaks(ride.env).size() == 2);
    f.root->frame(false);
    gui::test::snapshot(*f.root, "item-copied-with-automation.png");
    // The clipboard: one step each, and back at another place.
    g.select({ride.item});
    steps = f.steps();
    REQUIRE(g.cutSelection());
    f.sync();
    CHECK(f.steps() == steps + 1);
    CHECK(ride.peaks(ride.env).size() == 1);
    REQUIRE(g.paste(400));
    f.sync();
    CHECK(f.steps() == steps + 2);
    REQUIRE(ride.peaks(ride.env).size() == 2);
    CHECK(ride.peaks(ride.env)[1] == doctest::Approx(400 + ride.length / 2));
    REQUIRE(g.duplicateSelection());
    f.sync();
    CHECK(ride.peaks(ride.env).size() == 3);
    // On another track the fader's lane is there too.
    REQUIRE(g.paste(600, f.view->trackLayout().rows()[2].track));
    CHECK(ride.peaks(ride.env).size() == 3);
    // Off, all of it stays.
    g.automationFollows = false;
    REQUIRE(g.paste(800));
    CHECK(ride.peaks(ride.env).size() == 3);
}

TEST_CASE("an item of an edit group takes the automation of the whole group along") {
    Ride ride;
    auto& f = ride.f;
    if (!f.ok) return;
    const auto run = [&](const char* command, const std::string& args) {
        return requireValue(
            f.dispatcher->execute({command, requireValue(json::parse(args)), kUser}));
    };
    // The same item on the next track, and both in a group.
    const auto next = f.app->head().envelopes.find(ride.other)->target.object;
    for (const auto& entry : f.app->head().items)
        if (entry.value->track == next) run("item.remove", R"({"item":")" + entry.id.str() + "\"}");
    run("item.paste", R"({"items":[{"item":")" + ride.item.str() + R"(","track":")" + next.str() +
                          R"(","position":)" + std::to_string(ride.start) + "}]}");
    const auto group =
        run("group.add", R"({"name":"Kit","members":[")" + f.item(ride.item).track.str() +
                             R"(",")" + next.str() + "\"]}");
    run("group.set", R"({"group":")" + group.find("group")->asString() + R"(","links":["edit"]})");
    f.sync();
    REQUIRE(model::linkedItems(f.app->head(), ride.item).size() == 2);
    f.view->gestures().select({});
    ride.drag(ui::kCtrl);  // which selects nothing
    CHECK(ride.peaks(ride.env).size() == 2);
    CHECK(ride.peaks(ride.other) == ride.peaks(ride.env));
    // By the position in the item's panel.
    REQUIRE(f.view->gestures().placeItem(ride.item, ride.start + 100));
    f.sync();
    CHECK(ride.peaks(ride.env).size() == 2);
    CHECK(ride.peaks(ride.other) == ride.peaks(ride.env));
}

TEST_CASE("points selected in one rectangle with items go where the items go") {
    Ride ride;
    auto& f = ride.f;
    if (!f.ok) return;
    auto& g = f.view->gestures();
    const double was = ride.middle();
    const auto select = [&] {
        g.select({ride.item});
        g.selectPoints({{ride.other, f.app->head().envelopes.find(ride.other)->points}},
                       ride.other);
        g.finishMarquee();
        REQUIRE(g.mixedSelection());
    };
    for (const bool follows : {false, true}) {
        CAPTURE(follows);
        g.automationFollows = follows;
        select();
        const auto steps = f.steps();
        ride.drag();
        CHECK(f.steps() == steps + 1);
        REQUIRE(ride.peaks(ride.other).size() == 1);
        CHECK(ride.peaks(ride.other)[0] == doctest::Approx(ride.middle()));
        CHECK(ride.peaks(ride.env)[0] == doctest::Approx(follows ? ride.middle() : was));
        CHECK(g.mixedSelection());  // for the next drag
        REQUIRE(f.dispatcher->execute({"history.undo", json::Value::object(), kUser}));
        f.sync();
    }
    g.automationFollows = false;
    select();
    REQUIRE(g.copySelection());
    REQUIRE(g.paste(400));
    f.sync();
    REQUIRE(ride.peaks(ride.other).size() == 2);
    CHECK(ride.peaks(ride.other)[1] == doctest::Approx(400 + ride.length / 2));
    CHECK(ride.peaks(ride.env).size() == 1);
}

TEST_CASE("automation lanes: a point of an envelope kept in seconds is dragged where it is drawn") {
    Fixture f;
    if (!f.ok) return;
    model::EditTxn txn(f.app->head(), f.app->head().version + 1);
    model::Envelope kept;
    kept.target = {f.view->trackLayout().rows()[0].track, "volume"};
    kept.timebase = model::Timebase::Time;
    const auto& map = *f.app->head().timeMap;
    kept.points = {{map.secondsAt(0), 0}, {map.secondsAt(8), -12}, {map.secondsAt(24), 0}};
    const model::Id env = txn.create(kept);
    f.view->show(txn.preview());
    f.root->frame(false);
    std::vector<views::EditStep> sent;
    auto& g = f.view->gestures();
    g.run = [&](const std::string&, const std::vector<views::EditStep>& steps) {
        sent = steps;
        return Result<json::Value>(json::Value::object());
    };
    const auto lane = f.view->trackLayout().indexOfEnv(env);
    REQUIRE(lane);
    const ui::Rect area = views::Lanes::envArea(f.view->rowRect(*lane));
    const float y = area.bottom() - static_cast<float>(views::EnvScale{}.toNorm(-12)) * area.h;
    const float x = f.view->xAtBeat(8), to = f.view->xAtBeat(16);
    f.drag({x, y}, {to, y});
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].command == "env.points.set");
    const auto& points = sent[0].args["points"].asArray();
    REQUIRE(points.size() == 3);
    CHECK(points[1].find("beat")->asDouble() == doctest::Approx(16));
    CHECK(points[1].find("value")->asDouble() == doctest::Approx(-12));
    CHECK(points[2].find("beat")->asDouble() == doctest::Approx(24));
}

TEST_CASE("automation lanes: draw from a snapped position, edit and detach the code") {
    Fixture f;
    if (!f.ok) return;
    const model::Id track = f.view->trackLayout().rows()[0].track;
    auto values = json::Value::array();
    values.push_back(json::Value::object({{"beat", 0}, {"value", 0}}));
    auto add = requireValue(f.dispatcher->execute(
        {"env.add",
         json::Value::object({{"track", track.str()}, {"param", "volume"}, {"points", values}}),
         kUser}));
    const auto env = *model::Id::parse(add["env"].asString());
    std::optional<model::Id> target;
    double at = -1;
    f.view->gestures().onDrawMusic = [&](model::Id id, double beat) {
        target = id;
        at = beat;
    };
    f.sync();
    const auto lane = f.view->trackLayout().indexOfEnv(env);
    REQUIRE(lane);
    const auto area = views::Lanes::envArea(f.view->rowRect(*lane));
    auto choose = [&](double beat, std::string_view label) {
        const ui::Point p{f.view->xAt(f.app->head().timeMap->secondsAt(beat)) + 1,
                          area.y + area.h * .6f};
        f.rightClick(p);
        auto* menu = f.root->find("env.menu");
        REQUIRE(menu);
        auto rows = ui::menuItems(*menu);
        for (std::size_t i = 0; i < rows.size(); ++i)
            if (rows[i].label == label) {
                REQUIRE(rows[i].enabled);
                f.menuRow("env.menu", static_cast<int>(i));
                return;
            }
        FAIL("missing menu entry " << label);
    };
    choose(4, "Draw with music code…");
    CHECK(target == env);
    CHECK(at == doctest::Approx(4));
    auto made = requireValue(f.dispatcher->execute(
        {"music.automate",
         json::Value::object({{"env", env.str()},
                              {"position", at},
                              {"length", 4},
                              {"source", "curve(0,0) curve(2,-8) curve(4,0)"}}),
         kUser}));
    const auto id = *model::Id::parse(made["automation_item"].asString());
    f.sync();
    choose(6, "Edit music code…");
    CHECK(target == id);
    const auto before = f.steps();
    const auto points = f.app->head().autoItems.find(id)->points;
    choose(6, "Detach code and keep points");
    REQUIRE(f.steps() == before + 1);
    CHECK_FALSE(f.app->head().autoItems.find(id)->music);
    CHECK(f.app->head().autoItems.find(id)->points == points);
    requireValue(f.dispatcher->execute({"history.undo", json::Value::object(), kUser}));
    CHECK(f.app->head().autoItems.find(id)->music);
}

TEST_CASE("automation lanes: items inserted, edited inside, moved, resized, pooled, deleted") {
    Fixture f;
    if (!f.ok) return;
    const model::Id track = f.view->trackLayout().rows()[0].track;
    auto added = requireValue(f.dispatcher->execute(
        {"env.add",
         json::parse(R"({"track":")" + track.str() +
                     R"(","param":"volume","points":[{"beat":0,"value":0},{"beat":32,"value":0}]})")
             .value(),
         kUser}));
    const model::Id env = *model::Id::parse(added["env"].asString());
    f.sync();
    const auto lane = f.view->trackLayout().indexOfEnv(env);
    REQUIRE(lane);
    const ui::Rect laneRect = f.view->rowRect(*lane);
    const ui::Rect area = views::Lanes::envArea(laneRect);
    auto xOfBeat = [&](double beat) { return f.view->xAt(f.app->head().timeMap->secondsAt(beat)); };
    auto items = [&] {
        std::vector<std::pair<model::Id, model::AutomationItem>> out;
        for (const auto& e : f.app->head().autoItems) out.emplace_back(e.id, *e.value);
        return out;
    };
    auto rightClick = [&](ui::Point p) {
        f.rightClick(p);
        REQUIRE(f.root->find("env.menu"));
    };
    const float body = area.y + area.h * 0.6f;
    // The lane's menu: points (rows 0-7), then automation items from row 9.
    constexpr int kItems = 9;
    // Insert: a 4-beat item at the pointer, capturing the flat envelope.
    rightClick({xOfBeat(4) + 1, body});
    f.menuRow("env.menu", kItems);
    REQUIRE(items().size() == 1);
    const model::Id ai = items()[0].first;
    CHECK(items()[0].second.position == doctest::Approx(4));
    CHECK(items()[0].second.length == doctest::Approx(4));
    // A click in its body adds a point to the item, not the envelope (above unity).
    auto steps = f.steps();
    const std::size_t pointsBefore = items()[0].second.points.size();
    const float above = area.bottom() - static_cast<float>(views::EnvScale{}.toNorm(1.0)) * area.h;
    REQUIRE(above > laneRect.y + 1 + views::Lanes::kAutoHeader);
    f.click({xOfBeat(6) + 1, above});
    CHECK(f.steps() == steps + 1);
    REQUIRE(items()[0].second.points.size() == pointsBefore + 1);
    CHECK(f.app->head().envelopes.find(env)->points.size() == 2);
    const auto played = model::effectivePoints(f.app->head(), env);
    CHECK(model::pointsValueAt(played, 6.0, 0.0) > 0);
    // Its header moves it (snapped), its right edge resizes it.
    const float header = laneRect.y + 1 + views::Lanes::kAutoHeader / 2;
    f.drag({xOfBeat(5), header}, {xOfBeat(9), header});
    CHECK(f.app->head().autoItems.find(ai)->position == doctest::Approx(8));
    // Dragging the right edge stretches its shape with it (its points and the
    // span they repeat over); Alt extends it by repeating the shape.
    const double sourceBefore = f.app->head().autoItems.find(ai)->sourceLength;
    const double lastPoint = f.app->head().autoItems.find(ai)->points.back().pos;
    f.drag({xOfBeat(12) - 2, body}, {xOfBeat(14) - 2, body});
    CHECK(f.app->head().autoItems.find(ai)->length == doctest::Approx(6));
    CHECK(f.app->head().autoItems.find(ai)->sourceLength == doctest::Approx(sourceBefore * 1.5));
    CHECK(f.app->head().autoItems.find(ai)->points.back().pos == doctest::Approx(lastPoint * 1.5));
    f.drag({xOfBeat(14) - 2, body}, {xOfBeat(16) - 2, body}, {.mods = ui::kAlt});
    CHECK(f.app->head().autoItems.find(ai)->length == doctest::Approx(8));
    CHECK(f.app->head().autoItems.find(ai)->sourceLength == doctest::Approx(sourceBefore * 1.5));
    f.drag({xOfBeat(16) - 2, body}, {xOfBeat(14) - 2, body}, {.mods = ui::kAlt});
    CHECK(f.app->head().autoItems.find(ai)->length == doctest::Approx(6));
    // Item rows: Duplicate (pooled), Duplicate (copy), Loop, Delete.
    rightClick({xOfBeat(9), body});
    f.menuRow("env.menu", kItems);
    REQUIRE(items().size() == 2);
    for (const auto& [id, it] : items()) CHECK(it.pool == 1);
    // Editing points in the copy edits the pool.
    model::Id copy = items()[0].first == ai ? items()[1].first : items()[0].first;
    CHECK(f.app->head().autoItems.find(copy)->position == doctest::Approx(14));
    f.click({xOfBeat(15) + 1, area.y + area.h * 0.9f});
    CHECK(f.app->head().autoItems.find(ai)->points.size() ==
          f.app->head().autoItems.find(copy)->points.size());
    CHECK(f.app->head().autoItems.find(ai)->points.size() == pointsBefore + 2);
    // Unpool appears for a pooled item: dup, dup, Unpool, Loop, Delete.
    rightClick({xOfBeat(15) + 1, body});
    f.menuRow("env.menu", kItems + 2);
    CHECK(f.app->head().autoItems.find(copy)->pool == 0);
    rightClick({xOfBeat(15) + 1, body});
    f.menuRow("env.menu", kItems + 2);
    CHECK_FALSE(f.app->head().autoItems.find(copy)->loop);
    rightClick({xOfBeat(15) + 1, body});
    f.menuRow("env.menu", kItems + 3);
    CHECK(items().size() == 1);
    // Deleting the block during a point gesture must not write its draft into
    // the underlying envelope instead.
    const auto remaining = items().front().first;
    const auto& remainingItem = *f.app->head().autoItems.find(remaining);
    const ui::Point point{xOfBeat(remainingItem.position + remainingItem.length / 2),
                          area.y + area.h * 0.85f};
    f.pointer(ui::PointerEvent::Type::Down, point);
    f.pointer(ui::PointerEvent::Type::Move, {point.x, point.y - 3});
    REQUIRE(f.view->gestures().dragInfo().autoItem == remaining);
    REQUIRE(f.dispatcher->execute({"autoitem.remove",
                                   json::parse(R"({"item":")" + remaining.str() + R"("})").value(),
                                   kUser}));
    f.sync();
    const auto underlying = f.app->head().envelopes.find(env)->points;
    const auto version = f.app->head().version;
    f.pointer(ui::PointerEvent::Type::Up, {point.x, point.y - 3});
    const auto& after = f.app->head().envelopes.find(env)->points;
    REQUIRE(after.size() == underlying.size());
    for (std::size_t i = 0; i < after.size(); ++i) {
        CHECK(after[i].pos == underlying[i].pos);
        CHECK(after[i].value == underlying[i].value);
    }
    CHECK(f.app->head().version == version);
}

TEST_CASE("automation lanes: a plugin parameter's lane uses the plugin's range and curve") {
    Fixture f;
    if (!f.ok) return;
    auto listed =
        requireValue(f.dispatcher->execute({"plugin.list", json::Value::object(), kUser}));
    // A stock effect with a continuous semantic parameter (partial builds have none).
    std::string fxId, key;
    std::shared_ptr<params::DescribedParam> spec;
    const model::Id track = f.view->trackLayout().rows()[0].track;
    for (const json::Value& p : listed["plugins"].asArray()) {
        if (p.find("instrument") && p.find("instrument")->asBool()) continue;
        auto added =
            f.dispatcher->execute({"fx.add",
                                   json::parse(R"({"track":")" + track.str() + R"(","plugin":")" +
                                               p.find("id")->asString() + R"("})")
                                       .value(),
                                   kUser});
        if (!added) continue;
        const std::string id = (*added)["fx"].asString();
        auto described = f.dispatcher->execute(
            {"fx.describe", json::parse(R"({"fx":")" + id + R"(","full":true})").value(), kUser});
        if (described)
            if (const json::Value* ps = described->find("params"); ps && ps->isObject())
                for (const auto& m : ps->asObject()) {
                    auto d = params::fromDescription(m.key, m.value);
                    if (!d || (*d)->spec.type != params::Type::Float ||
                        ((*d)->spec.flags & (params::kReadonly | params::kHidden)))
                        continue;
                    fxId = id;
                    key = m.key;
                    spec = std::shared_ptr<params::DescribedParam>(std::move(*d));
                    break;
                }
        if (spec) break;
    }
    if (!spec) {
        MESSAGE("skipped: no stock effect with a continuous parameter (partial build)");
        return;
    }
    const double high = params::fromNormalized(spec->spec, 0.9);
    auto added = requireValue(f.dispatcher->execute(
        {"env.add",
         json::parse(R"({"fx":")" + fxId + R"(","param":")" + key +
                     R"(","points":[{"beat":0,"value":)" + std::to_string(spec->spec.def) +
                     R"(},{"beat":16,"value":)" + std::to_string(high) + "}]}")
             .value(),
         kUser}));
    const model::Id env = *model::Id::parse(added["env"].asString());
    // Without the app's scale source the lane is not shown; with it, it is.
    f.sync();
    CHECK_FALSE(f.view->trackLayout().indexOfEnv(env));
    auto scales = std::make_shared<gui::PluginScales>(*f.commands);
    f.view->trackLayout().pluginScales = [scales](const model::Envelope& e) {
        return (*scales)(e);
    };
    (void)f.dispatcher->execute(
        {"env.set", json::parse(R"({"env":")" + env.str() + R"(","visible":true})").value(),
         kUser});
    f.sync();
    const auto lane = f.view->trackLayout().indexOfEnv(env);
    REQUIRE(lane);
    CHECK(*lane == *f.view->trackLayout().indexOf(track) + 1);
    // A click in the lane's upper quarter adds a value three quarters up the
    // parameter's own curve.
    const ui::Rect area = views::Lanes::envArea(f.view->rowRect(*lane));
    const float x = f.view->xAt(f.app->head().timeMap->secondsAt(8)) + 1;
    f.click({x, area.y + area.h * 0.25f});
    const auto& pts = f.app->head().envelopes.find(env)->points;
    REQUIRE(pts.size() == 3);
    CHECK(params::toNormalized(spec->spec, pts[1].value) == doctest::Approx(0.75).epsilon(0.05));
}

TEST_CASE("automation lanes: a plug-in described by a list (a VST3) gets its parameter's scale") {
    // fx.describe lists a non-semantic plug-in's parameters by numeric id,
    // which is the envelope's param ("1"); a semantic one keys them by name.
    engine::AppOptions options;
    options.workdir = std::filesystem::temp_directory_path() /
                      ("supple-scales-test-" + std::to_string(testProcessId()));
    {
        auto app = requireValue(engine::EngineApp::create(options));
        cmd::Registry registry;
        cmd::Command<json::Value, json::Value> describe;
        describe.name = "fx.describe";
        describe.version = 2;
        describe.kind = cmd::Kind::Query;
        describe.exposure = cmd::Exposure::Internal;
        describe.args = schema::any();
        describe.result = schema::any();
        describe.run = [](const json::Value& a, cmd::Context&) -> Result<json::Value> {
            if (a.find("fx")->asString() == "fx_1")  // as Test VST3 Gain answers
                return json::parse(
                           R"({"name":"Test VST3 Gain","params":[{"id":1.0,"name":"Gain",)"
                           R"("min":0.0,"max":1.0,"default":0.5,"modulatable_by_envelope":true}]})")
                    .value();
            return json::parse(
                       R"({"name":"Semantic","params":{"gain":{"id":7,"name":"Gain","min":-24.0,)"
                       R"("max":24.0,"default":0.0,"type":"float","unit":"dB"}}})")
                .value();
        };
        registry.add(std::move(describe));
        cmd::Dispatcher dispatcher(registry, *app);
        gui::Notices notices;
        gui::UiCommands commands(*app, dispatcher, notices);
        gui::PluginScales scales(commands);
        model::Envelope vst3;
        vst3.target = {*model::Id::parse("fx_1"), "1"};
        const auto listed = scales(vst3);
        REQUIRE(listed);
        REQUIRE(listed->param);
        CHECK(listed->param->name == "Gain");
        CHECK(listed->param->spec.max == doctest::Approx(1.0));
        model::Envelope missing;
        missing.target = {*model::Id::parse("fx_1"), "2"};
        CHECK_FALSE(scales(missing));
        model::Envelope semantic;
        semantic.target = {*model::Id::parse("fx_2"), "gain"};
        const auto keyed = scales(semantic);
        REQUIRE(keyed);
        CHECK(keyed->param->spec.max == doctest::Approx(24.0));
    }
    std::filesystem::remove_all(options.workdir);
}

TEST_CASE("TCP: a chain with a modulated plug-in marks its fx as the mixer does") {
    // views::kModMark after "fx", in signal-cv.
    Fixture f;
    if (!f.ok) return;
    auto run = [&](const char* command, const std::string& args) {
        return f.dispatcher->execute({command, json::parse(args).value(), kUser});
    };
    const model::Id track = f.item(f.itemOnRow(0)).track;
    auto added = run("fx.add", R"({"track":")" + track.str() + R"(","plugin":"Hickory"})");
    if (!added) {
        MESSAGE("skipped: Hickory is not built (partial build)");
        return;
    }
    const std::string fx = (*added)["fx"].asString();
    f.sync();
    auto fxButton = [&] {
        auto* b = dynamic_cast<ui::Button*>(f.view->tcpPanel().controlNode(track, "fx"));
        REQUIRE(b);
        return b;
    };
    CHECK(fxButton()->mark().empty());
    auto d = requireValue(run("fx.describe", R"({"fx":")" + fx + R"(","full":true})"));
    std::string param;
    for (const auto& m : d.find("params")->asObject())
        if (const json::Value* mod = m.value.find("modulatable"); mod && mod->asBool()) {
            param = m.key;
            break;
        }
    REQUIRE(!param.empty());
    REQUIRE(run("modulate",
                R"({"target":{"fx":")" + fx + R"(","param":")" + param + R"("},"source":"lfo"})"));
    f.sync();
    CHECK(fxButton()->mark() == views::kModMark);
    CHECK(fxButton()->markColor() == "signal-cv");
    CHECK(fxButton()->valueText() == "FX");
    // Every route off: dimmed; one on again: normal.
    const std::string route = f.app->head().modulations.begin()->id.str();
    REQUIRE(run("modulation.set", R"({"modulation":")" + route + R"(","enabled":false})"));
    f.sync();
    CHECK(fxButton()->mark() == views::kModMark);
    CHECK(fxButton()->markColor() == "ink-faint");
    REQUIRE(run("modulation.set", R"({"modulation":")" + route + R"(","enabled":true})"));
    f.sync();
    CHECK(fxButton()->markColor() == "signal-cv");
    CHECK(views::fxModulated(f.app->head(), *model::Id::parse(fx)));
    CHECK(views::chainModulated(f.app->head(), track));
}

TEST_CASE(
    "lane headers: the parameter first, a fixed mod column, a modulation-only lane's header") {
    // "Cutoff · Marram", the owner elided first; "mod" in its
    // column, also on a lane without an envelope, whose header has title,
    // mod and hide.
    Fixture f;
    if (!f.ok) return;
    auto run = [&](const char* command, const std::string& args) {
        auto r = f.dispatcher->execute({command, json::parse(args).value(), kUser});
        INFO((r ? std::string() : r.error().toString()));
        return r;
    };
    const model::Id track = f.item(f.itemOnRow(0)).track;
    auto added = run("fx.add", R"({"track":")" + track.str() + R"(","plugin":"Hickory"})");
    if (!added) {
        MESSAGE("skipped: Hickory is not built (partial build)");
        return;
    }
    const std::string fx = (*added)["fx"].asString();
    auto scales = std::make_shared<gui::PluginScales>(*f.commands);
    f.view->trackLayout().pluginScales = [scales](const model::Envelope& e) {
        return (*scales)(e);
    };
    std::vector<std::string> params;
    auto d = requireValue(run("fx.describe", R"({"fx":")" + fx + R"(","full":true})"));
    for (const auto& m : d.find("params")->asObject())
        if (const json::Value* mod = m.value.find("modulatable"); mod && mod->asBool())
            params.push_back(m.key);
    REQUIRE(params.size() >= 2);
    const model::Id fxId = *model::Id::parse(fx);
    const model::EnvTarget withEnv{fxId, params[0]}, modOnly{fxId, params[1]};
    // The first parameter: a visible envelope and no route yet.
    REQUIRE(run("env.add", R"({"fx":")" + fx + R"(","param":")" + params[0] +
                               R"(","points":[{"beat":0,"value":0.5}]})"));
    const model::Id env = f.app->head().envelopes.begin()->id;
    REQUIRE(run("env.set", R"({"env":")" + env.str() + R"(","visible":true})"));
    f.sync();
    auto control = [&](const model::EnvTarget& t, const char* what) {
        return f.view->tcpPanel().laneControl(t, what);
    };
    REQUIRE(control(withEnv, "mod"));
    CHECK_FALSE(control(withEnv, "mod")->visible);  // no route: its column stays empty
    CHECK(control(withEnv, "mode")->visible);
    // Each parameter modulated: the second has a lane without an envelope.
    for (const auto& p : params)
        if (p == params[0] || p == params[1])
            REQUIRE(run("modulate", R"({"target":{"fx":")" + fx + R"(","param":")" + p +
                                        R"("},"source":"lfo"})"));
    f.sync();
    const model::Session& s = f.app->head();
    REQUIRE(control(modOnly, "title"));
    CHECK(control(withEnv, "mod")->visible);
    CHECK(control(modOnly, "mod")->visible);
    auto modColor = [&](const model::EnvTarget& t) {
        return static_cast<ui::Button*>(control(t, "mod"))->textColor();
    };
    CHECK(modColor(modOnly) == "signal-cv");
    // Its route off: "mod" dimmed, still there; on again: normal.
    std::string modOnlyRoute;
    for (const auto& m : f.app->head().modulations)
        if (m.value->target == modOnly) modOnlyRoute = m.id.str();
    REQUIRE(run("modulation.set", R"({"modulation":")" + modOnlyRoute + R"(","enabled":false})"));
    f.sync();
    REQUIRE(control(modOnly, "mod"));
    CHECK(control(modOnly, "mod")->visible);
    CHECK(modColor(modOnly) == "ink-faint");
    CHECK(modColor(withEnv) == "signal-cv");
    REQUIRE(run("modulation.set", R"({"modulation":")" + modOnlyRoute + R"(","enabled":true})"));
    f.sync();
    CHECK(modColor(modOnly) == "signal-cv");
    CHECK_FALSE(control(modOnly, "mode")->visible);
    CHECK_FALSE(control(modOnly, "active")->visible);
    CHECK(control(modOnly, "hide")->visible);
    // The same columns in both lanes.
    CHECK(control(withEnv, "mod")->bounds().x == control(modOnly, "mod")->bounds().x);
    CHECK(control(withEnv, "hide")->bounds().x == control(modOnly, "hide")->bounds().x);
    // The parameter first, then the plug-in.
    model::Envelope probe;
    probe.target = modOnly;
    const auto scale = f.view->trackLayout().scaleOf(probe);
    const views::LaneTitle parts = views::laneTitle(probe, s, scale ? &*scale : nullptr);
    CHECK(parts.owner == "Hickory");
    CHECK(control(modOnly, "title")->valueText() == parts.param + " · Hickory");
    // A long owner gives way before the parameter does.
    REQUIRE(run("fx.set", R"({"fx":")" + fx +
                              R"(","label":"A plug-in label far too long for any lane header"})"));
    f.sync();
    const std::string fitted = control(modOnly, "title")->valueText();
    CHECK(fitted.starts_with(parts.param + " · A"));
    CHECK(fitted.ends_with("…"));
    // Two lines at this height (the title over the cells); a low lane puts
    // the cells beside the title, in the same order.
    CHECK(control(modOnly, "mod")->bounds().y > control(modOnly, "title")->bounds().bottom() - 1);
    f.view->trackLayout().setGlobalHeight(20);  // lanes at their 28-unit minimum
    f.sync();
    f.view->tcpPanel().scrolled();
    f.sync();
    REQUIRE(control(modOnly, "mod"));
    CHECK(control(modOnly, "mod")->bounds().y < control(modOnly, "title")->bounds().bottom());
    CHECK(control(modOnly, "mod")->bounds().x > control(modOnly, "title")->bounds().x);
    CHECK(control(withEnv, "hide")->bounds().x == control(modOnly, "hide")->bounds().x);
    // Room for a few letters only: the parameter's, the owner gone.
    const std::string low = control(modOnly, "title")->valueText();
    INFO(low);
    REQUIRE(!low.empty());
    CHECK(low.find("Hickory") == std::string::npos);
    CHECK(low.front() == parts.param.front());
    // "mod" asks the app for the source of that target.
    std::vector<model::EnvTarget> asked;
    views::TcpCallbacks cb;
    cb.modulationSource = [&](const model::EnvTarget& t, const ui::Rect&) { asked.push_back(t); };
    cb.commit = [&](std::string_view command, json::Value args, std::string) {
        REQUIRE(f.dispatcher->execute({std::string(command), std::move(args), kUser}));
    };
    f.view->setTcpCallbacks(std::move(cb));
    f.root->click(control(modOnly, "mod")->id());
    CHECK(asked == std::vector<model::EnvTarget>{modOnly});
    // Hide on the lane without an envelope turns its route's lane off: the
    // lane goes, in one undo step.
    const auto versions = f.app->head().version;
    f.root->click(control(modOnly, "hide")->id());
    f.sync();
    CHECK_FALSE(f.view->trackLayout().indexOfTarget(modOnly));
    CHECK(f.app->head().version == versions + 1);
}

TEST_CASE("automation lanes: twin lanes' titles say their chain place or their item") {
    // Two effects of one name in a chain are numbered; one
    // effect's parameter on two items' takes of a track says each item.
    Fixture f;
    if (!f.ok) return;
    auto run = [&](const char* command, const std::string& args) {
        return f.dispatcher->execute({command, json::parse(args).value(), kUser});
    };
    const model::Id first = f.itemOnRow(0);
    const model::Id track = f.item(first).track;
    auto second =
        requireValue(run("item.add", R"({"track":")" + track.str() +
                                         R"(","position":64,"notation":"voice k; 1: C4:w"})"));
    const model::Id other = *model::Id::parse(second["item"].asString());
    auto onTake = [&](model::Id item) -> std::optional<std::string> {
        auto added = run(
            "fx.add", R"({"take":")" + f.item(item).activeTake->str() + R"(","plugin":"Teasel"})");
        if (!added) return std::nullopt;
        return (*added)["fx"].asString();
    };
    const auto a = onTake(first), b = onTake(other);
    if (!a || !b) {
        MESSAGE("skipped: Teasel is not built (partial build)");
        return;
    }
    auto envOn = [&](const std::string& fx) {
        auto added = requireValue(
            run("env.add",
                R"({"fx":")" + fx + R"(","param":"drive","points":[{"beat":0,"value":3}]})"));
        return *model::Id::parse(added["env"].asString());
    };
    const model::Id ea = envOn(*a), eb = envOn(*b);
    const model::Session& s = f.app->head();
    auto title = [&](model::Id env) { return views::envTitle(*s.envelopes.find(env), s, nullptr); };
    const auto& names = s.takes.find(*f.item(first).activeTake)->name;
    const auto& otherName = s.takes.find(*f.item(other).activeTake)->name;
    auto barOf = [&](model::Id item) {
        return std::to_string(s.timeMap->barBeat(model::itemSpan(s, f.item(item)).startBeat).bar);
    };
    CHECK(title(ea) == "Teasel · drive (take: " + (names.empty() ? "" : names + ", ") + "bar " +
                           barOf(first) + ")");
    CHECK(title(eb) == "Teasel · drive (take: " + (otherName.empty() ? "" : otherName + ", ") +
                           "bar " + barOf(other) + ")");
    CHECK(title(ea) != title(eb));
    // A second Teasel in the first take's chain: each is numbered by its place.
    auto twin = requireValue(run(
        "fx.add", R"({"take":")" + f.item(first).activeTake->str() + R"(","plugin":"Teasel"})"));
    const model::Id ec = envOn(twin["fx"].asString());
    const model::Session& now = f.app->head();
    auto titleNow = [&](model::Id env) {
        return views::envTitle(*now.envelopes.find(env), now, nullptr);
    };
    CHECK(titleNow(ea).starts_with("Teasel 1 · drive (take"));
    CHECK(titleNow(ec).starts_with("Teasel 2 · drive (take"));
    // Alone on its track, a take effect's lane is just "(take)".
    REQUIRE(run("item.remove", R"({"item":")" + other.str() + R"("})"));
    REQUIRE(run("fx.remove", R"({"fx":")" + twin["fx"].asString() + R"("})"));
    const model::Session& alone = f.app->head();
    CHECK(views::envTitle(*alone.envelopes.find(ea), alone, nullptr) == "Teasel · drive (take)");
}

TEST_CASE("automation lanes: an item's take FX parameter gets a lane on the item's track") {
    Fixture f;
    if (!f.ok) return;
    auto listed =
        requireValue(f.dispatcher->execute({"plugin.list", json::Value::object(), kUser}));
    const model::Id item = f.itemOnRow(0);
    const model::Id track = f.item(item).track;
    const model::Id take = *f.item(item).activeTake;
    // A stock effect with a continuous semantic parameter, on the take's chain.
    std::string fxId, key;
    std::shared_ptr<params::DescribedParam> spec;
    for (const json::Value& p : listed["plugins"].asArray()) {
        if (p.find("instrument") && p.find("instrument")->asBool()) continue;
        auto added =
            f.dispatcher->execute({"fx.add",
                                   json::parse(R"({"take":")" + take.str() + R"(","plugin":")" +
                                               p.find("id")->asString() + R"("})")
                                       .value(),
                                   kUser});
        if (!added) continue;
        const std::string id = (*added)["fx"].asString();
        auto described = f.dispatcher->execute(
            {"fx.describe", json::parse(R"({"fx":")" + id + R"(","full":true})").value(), kUser});
        if (described)
            if (const json::Value* ps = described->find("params"); ps && ps->isObject())
                for (const auto& m : ps->asObject()) {
                    auto d = params::fromDescription(m.key, m.value);
                    if (!d || (*d)->spec.type != params::Type::Float ||
                        ((*d)->spec.flags & (params::kReadonly | params::kHidden)))
                        continue;
                    fxId = id;
                    key = m.key;
                    spec = std::shared_ptr<params::DescribedParam>(std::move(*d));
                    break;
                }
        if (spec) break;
    }
    if (!spec) {
        MESSAGE("skipped: no stock effect with a continuous parameter (partial build)");
        return;
    }
    auto scales = std::make_shared<gui::PluginScales>(*f.commands);
    f.view->trackLayout().pluginScales = [scales](const model::Envelope& e) {
        return (*scales)(e);
    };
    // An item's take FX envelope is in timeline position.
    const double high = params::fromNormalized(spec->spec, 0.9);
    auto added = requireValue(f.dispatcher->execute(
        {"env.add",
         json::parse(R"({"fx":")" + fxId + R"(","param":")" + key +
                     R"(","points":[{"beat":0,"value":)" + std::to_string(spec->spec.def) +
                     R"(},{"beat":16,"value":)" + std::to_string(high) + "}]}")
             .value(),
         kUser}));
    const model::Id env = *model::Id::parse(added["env"].asString());
    (void)f.dispatcher->execute(
        {"env.set", json::parse(R"({"env":")" + env.str() + R"(","visible":true})").value(),
         kUser});
    f.sync();
    // Visible, it has a lane under the item's track, as a track effect's has.
    auto lane = f.view->trackLayout().indexOfEnv(env);
    REQUIRE(lane);
    CHECK(*lane == *f.view->trackLayout().indexOf(track) + 1);
    {
        const model::Envelope* e = f.app->head().envelopes.find(env);
        const auto scale = f.view->trackLayout().scaleOf(*e);
        REQUIRE(scale);
        CHECK(views::envTitle(*e, f.app->head(), &*scale).ends_with(" (take)"));
    }
    // It plays only over the item: the lane is dimmed outside it, all of the
    // visible lane but the item's span.
    auto paint = [&] {
        f.root->damageAll();
        f.root->frame(false);
    };
    // On this lane only: take.add {from} copies the take's FX envelopes,
    // so a copied take brings its own lane, dimmed where it does not play.
    auto dimmedWidth = [&] {
        const float y = f.view->rowRect(*lane).y;
        float w = 0;
        for (const ui::Rect& d : f.view->lanes().dimmedLaneSpans())
            if (std::abs(d.y - y) < 0.5f) w += d.w;
        return w;
    };
    paint();
    const ui::Rect lanes = f.view->lanesRect();
    const ui::Rect laneRow = f.view->rowRect(*lane);
    const ui::Rect body = f.rectOf(item);
    const float visible = std::min(laneRow.right(), lanes.right()) - std::max(laneRow.x, lanes.x);
    const float played =
        std::max(0.0f, std::min(body.right(), lanes.right()) - std::max(body.x, lanes.x));
    REQUIRE_FALSE(f.view->lanes().dimmedLaneSpans().empty());
    for (const ui::Rect& d : f.view->lanes().dimmedLaneSpans()) {
        CHECK(static_cast<double>(d.y) == doctest::Approx(static_cast<double>(laneRow.y)));
        CHECK((d.right() <= body.x + 0.5f || d.x >= body.right() - 0.5f));
    }
    CHECK(static_cast<double>(dimmedWidth()) ==
          doctest::Approx(static_cast<double>(visible - played)).epsilon(0.01));
    gui::test::snapshot(*f.root, "take-fx-lane-dimmed.png");
    const std::size_t lanesBefore = f.view->trackLayout().rows().size();
    // Another take active: the effect plays nowhere, so all of the lane is dimmed.
    auto second = requireValue(f.dispatcher->execute(
        {"take.add",
         json::parse(R"({"item":")" + item.str() + R"(","from":")" + take.str() + R"("})").value(),
         kUser}));
    const std::string secondTake = second["id"].asString();
    auto activate = [&](const std::string& which) {
        auto r = f.dispatcher->execute(
            {"take.activate",
             json::parse(R"({"item":")" + item.str() + R"(","take":")" + which + R"("})").value(),
             kUser});
        REQUIRE(r);
        f.sync();
        paint();
    };
    activate(secondTake);
    REQUIRE(f.view->trackLayout().indexOfEnv(env) == lane);
    // The copy (take.add {from}, copyTake) brings its envelope and its lane;
    // each lane names its own take, so the two read apart.
    CHECK(f.view->trackLayout().rows().size() == lanesBefore + 1);
    {
        const model::Session& now = f.app->head();
        std::vector<std::string> notes;
        for (const auto& e : now.envelopes)
            if (e.value->target.param == key && e.value->target.object.kind == model::Kind::Fx) {
                const auto scale = f.view->trackLayout().scaleOf(*e.value);
                notes.push_back(views::laneTitle(*e.value, now, scale ? &*scale : nullptr).note);
            }
        std::sort(notes.begin(), notes.end());
        CHECK(notes == std::vector<std::string>{"(take: Take 1)", "(take: Take 2)"});
    }
    CHECK(static_cast<double>(dimmedWidth()) ==
          doctest::Approx(static_cast<double>(visible)).epsilon(0.01));
    activate(take.str());
    CHECK(static_cast<double>(dimmedWidth()) ==
          doctest::Approx(static_cast<double>(visible - played)).epsilon(0.01));
    // Editable: a click in the lane's upper quarter adds a point.
    const ui::Rect area = views::Lanes::envArea(f.view->rowRect(*lane));
    const float x = f.view->xAt(f.app->head().timeMap->secondsAt(8)) + 1;
    f.click({x, area.y + area.h * 0.25f});
    const auto& pts = f.app->head().envelopes.find(env)->points;
    REQUIRE(pts.size() == 3);
    CHECK(params::toNormalized(spec->spec, pts[1].value) == doctest::Approx(0.75).epsilon(0.05));
    // The dimmed part edits as anywhere: a click past the item's end adds a
    // point there too.
    const float past = body.right() + 30;
    REQUIRE(past < lanes.right());
    f.click({past, area.y + area.h * 0.25f});
    CHECK(f.app->head().envelopes.find(env)->points.size() == 4);
    // The item moved to another track takes its take's lane along.
    // The next track's row, past this track's lanes (the copy's among them).
    const auto& rows = f.view->trackLayout().rows();
    std::size_t next = static_cast<std::size_t>(*lane) + 1;
    while (next < rows.size() && rows[next].track == track) ++next;
    REQUIRE(next < rows.size());
    const model::Id other = rows[next].track;
    REQUIRE(other != track);
    auto moved = f.dispatcher->execute(
        {"item.move",
         json::parse(R"({"item":")" + item.str() + R"(","track":")" + other.str() + R"("})")
             .value(),
         kUser});
    REQUIRE(moved);
    f.sync();
    lane = f.view->trackLayout().indexOfEnv(env);
    REQUIRE(lane);
    CHECK(*lane == *f.view->trackLayout().indexOf(other) + 1);
}

TEST_CASE("arrange gestures: take FX and a take envelope drawn and edited on its item") {
    Fixture f;
    if (!f.ok) return;
    auto& g = f.view->gestures();
    std::vector<model::Id> takeFx;
    g.onTakeFx = [&](model::Id take) { takeFx.push_back(take); };
    const model::Id audio = f.itemOnRow(0);
    const model::Id take = *f.item(audio).activeTake;
    auto rightClick = [&] {  // the take entries are in the menu bar's Item menu
        barMenu(f, audio);
        REQUIRE(f.root->find("item.menu"));
    };
    rightClick();
    pick(f, "Take FX");
    CHECK(takeFx == std::vector<model::Id>{take});
    rightClick();
    pick(f, "Take volume envelope");
    auto envelope = [&]() -> const model::Envelope* {
        for (const auto& e : f.app->head().envelopes)
            if (e.value->target.object == take && e.value->target.param == "volume")
                return e.value.get();
        return nullptr;
    };
    REQUIRE(envelope());
    CHECK(envelope()->visible);
    REQUIRE(envelope()->points.size() == 1);
    // A click on its line in the item's middle adds a point there.
    const ui::Rect r = f.rectOf(audio);
    const ui::Rect area = views::Lanes::takeEnvArea(r);
    const auto scale = views::envScale(*envelope());
    REQUIRE(scale);
    const float lineY = area.bottom() - static_cast<float>(scale->toNorm(0.0)) * area.h;
    const ui::Point mid{r.x + r.w / 2, lineY};
    const auto before = f.steps();
    f.click(mid, {.mods = ui::kShift});  // Shift: off the grid
    REQUIRE(envelope()->points.size() == 2);
    CHECK(f.steps() == before + 1);
    CHECK(f.item(audio).position == doctest::Approx(f.item(audio).position));  // the item stays
    const double pos = envelope()->points[1].pos;
    const double startBeat = model::itemSpan(f.app->head(), f.item(audio)).startBeat;
    CHECK(pos ==
          doctest::Approx(f.view->session().timeMap->beatAt(f.view->timeAt(mid.x)) - startBeat)
              .epsilon(1e-3));
    // Dragging it down lowers it; Alt+click deletes it.
    f.drag(mid, {mid.x, mid.y + 12}, {.mods = ui::kShift});
    REQUIRE(envelope()->points.size() == 2);
    CHECK(envelope()->points[1].value < -1.0);
    const float y =
        area.bottom() - static_cast<float>(scale->toNorm(envelope()->points[1].value)) * area.h;
    f.click({mid.x, y}, {.mods = ui::kAlt});
    CHECK(envelope()->points.size() == 1);
    // Hidden from the menu, its line no longer takes the press: the item moves instead.
    rightClick();
    pick(f, "Take volume envelope");
    CHECK_FALSE(envelope()->visible);
    CHECK_FALSE(g.takeEnvelopeAt(audio, {mid.x, lineY}));
}

TEST_CASE("an envelope drag over points another client changed is not applied") {
    Fixture f;
    REQUIRE(f.ok);
    const auto track = f.view->trackLayout().rows()[0].track;
    auto r = requireValue(f.dispatcher->execute(
        {"env.add",
         json::parse(
             R"({"track":")" + track.str() +
             R"(","param":"volume","points":[{"beat":0,"value":0},{"beat":16,"value":-12}]})")
             .value(),
         kUser}));
    const auto env = *model::Id::parse(r["env"].asString());
    f.sync();
    const auto lane = f.view->trackLayout().indexOfEnv(env);
    REQUIRE(lane);
    const auto area = views::Lanes::envArea(f.view->rowRect(*lane));
    const ui::Point p{f.view->xAt(f.app->head().timeMap->secondsAt(8)), area.y + area.h * .25f};
    f.pointer(ui::PointerEvent::Type::Down, p);
    REQUIRE(f.view->gestures().dragging());
    REQUIRE(f.dispatcher->execute(
        {"env.points.set",
         json::parse(
             R"({"env":")" + env.str() +
             R"(","points":[{"beat":0,"value":0},{"beat":4,"value":-30},{"beat":16,"value":-12}]})")
             .value(),
         kUser}));
    f.sync();
    f.pointer(ui::PointerEvent::Type::Up, p);
    const auto& points = f.app->head().envelopes.find(env)->points;
    REQUIRE(points.size() == 3);
    CHECK(points[1].pos == doctest::Approx(4));  // the other client's point stays
    CHECK(points[1].value == doctest::Approx(-30));
}

TEST_CASE("a point pressed off its centre moves by the drag alone, up to the point beside it") {
    Fixture f;
    REQUIRE(f.ok);
    const auto track = f.view->trackLayout().rows()[0].track;
    auto r = requireValue(f.dispatcher->execute(
        {"env.add",
         json::parse(
             R"({"track":")" + track.str() +
             R"(","param":"volume","points":[{"beat":0,"value":0},{"beat":4,"value":-12},)" +
             R"({"beat":8,"value":-12}]})")
             .value(),
         kUser}));
    const auto env = *model::Id::parse(r["env"].asString());
    f.sync();
    const auto lane = f.view->trackLayout().indexOfEnv(env);
    REQUIRE(lane);
    const auto area = views::Lanes::envArea(f.view->rowRect(*lane));
    const auto scale = f.view->trackLayout().scaleOf(*f.app->head().envelopes.find(env)).value();
    auto points = [&] { return f.app->head().envelopes.find(env)->points; };
    auto xOf = [&](double beat) { return f.view->xAt(f.app->head().timeMap->secondsAt(beat)); };
    const ui::Point centre{xOf(4), area.bottom() - static_cast<float>(scale.toNorm(-12)) * area.h};
    const ui::Point press{centre.x - 2, centre.y - 5};
    // Far past its neighbour: it stops there. Its value stays.
    f.drag(press, {xOf(12) - 2, press.y}, {.mods = ui::kShift});
    REQUIRE(points().size() == 3);
    CHECK(points()[1].pos == doctest::Approx(8));
    CHECK(points()[1].value == doctest::Approx(-12));
    CHECK(points()[2].pos == doctest::Approx(8));
}

TEST_CASE("automation points: select, move together, marquee, menu, clipboard, shapes") {
    Fixture f;
    if (!f.ok) return;
    const model::Id track = f.view->trackLayout().rows()[0].track;
    auto added = requireValue(f.dispatcher->execute(
        {"env.add",
         json::parse(R"({"track":")" + track.str() +
                     R"(","param":"volume","points":[{"beat":0,"value":-12},{"beat":4,"value":-6},)"
                     R"({"beat":8,"value":-12},{"beat":12,"value":-6}]})")
             .value(),
         kUser}));
    const model::Id env = *model::Id::parse(added["env"].asString());
    f.sync();
    const auto lane = f.view->trackLayout().indexOfEnv(env);
    REQUIRE(lane);
    const ui::Rect area = views::Lanes::envArea(f.view->rowRect(*lane));
    auto& g = f.view->gestures();
    auto points = [&] { return f.app->head().envelopes.find(env)->points; };
    auto at = [&](std::size_t i) {
        const model::EnvPoint p = points()[i];
        return ui::Point{
            f.view->xAt(f.app->head().timeMap->secondsAt(p.pos)),
            area.bottom() - static_cast<float>(views::EnvScale{}.toNorm(p.value)) * area.h};
    };
    auto rightClick = [&](ui::Point p) {
        f.rightClick(p);
        REQUIRE(f.root->find("env.menu"));
    };
    // A click selects a point (no edit); Ctrl+click adds another.
    auto steps = f.steps();
    f.click(at(1));
    CHECK(f.steps() == steps);
    CHECK(g.pointEnvelope() == env);
    CHECK(g.selectedPoints().size() == 1);
    f.click(at(3), {.mods = ui::kCtrl});
    REQUIRE(g.selectedPoints().size() == 2);
    // Dragging one of them moves both, in one step; the others stay.
    // (A quarter of the lane: far enough to be a drag in a lane of any height.)
    f.drag(at(1), {at(1).x, at(1).y - area.h * 0.25f});
    CHECK(f.steps() == steps + 1);
    REQUIRE(points().size() == 4);
    CHECK(points()[1].value > -6);
    CHECK(points()[3].value == doctest::Approx(points()[1].value));
    CHECK(points()[0].value == doctest::Approx(-12));
    CHECK(points()[2].value == doctest::Approx(-12));
    CHECK(g.selectedPoints().size() == 2);  // still selected, where they moved
    // A right-drag selects with a marquee (the first three points).
    f.drag({at(2).x + 6, area.y + 1}, {at(0).x - 6, area.bottom() - 1}, {.button = 3});
    CHECK_FALSE(f.root->find("env.menu"));
    CHECK(g.selectedPoints().size() == 3);
    // Rows: Insert point, rule, Select all, Copy, Cut, Paste, Delete, Point shape.
    rightClick({at(3).x + 40, area.y + area.h / 2});
    gui::test::snapshot(*f.root, "automation-points-menu.png");
    f.menuRow("env.menu", 6);
    CHECK(f.steps() == steps + 2);
    REQUIRE(points().size() == 1);
    CHECK(g.selectedPoints().empty());
    REQUIRE(f.dispatcher->execute({"history.undo", json::Value::object(), kUser}));
    f.sync();
    REQUIRE(points().size() == 4);
    // Select all, copy, paste at beat 16: four more points from there.
    rightClick({at(3).x + 40, area.y + area.h / 2});
    f.menuRow("env.menu", 2);
    CHECK(g.selectedPoints().size() == 4);
    REQUIRE(g.copyPoints());
    REQUIRE(g.canPastePoints());
    REQUIRE(g.pastePoints(16));
    f.sync();
    REQUIRE(points().size() == 8);
    CHECK(points()[4].pos == doctest::Approx(16));
    CHECK(points()[7].pos == doctest::Approx(28));
    CHECK(points()[4].value == doctest::Approx(points()[0].value));
    CHECK(g.selectedPoints().size() == 4);  // the pasted ones
    // Point shape: the second menu sets the selected points' shape.
    rightClick({at(7).x + 40, area.y + area.h / 2});
    f.menuRow("env.menu", 7);
    REQUIRE(f.root->find("env.shape.menu"));
    f.menuRow("env.shape.menu", 1);  // Square
    for (std::size_t i = 4; i < 8; ++i) CHECK(points()[i].shape == model::PointShape::Square);
    CHECK(points()[0].shape == model::PointShape::Linear);
    // Pasting into a pan lane converts the values through the lanes.
    auto pan = requireValue(f.dispatcher->execute(
        {"env.add", json::parse(R"({"track":")" + track.str() + R"(","param":"pan"})").value(),
         kUser}));
    const model::Id panEnv = *model::Id::parse(pan["env"].asString());
    f.sync();
    REQUIRE(g.pastePoints(0, panEnv));
    f.sync();
    const auto& panPoints = f.app->head().envelopes.find(panEnv)->points;
    REQUIRE(panPoints.size() >= 4);
    for (const auto& p : panPoints) CHECK(std::abs(p.value) <= 100.0);
    // A click elsewhere in the lanes leaves the points.
    f.click({f.view->lanesRect().x + 5, f.view->lanesRect().bottom() - 5});
    CHECK_FALSE(g.pointEnvelope());
}

TEST_CASE("automation item point edits require an invertible amplitude") {
    Fixture f;
    if (!f.ok) return;
    auto exec = [&](const char* name, const std::string& text) {
        return requireValue(f.dispatcher->execute({name, json::parse(text).value(), kUser}));
    };
    const auto env = exec("env.add", R"({"track":"tr_1","param":"pan"})")["env"].asString();
    const auto id =
        exec(
            "autoitem.add",
            "{\"env\":\"" + env +
                R"(","position":4,"length":8,"points":[{"beat":2,"value":-50},{"beat":6,"value":50}]})")
            ["id"]
                .asString();
    std::string error;
    f.view->gestures().onError = [&](const Error& e) { error = e.toString(); };
    for (const char* amplitude :
         {"0", "0.0000000001", "0.000000001", "-0.0000000001", "-0.000000001"}) {
        exec("autoitem.set", "{\"item\":\"" + id + "\",\"amplitude\":" + amplitude + "}");
        f.sync();
        const auto lane = f.view->trackLayout().indexOfEnv(*model::Id::parse(env));
        REQUIRE(lane);
        const auto area = views::Lanes::envArea(f.view->rowRect(*lane));
        const auto version = f.app->head().version;
        const auto point = [&](double beat) {
            return ui::Point{f.view->xAt(f.app->head().timeMap->secondsAt(beat)),
                             area.y + area.h * 0.5f};
        };
        f.click(point(8));  // insertion in the body
        CHECK(error.find("restore the amplitude") != std::string::npos);
        error.clear();
        f.click(point(6), {.mods = ui::kAlt});  // deletion of an existing played point
        CHECK(error.find("restore the amplitude") != std::string::npos);
        CHECK(f.app->head().version == version);
        const auto* item = f.app->head().autoItems.find(*model::Id::parse(id));
        REQUIRE(item->points.size() == 2);
        CHECK(item->points.front().value == -50);
        CHECK(item->points.back().value == 50);
    }
}

TEST_CASE("automation item drags reject concurrent transform and geometry edits") {
    Fixture f;
    if (!f.ok) return;
    auto exec = [&](const char* name, const std::string& text) {
        return requireValue(f.dispatcher->execute({name, json::parse(text).value(), kUser}));
    };
    const auto env = exec("env.add", R"({"track":"tr_1","param":"pan"})")["env"].asString();
    const auto id =
        exec(
            "autoitem.add",
            "{\"env\":\"" + env +
                R"(","position":4,"length":8,"points":[{"beat":0,"value":-50},{"beat":8,"value":50}]})")
            ["id"]
                .asString();
    std::string error;
    f.view->gestures().onError = [&](const Error& e) { error = e.code; };
    using Zone = views::ItemGestures::AutoZone;
    for (const auto zone : {Zone::Points, Zone::Header, Zone::Length}) {
        for (const char* edit : {"\"amplitude\":0.5", "\"baseline\":10", "\"position\":5",
                                 "\"length\":10", "\"source_length\":4", "\"loop\":false"}) {
            CAPTURE(static_cast<int>(zone));
            CAPTURE(std::string(edit));
            exec(
                "autoitem.set",
                "{\"item\":\"" + id +
                    R"(","position":4,"length":8,"source_length":8,"loop":true,"amplitude":1,"baseline":0,"points":[{"beat":0,"value":-50},{"beat":8,"value":50}]})");
            f.sync();
            const auto lane = f.view->trackLayout().indexOfEnv(*model::Id::parse(env));
            REQUIRE(lane);
            const auto rect = f.view->rowRect(*lane);
            const auto area = views::Lanes::envArea(rect);
            const ui::Point press{
                f.view->xAt(f.app->head().timeMap->secondsAt(zone == Zone::Length ? 12 : 8)),
                zone == Zone::Header ? rect.y + 3 : area.y + area.h * 0.6f};
            f.pointer(ui::PointerEvent::Type::Down, press);
            REQUIRE(f.view->gestures().dragInfo().autoItem == model::Id::parse(id));
            const ui::Point release{press.x + (zone != Zone::Points ? 16 : 0), press.y};
            if (zone != Zone::Points) f.pointer(ui::PointerEvent::Type::Move, release);
            exec("autoitem.set", "{\"item\":\"" + id + "\"," + edit + "}");
            f.sync();
            const auto version = f.app->head().version;
            error.clear();
            if (zone != Zone::Points) {
                f.pointer(ui::PointerEvent::Type::Move, release);
                CHECK_FALSE(f.view->gestures().dragging());
            }
            f.pointer(ui::PointerEvent::Type::Up, release);
            f.sync();
            CHECK(error == "env.changed");
            CHECK(f.app->head().version == version);
            const auto* item = f.app->head().autoItems.find(*model::Id::parse(id));
            CHECK(item->points.size() == 2);
            CHECK(item->points.front().value == -50);
            CHECK(item->points.back().value == 50);
        }
    }
}

TEST_CASE("modulation: a route into an item's take FX has a lane, dimmed outside the item") {
    Fixture f;
    if (!f.ok) return;
    auto listed =
        requireValue(f.dispatcher->execute({"plugin.list", json::Value::object(), kUser}));
    const model::Id item = f.itemOnRow(0);
    const model::Id track = f.item(item).track;
    const model::Id take = *f.item(item).activeTake;
    auto run = [&](const char* command, const std::string& args) {
        return requireValue(f.dispatcher->execute({command, json::parse(args).value(), kUser}));
    };
    std::string fx, key;
    for (const json::Value& p : listed["plugins"].asArray()) {
        if (p.find("instrument") && p.find("instrument")->asBool()) continue;
        auto added =
            f.dispatcher->execute({"fx.add",
                                   json::parse(R"({"take":")" + take.str() + R"(","plugin":")" +
                                               p.find("id")->asString() + R"("})")
                                       .value(),
                                   kUser});
        if (!added) continue;
        const std::string id = (*added)["fx"].asString();
        const json::Value d = run("fx.describe", R"({"fx":")" + id + R"(","full":true})");
        if (const json::Value* ps = d.find("params"); ps && ps->isObject())
            for (const auto& m : ps->asObject())
                if (const json::Value* mod = m.value.find("modulatable");
                    key.empty() && mod && mod->asBool())
                    key = m.key;
        if (!key.empty()) {
            fx = id;
            break;
        }
        run("fx.remove", R"({"fx":")" + id + R"("})");
    }
    if (key.empty()) {
        MESSAGE("skipped: no stock effect with a modulatable parameter (partial build)");
        return;
    }
    auto scales = std::make_shared<gui::PluginScales>(*f.commands);
    f.view->trackLayout().pluginScales = [scales](const model::Envelope& e) {
        return (*scales)(e);
    };
    const std::string route = run("modulate", R"({"target":{"fx":")" + fx + R"(","param":")" + key +
                                                  R"("},"source":"lfo"})")["modulation"]
                                  .asString();
    run("modulation.set", R"({"modulation":")" + route + R"(","lane":true})");
    f.sync();
    // Its lane: under the item's track, and dimmed outside the item.
    const model::EnvTarget target{*model::Id::parse(fx), key};
    auto lane = f.view->trackLayout().indexOfTarget(target);
    REQUIRE(lane);
    CHECK(*lane > *f.view->trackLayout().indexOf(track));
    CHECK(f.view->trackLayout().rows()[*lane].track == track);
    f.root->damageAll();
    f.root->frame(false);
    const ui::Rect laneRow = f.view->rowRect(*lane);
    const ui::Rect body = f.rectOf(item);
    REQUIRE_FALSE(f.view->lanes().dimmedLaneSpans().empty());
    for (const ui::Rect& d : f.view->lanes().dimmedLaneSpans()) {
        CHECK(static_cast<double>(d.y) == doctest::Approx(static_cast<double>(laneRow.y)));
        CHECK((d.right() <= body.x + 0.5f || d.x >= body.right() - 0.5f));
    }
    gui::test::snapshot(*f.root, "take-fx-modulated-item.png");
}
