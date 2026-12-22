// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The track panel: its rows and controls, selection, header and meters.
#include <SDL3/SDL.h>
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <memory>
#include <vector>

#include "generated_media.h"
#include "gui_fixture.h"
#include "image_checks.h"
#include "mixer/meter_feed.h"
#include "shell/ui_persistence.h"
#include "supple/base/files.h"
#include "supple/engine/app.h"
#include "supple/model/session.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"
#include "supple/views/arrange.h"
#include "supple/views/envelope_edit.h"
#include "supple/views/envelope_lane.h"
#include "supple/views/launcher.h"
#include "supple/views/mouse_map.h"
#include "test_support.h"
#include "views_fixture.h"

using namespace supple;
using namespace supple::gui::test::arrangement;

TEST_CASE("track heights clamp to a complete TCP top line and resize all rows additively") {
    model::EditTxn txn(model::Session::create(), 1);
    std::vector<model::Id> tracks;
    for (int i = 0; i < 5; ++i) {
        model::Track track;
        track.parent = model::kMaster;
        if (i == 3) track.folderCompact = 1;
        if (i == 4) track.hiddenTcp = true;
        tracks.push_back(txn.create(track));
    }
    txn.modify<model::Track>(model::kMaster, [&](auto& t) { t.children = tracks; });
    views::TrackLayout layout;
    const auto session = txn.preview();
    layout.show(session);
    const float min = views::TrackLayout::kMinHeight;
    const views::TcpRowGeometry compact(min);
    CHECK(min >= compact.top + compact.cell + views::TcpRowGeometry::kResizeGrip);
    layout.setGlobalHeight(8);
    CHECK(layout.globalHeight() == min);
    CHECK(layout.heightOf(*layout.indexOf(tracks[3])) == min);  // compact also clamps
    layout.setGlobalHeight(72);
    layout.setTrackHeight(tracks[0], 8);
    layout.setTrackHeight(tracks[1], 398);
    layout.setTrackHeight(tracks[2], 120);
    layout.setTrackHeight(tracks[4], 70);
    int changes = 0;
    layout.onChanged = [&] { ++changes; };
    layout.adjustAllTrackHeights(8);
    CHECK(changes == 1);
    CHECK(layout.heightOf(*layout.indexOf(tracks[0])) == min + 8);
    CHECK(layout.heightOf(*layout.indexOf(tracks[1])) == views::TrackLayout::kMaxHeight);
    CHECK(layout.heightOf(*layout.indexOf(tracks[2])) == 128);
    CHECK(layout.heightOf(*layout.indexOf(tracks[3])) == 44);  // compact grows by eight, too
    CHECK(layout.heights().at(tracks[4]) == 78);               // hidden tracks participate
    layout.adjustAllTrackHeights(-1000);
    for (const auto id : tracks) CHECK(layout.heights().at(id) == min);
    layout.adjustAllTrackHeights(0.5f);
    for (const auto id : tracks) CHECK(layout.heights().at(id) == min + 0.5f);

    // An expanded row has several take lanes: its total height gets the same step.
    model::Item item;
    item.track = tracks[2];
    item.takes = {model::Id{model::Kind::Take, 1}, model::Id{model::Kind::Take, 2}};
    const auto id = txn.create(item);
    layout.show(txn.preview(), 1);
    layout.setTrackHeight(tracks[2], 72);
    layout.setTakesExpanded(id, true);
    const float expanded = layout.heightOf(*layout.indexOf(tracks[2]));
    layout.adjustAllTrackHeights(8);
    CHECK(layout.heightOf(*layout.indexOf(tracks[2])) ==
          doctest::Approx(static_cast<double>(expanded) + 8));
}

TEST_CASE("track wheel gestures resize mixed rows additively, anchor and can be rebound") {
    Gl& g = gl();
    REQUIRE(g.ok);
    ui::Root root(*g.window, g.fonts, ui::Theme::dark());
    auto* arrange = mount(root);
    auto& layout = arrange->trackLayout();
    layout.setGlobalHeight(120);
    const auto track = layout.rows()[1].track;
    layout.setTrackHeight(track, 160);
    arrange->setViewport({0, 40, 80});
    root.frame(false);
    const auto row = arrange->tcpRowRect(1);
    ui::PointerEvent wheel{ui::PointerEvent::Type::Wheel, {row.x + 100, row.y + row.h / 2}};
    wheel.mods = ui::kCtrl;
    wheel.wheelY = 0.25f;
    const auto version = arrange->session().version;
    root.pointer(wheel);
    root.frame(false);
    CHECK(layout.globalHeight() == 122);
    CHECK(layout.heightOf(*layout.indexOf(track)) == 162);
    const auto after = arrange->tcpRowRect(1);
    CHECK(after.y + after.h / 2 == doctest::Approx(static_cast<double>(wheel.pos.y)));
    CHECK(arrange->session().version == version);
    const auto scroll = arrange->viewport().scrollY;
    wheel.pos.x = arrange->lanesRect().x + 100;
    root.pointer(wheel);
    CHECK(layout.globalHeight() == 122);
    CHECK(layout.heightOf(*layout.indexOf(track)) == 162);
    CHECK(arrange->viewport().scrollY < scroll);  // lanes retain Ctrl+wheel scroll
    wheel.mods = ui::kAlt;
    wheel.wheelY = 1;
    const auto laneRow = arrange->rowRect(1);
    const float fraction = (wheel.pos.y - laneRow.y) / laneRow.h;
    root.pointer(wheel);
    root.frame(false);
    CHECK(layout.globalHeight() == 130);
    CHECK(layout.heightOf(*layout.indexOf(track)) == 170);
    auto anchored = arrange->rowRect(1);
    CHECK(anchored.y + fraction * anchored.h == doctest::Approx(static_cast<double>(wheel.pos.y)));
    wheel.wheelY = -0.25f;
    root.pointer(wheel);
    root.frame(false);
    CHECK(layout.globalHeight() == 128);
    CHECK(layout.heightOf(*layout.indexOf(track)) == 168);
    anchored = arrange->rowRect(1);
    CHECK(anchored.y + fraction * anchored.h == doctest::Approx(static_cast<double>(wheel.pos.y)));
    CHECK(arrange->session().version == version);
    wheel.wheelY = 1;
    wheel.pos.x = row.x + 100;
    root.pointer(wheel);
    CHECK(layout.globalHeight() == 136);  // Alt resizes over the TCP too
    CHECK(layout.heightOf(*layout.indexOf(track)) == 176);
    REQUIRE(arrange->gestures().mouse.set("tcp.wheel", ui::kCtrl, "scroll"));
    auto saved = *gui::test::reloaded<views::MouseMap>(arrange->gestures().mouse.toJson());
    CHECK(saved.behaviour("tcp.wheel", ui::kCtrl) == "scroll");
    CHECK(saved.behaviour("tcp.wheel", ui::kAlt) == "resize_all");
    CHECK(saved.behaviour("tcp.wheel", ui::kCtrl | ui::kShift) == "scroll");  // the plain wheel
    wheel.mods = ui::kCtrl;
    root.pointer(wheel);
    CHECK(layout.globalHeight() == 136);
    // Over the ruler too, with no row to anchor.
    wheel.mods = ui::kAlt;
    wheel.pos = {arrange->lanesRect().x + 100, arrange->lanesRect().y - 10};
    root.pointer(wheel);
    CHECK(layout.globalHeight() == 144);
    CHECK(layout.heightOf(*layout.indexOf(track)) == 184);
}

TEST_CASE("retired TCP wheel zoom settings load with current defaults") {
    const auto doc = requireValue(json::parse(R"({"schema":"supple.mouse/1.0","contexts":{
        "tcp.wheel":{"ctrl":"zoom_height","ctrl+shift":"zoom_height","alt":"resize_all"},
        "item.drag":{"alt":"copy"}}})"));
    const auto loaded = *gui::test::reloaded<views::MouseMap>(doc);
    CHECK(loaded.behaviour("tcp.wheel", ui::kCtrl) == "resize_all");
    CHECK(loaded.behaviour("tcp.wheel", ui::kCtrl | ui::kShift) == "scroll");
    CHECK(loaded.behaviour("tcp.wheel", ui::kAlt) == "resize_all");
    CHECK(loaded.behaviour("item.drag", ui::kAlt) == "copy");
    CHECK_FALSE(loaded.toJson()["contexts"]["tcp.wheel"].find("ctrl+shift"));
    auto edited = loaded;
    CHECK_FALSE(edited.set("tcp.wheel", ui::kShift, "zoom_height"));
}

TEST_CASE("an old arrange sidecar clamps tiny heights and keeps the TCP top line visible") {
    Gl& g = gl();
    REQUIRE(g.ok);
    ui::Root root(*g.window, g.fonts, ui::Theme::dark());
    auto* arrange = mount(root);
    const auto track = arrange->trackLayout().rows()[0].track;
    const auto dir = std::filesystem::temp_directory_path() /
                     ("supple-height-sidecar-" + std::to_string(testProcessId()));
    std::filesystem::create_directories(dir);
    const auto project = dir / "song.json";
    REQUIRE(writeFileAtomic(
        gui::UiPersistence::fileFor(project),
        "{\"schema\":\"supple.ui/1.0\",\"arrange\":{\"row_height\":8,\"track_heights\":{\"" +
            track.str() + "\":9}}}"));
    {
        gui::UiPersistence persistence;
        persistence.add(
            "arrange", [&] { return arrange->saveLayout(); },
            [&](const auto& v) { arrange->loadLayout(v); });
        persistence.tick(project);
        CHECK(arrange->trackLayout().globalHeight() == views::TrackLayout::kMinHeight);
        CHECK(arrange->trackLayout().heightOf(*arrange->trackLayout().indexOf(track)) ==
              views::TrackLayout::kMinHeight);
        // Keep the first row minimal beside normal rows for the real-render check.
        arrange->trackLayout().setGlobalHeight(72);
        root.frame(false);
        const auto row = arrange->tcpRowRect(0);
        // The name line: the name and the four state cells, at any height.
        for (const auto* name : {"name", "mute", "solo", "arm", "monitor"}) {
            const auto* control = arrange->tcpPanel().controlNode(track, name);
            REQUIRE(control);
            CHECK(control->visible);
            CHECK(control->bounds().y >= row.y);
            CHECK(control->bounds().bottom() <= row.bottom() - views::TcpRowGeometry::kResizeGrip);
        }
        for (const auto* name :
             {"polarity", "mono", "fader", "pan", "input", "fx", "addfx", "env", "out"}) {
            const auto* control = arrange->tcpPanel().controlNode(track, name);
            REQUIRE(control);
            CHECK_FALSE(control->visible);
        }
        gui::test::snapshot(root, "minimum-height.png");
        REQUIRE(persistence.flush(project));
    }
    arrange->trackLayout().setTrackHeight(track, 120);
    {
        gui::UiPersistence persistence;
        persistence.add(
            "arrange", [&] { return arrange->saveLayout(); },
            [&](const auto& v) { arrange->loadLayout(v); });
        persistence.tick(project);
        CHECK(arrange->trackLayout().heightOf(*arrange->trackLayout().indexOf(track)) ==
              views::TrackLayout::kMinHeight);
    }
    std::filesystem::remove_all(dir);
}

namespace {

// These tests edit their song, so it is not the one that pictures are taken of.
Session& panelSong() {
    static Session s;
    static const bool once = s.build(6, "-panel");
    (void)once;
    return s;
}

// A press on a row's own ground, between its mix and connections lines: at
// the default height a row's centre is on its fader.
void pressRow(ui::Root& root, ui::Node* row, int clicks = 1, unsigned mods = 0) {
    using G = views::TcpRowGeometry;
    const ui::Rect b = row->bounds();
    const ui::Point at{b.x + b.w / 2, b.y + (G::kMixTop + G::kCellHeight + G::kLinkTop) / 2};
    root.pointer({ui::PointerEvent::Type::Down, at, 1, clicks, mods});
    root.pointer({ui::PointerEvent::Type::Up, at, 1, clicks, mods});
}

double trackDb(Session& s, const char* id) {
    return s.app->head().tracks.find(*model::Id::parse(id))->volumeDb;
}

}  // namespace

TEST_CASE("the TCP renames a strip in place through the bus") {
    Gl& g = gl();
    if (!g.ok) return;
    Session& s = panelSong();
    if (!s.app) return;
    ui::Root root(*g.window, g.fonts, ui::Theme::dark());
    TcpHarness tcp;
    views::ArrangeView* arrange = tcp.mount(root, s);
    views::Viewport v;
    v.pixelsPerSecond = 40;
    arrange->setViewport(v);
    root.damageAll();
    root.frame(false);
    const model::Id tr1 = *model::Id::parse("tr_1");
    ui::Node* row = arrange->tcpPanel().rowNode(tr1);
    REQUIRE(row);
    // Double-click the name: a text field appears, focused, with the old name.
    const ui::Rect name = arrange->tcpPanel().controlNode(tr1, "rename")->bounds();
    const ui::Point at{name.x + 8, name.y + name.h / 2};
    root.pointer({ui::PointerEvent::Type::Down, at, 1, 2});
    root.pointer({ui::PointerEvent::Type::Up, at, 1, 2});
    ui::Node* field = arrange->tcpPanel().controlNode(tr1, "rename");
    REQUIRE(field);
    CHECK(field->visible);
    CHECK(root.focused() == field);
    root.text("Bass");
    root.key(SDLK_RETURN);
    CHECK(tcp.error.empty());
    CHECK(s.app->head().tracks.find(tr1)->name == "Bass");
    CHECK_FALSE(arrange->tcpPanel().controlNode(tr1, "rename")->visible);
    // Opened and left as it was: no edit, and an unnamed track stays unnamed.
    for (const char* title : {"Bass", ""}) {
        auto args = json::Value::object({{"track", "tr_1"}, {"name", title}});
        REQUIRE(s.dispatcher->execute({"track.set", std::move(args), {}}));
        arrange->show(s.app->head());
        root.frame(false);
        const auto version = s.app->head().version;
        REQUIRE(arrange->tcpPanel().rename(tr1));
        root.key(SDLK_RETURN);
        CHECK(s.app->head().version == version);
        CHECK(s.app->head().tracks.find(tr1)->name == title);
    }
}

TEST_CASE("the TCP toggles mute, solo, arm and monitor on the strip") {
    Gl& g = gl();
    if (!g.ok) return;
    Session& s = panelSong();
    if (!s.app) return;
    ui::Root root(*g.window, g.fonts, ui::Theme::dark());
    TcpHarness tcp;
    views::ArrangeView* arrange = tcp.mount(root, s);
    arrange->setViewport({0, 40, 0});
    root.damageAll();
    root.frame(false);
    const model::Id tr2 = *model::Id::parse("tr_2");
    auto* panel = &arrange->tcpPanel();
    // The app's loop syncs the panel to the new version after every command.
    auto sync = [&] {
        arrange->show(s.app->head());
        root.damageAll();
        root.frame(false);
    };
    REQUIRE(panel->controlNode(tr2, "mute"));
    press(root, panel->controlNode(tr2, "mute"));
    CHECK(s.app->head().tracks.find(tr2)->mute);
    sync();
    press(root, panel->controlNode(tr2, "solo"));
    CHECK(s.app->head().tracks.find(tr2)->solo == model::Solo::On);
    sync();
    press(root, panel->controlNode(tr2, "arm"));
    CHECK(s.app->head().tracks.find(tr2)->record.armed);
    sync();
    // A new channel monitors (on, once armed) by default.
    CHECK(s.app->head().tracks.find(tr2)->record.monitor == model::Monitor::On);
    press(root, panel->controlNode(tr2, "monitor"));  // On -> Auto
    CHECK(s.app->head().tracks.find(tr2)->record.monitor == model::Monitor::Auto);
    CHECK(panel->controlNode(tr2, "monitor")->valueText() == "on");  // until the view syncs
    sync();
    CHECK(panel->controlNode(tr2, "monitor")->valueText() == "auto");
    press(root, panel->controlNode(tr2, "monitor"));  // Auto -> Off
    CHECK(s.app->head().tracks.find(tr2)->record.monitor == model::Monitor::Off);
    sync();
    press(root, panel->controlNode(tr2, "monitor"));  // Off -> On
    CHECK(s.app->head().tracks.find(tr2)->record.monitor == model::Monitor::On);
    sync();
    // Polarity and mono sit on the level row, before the fader
    // (docs/specs/session-model.md).
    REQUIRE(panel->controlNode(tr2, "polarity"));
    CHECK(panel->controlNode(tr2, "mono")->bounds().right() <=
          panel->controlNode(tr2, "fader")->bounds().x);
    press(root, panel->controlNode(tr2, "polarity"));
    CHECK(s.app->head().tracks.find(tr2)->phaseInvert);
    sync();
    press(root, panel->controlNode(tr2, "mono"));
    CHECK(s.app->head().tracks.find(tr2)->mono);
    sync();
    CHECK(panel->controlNode(tr2, "polarity")->valueText() == "on");
    press(root, panel->controlNode(tr2, "polarity"));
    CHECK_FALSE(s.app->head().tracks.find(tr2)->phaseInvert);
    CHECK(tcp.error.empty());
    // A master has no row until it is armed or holds an item; then its lane's
    // header has its arm and the lane mute, nothing else.
    const model::Id master = model::kMaster;
    CHECK(panel->controlNode(master, "arm") == nullptr);  // the master is not a row
    REQUIRE(s.dispatcher->execute(
        {"track.set", json::parse(R"({"track": "tr_0", "armed": true})").value(), {}}));
    sync();
    REQUIRE(panel->controlNode(master, "arm"));
    CHECK(panel->controlNode(master, "arm")->visible);
    CHECK(panel->controlNode(master, "name")->bounds().x <
          panel->controlNode(tr2, "name")->bounds().x);
    CHECK(panel->controlNode(master, "lanemute")->visible);
    CHECK_FALSE(panel->controlNode(master, "fader")->visible);
    CHECK_FALSE(panel->controlNode(master, "mute")->visible);
    CHECK_FALSE(panel->controlNode(tr2, "lanemute")->visible);
    press(root, panel->controlNode(master, "lanemute"));
    CHECK(s.app->head().tracks.find(master)->laneMute);
    CHECK_FALSE(s.app->head().tracks.find(master)->mute);
    sync();
    press(root, panel->controlNode(master, "lanemute"));
    sync();
    press(root, panel->controlNode(master, "arm"));
    CHECK_FALSE(s.app->head().tracks.find(master)->record.armed);
    sync();
    CHECK(panel->controlNode(master, "arm") == nullptr);  // no lane again
    CHECK(tcp.error.empty());
}

TEST_CASE("a fader drag is one undo step and lands on the moved value") {
    Gl& g = gl();
    if (!g.ok) return;
    Session& s = panelSong();
    if (!s.app) return;
    ui::Root root(*g.window, g.fonts, ui::Theme::dark());
    TcpHarness tcp;
    views::ArrangeView* arrange = tcp.mount(root, s);
    arrange->setViewport({0, 40, 0});
    root.damageAll();
    root.frame(false);
    const model::Id tr1 = *model::Id::parse("tr_1");
    ui::Node* fader = arrange->tcpPanel().controlNode(tr1, "fader");
    REQUIRE(fader);
    const ui::Rect fb = fader->bounds();
    const std::size_t before = tcp.versions();
    const double startDb = trackDb(s, "tr_1");
    const ui::Point at{fb.x + fb.w / 2, fb.y + fb.h / 2};
    root.pointer({ui::PointerEvent::Type::Down, at, 1});
    for (int i = 1; i <= 20; ++i)  // 20 moves of one drag
        root.pointer({ui::PointerEvent::Type::Move, {at.x - static_cast<float>(i) * 2, at.y}});
    root.pointer({ui::PointerEvent::Type::Up, at, 1});
    CHECK(tcp.error.empty());
    const model::Id tr1b = tr1;
    const double moved = s.app->head().tracks.find(tr1b)->volumeDb;
    CHECK(moved < startDb);  // dragged left: quieter
    // Every move of the drag carried the same coalescing key.
    REQUIRE(tcp.gestures.size() == 20);
    for (const std::string& key : tcp.gestures) CHECK(key == tcp.gestures.front());
    CHECK(tcp.gestures.front().find("tcp.volume:tr_1:") == 0);
    CHECK(tcp.versions() == before + 1);  // one undo step for the whole drag
    // A second drag is a second step, not a continuation of the first.
    const std::size_t afterFirst = tcp.versions();
    root.pointer({ui::PointerEvent::Type::Down, at, 1});
    root.pointer({ui::PointerEvent::Type::Move, {at.x - 4, at.y}});
    root.pointer({ui::PointerEvent::Type::Up, at, 1});
    CHECK(tcp.versions() == afterFirst + 1);
    // A double-click resets to unity, as its own edit.
    root.pointer({ui::PointerEvent::Type::Down, at, 1, 2});
    root.pointer({ui::PointerEvent::Type::Up, at, 1, 2});
    CHECK(trackDb(s, "tr_1") == doctest::Approx(0.0));
    CHECK(tcp.versions() == afterFirst + 2);
}

TEST_CASE("a pan drag is one undo step") {
    Gl& g = gl();
    if (!g.ok) return;
    Session& s = panelSong();
    if (!s.app) return;
    ui::Root root(*g.window, g.fonts, ui::Theme::dark());
    TcpHarness tcp;
    views::ArrangeView* arrange = tcp.mount(root, s);
    arrange->setViewport({0, 40, 0});
    root.damageAll();
    root.frame(false);
    const model::Id tr3 = *model::Id::parse("tr_3");
    ui::Node* pan = arrange->tcpPanel().controlNode(tr3, "pan");
    REQUIRE(pan);
    const ui::Rect pb = pan->bounds();
    const std::size_t before = tcp.versions();
    const ui::Point at{pb.x + pb.w / 2, pb.y + pb.h / 2};
    root.pointer({ui::PointerEvent::Type::Down, at, 1});
    for (int i = 1; i <= 6; ++i)
        root.pointer({ui::PointerEvent::Type::Move, {at.x + static_cast<float>(i) * 3, at.y}});
    root.pointer({ui::PointerEvent::Type::Up, at, 1});
    CHECK(tcp.error.empty());
    CHECK(s.app->head().tracks.find(tr3)->pan > 0.0);
    CHECK(tcp.versions() == before + 1);
}

TEST_CASE("TCP selection follows click, Ctrl+click and Shift+click") {
    Gl& g = gl();
    if (!g.ok) return;
    Session& s = panelSong();
    if (!s.app) return;
    ui::Root root(*g.window, g.fonts, ui::Theme::dark());
    TcpHarness tcp;
    views::ArrangeView* arrange = tcp.mount(root, s);
    arrange->setViewport({0, 40, 0});
    root.damageAll();
    root.frame(false);
    auto* panel = &arrange->tcpPanel();
    const model::Id tr1 = *model::Id::parse("tr_1");
    const model::Id tr3 = *model::Id::parse("tr_3");
    REQUIRE(panel->rowNode(tr1));
    pressRow(root, panel->rowNode(tr1));
    CHECK(tcp.is("tr_1"));
    CHECK(tcp.selected().size() == 1);
    pressRow(root, panel->rowNode(tr3), 1, ui::kCtrl);
    CHECK(tcp.is("tr_1"));
    CHECK(tcp.is("tr_3"));
    pressRow(root, panel->rowNode(tr3), 1, ui::kCtrl);  // toggles off
    CHECK_FALSE(tcp.is("tr_3"));
    pressRow(root, panel->rowNode(tr1));
    pressRow(root, panel->rowNode(tr3), 1, ui::kShift);  // extends
    CHECK(tcp.selected().size() == 3);                   // tr_1..tr_3
    CHECK(tcp.error.empty());
}

TEST_CASE("a TCP row's meter stands at its right edge, clear of the controls") {
    Gl& g = gl();
    if (!g.ok) return;
    Session s;
    REQUIRE(s.build(3));
    ui::Root root(*g.window, g.fonts, ui::Theme::dark());
    TcpHarness tcp;
    views::ArrangeView* arrange = tcp.mount(root, s);
    arrange->setViewport({0, 40, 0});
    root.frame(false);
    auto* panel = &arrange->tcpPanel();
    const model::Id tr1 = *model::Id::parse("tr_1");
    REQUIRE(panel->rowNode(tr1));
    const ui::Rect row = panel->rowNode(tr1)->bounds();
    const ui::Rect meter = panel->controlNode(tr1, "meter")->bounds();
    CHECK(meter.w == views::TcpRowGeometry::kMeterWidth);
    CHECK(meter.right() <= row.right());
    CHECK(meter.right() >= row.right() - 3);
    CHECK(meter.h >= row.h - 8);  // the row's whole height, less a margin
    for (const char* what : {"fx", "addfx", "env", "out", "pan", "fader", "input", "name", "mute",
                             "solo", "arm", "monitor", "polarity", "mono"}) {
        INFO(what);
        const ui::Node* node = panel->controlNode(tr1, what);
        REQUIRE(node);
        CHECK(node->visible);
        CHECK(node->bounds().right() < meter.x);
    }
    // Three lines, each in one order. The name line: the name,
    // then arm, monitor, mute, solo as four cells of one size.
    auto box = [&](const model::Id& track, const char* what) {
        return panel->controlNode(track, what)->bounds();
    };
    const std::vector<ui::Rect> cells = {box(tr1, "arm"), box(tr1, "monitor"), box(tr1, "mute"),
                                         box(tr1, "solo")};
    using G = views::TcpRowGeometry;
    CHECK(box(tr1, "name").right() <= cells[0].x);
    for (std::size_t i = 0; i < cells.size(); ++i) {
        CHECK(cells[i].w == G::kCellWidth);
        CHECK(cells[i].h == G::kCellHeight);
        CHECK(cells[i].y == cells[0].y);
        if (i) CHECK(cells[i].x == cells[i - 1].right() + G::kCellGap);
    }
    // The mix line: polarity, mono, the fader, the pan.
    const std::vector<ui::Rect> mix = {box(tr1, "polarity"), box(tr1, "mono"), box(tr1, "fader"),
                                       box(tr1, "pan")};
    for (std::size_t i = 0; i < mix.size(); ++i) {
        CHECK(mix[i].y >= cells[0].bottom());
        if (i) CHECK(mix[i].x >= mix[i - 1].right());
    }
    // The connections line: the input, fx, +, env, out.
    const std::vector<ui::Rect> links = {box(tr1, "input"), box(tr1, "fx"), box(tr1, "addfx"),
                                         box(tr1, "env"), box(tr1, "out")};
    for (std::size_t i = 0; i < links.size(); ++i) {
        CHECK(links[i].y >= mix[0].bottom());
        if (i) CHECK(links[i].x >= links[i - 1].right());
    }
    // The routing buttons are boxed in both views; "fx" and "+" are text
    // alone until the pointer is on them.
    for (const char* what : {"env", "out"}) {
        const auto* button = dynamic_cast<const ui::Button*>(panel->controlNode(tr1, what));
        REQUIRE(button);
        CHECK_FALSE(button->quiet);
    }
    for (const char* what : {"fx", "addfx"}) {
        const auto* button = dynamic_cast<const ui::Button*>(panel->controlNode(tr1, what));
        REQUIRE(button);
        CHECK(button->quiet);
    }
    CHECK(links.back().right() == cells.back().right());  // one right edge
    CHECK(mix.back().right() == cells.back().right());
}

TEST_CASE("golden: the TCP with one strip of each type") {
    Gl& g = gl();
    if (!g.ok) return;
    Session& s = panelSong();
    if (!s.app) return;
    const cmd::Origin test{cmd::Origin::Type::Test, "gui-test", {}};
    auto run = [&](const char* command, json::Value args) {
        return requireValue(s.dispatcher->execute({command, std::move(args), test}));
    };
    // A buss with a channel under it: the parentage bar and indent show.
    auto bussArgs = json::Value::object({{"type", "buss"}, {"name", "Drum bus"}});
    const std::string buss = run("track.add", std::move(bussArgs))["track"].asString();
    auto childArgs = json::Value::object({{"name", "Kick"}, {"parent", buss}});
    const std::string child = run("track.add", std::move(childArgs))["track"].asString();
    // One muted strip, one soloed, one selected.
    auto mute = json::Value::object({{"track", buss}, {"mute", true}});
    run("track.set", std::move(mute));
    auto solo = json::Value::object({{"track", child}, {"solo", "on"}});
    run("track.set", std::move(solo));
    // A record input on the child: its button names the device's port (the app
    // supplies them from engine.inputs), not just the channel number.
    auto rec = json::Value::object({{"track", child}, {"record_input", json::Value::array()}});
    rec["record_input"].push_back(json::Value(static_cast<std::int64_t>(2)));
    run("track.set", std::move(rec));
    ui::Root root(*g.window, g.fonts, ui::Theme::dark());
    TcpHarness tcp;
    views::ArrangeView* arrange = tcp.mount(root, s);
    arrange->selection().selectTracks({*model::Id::parse(child)});  // and the child is selected
    views::Viewport v;
    v.pixelsPerSecond = 40;
    v.scrollY = 1e6f;  // the buss and its child are the last rows
    arrange->setViewport(v);
    root.damageAll();
    root.frame(false);
    golden(root, "tcp-strips.png");
    // No band at the panel's foot: the rows' area is the whole
    // panel, and scrolled to the end the last strip ends with the lanes.
    auto* panel = static_cast<views::TcpPanel*>(root.find("tcp"));
    CHECK_FALSE(root.find("tcp.foot"));
    CHECK_FALSE(root.find("tcp.add"));
    CHECK_FALSE(root.find("tcp.mixer"));
    const ui::Rect area = panel->bounds();
    CHECK(root.find("tcp.rows")->bounds() == area);
    const ui::Node* last = panel->rowNode(*model::Id::parse(child));
    REQUIRE(last);
    CHECK(std::abs(last->bounds().bottom() - arrange->lanesRect().bottom()) < 0.5f);
}

TEST_CASE("the TCP header's Add track offers exactly Channel, Buss and Master, below it") {
    Gl& g = gl();
    if (!g.ok) return;
    Session& s = panelSong();
    if (!s.app) return;
    ui::Root root(*g.window, g.fonts, ui::Theme::dark());
    TcpHarness tcp;
    views::ArrangeView* arrange = tcp.mount(root, s);
    arrange->setViewport({0, 40, 0});
    root.damageAll();
    root.frame(false);
    ui::Node* add = root.find("tcp-header.add");
    REQUIRE(add);
    CHECK(add->hint.name == "Add a track");
    for (auto [index, type] : {std::pair{0, model::StripType::Channel},
                               {1, model::StripType::Buss},
                               {2, model::StripType::Master}}) {
        press(root, add);
        auto* menu = static_cast<ui::List*>(root.find("tcp.addmenu"));
        REQUIRE(menu);
        CHECK(menu->count() == 3);  // exactly the three strip types
        // At the top of the panel, it opens below the button.
        CHECK(menu->bounds().y >= add->bounds().bottom() - 0.5f);
        const std::size_t before = s.app->head().tracks.size();
        menu->onActivate(static_cast<std::size_t>(index));
        CHECK(s.app->head().tracks.size() == before + 1);
        REQUIRE(tcp.selected().size() == 1);
        const model::Track* created = s.app->head().tracks.find(tcp.selected()[0]);
        REQUIRE(created);
        CHECK(created->type == type);
    }
    CHECK(tcp.error.empty());
}

// The four workspace tabs stay below the header action with or without a chord row.
TEST_CASE("the TCP header holds Add track over the Mixer, Racks, Chords and Clips toggles") {
    Gl& g = gl();
    if (!g.ok) return;
    Session& s = panelSong();
    if (!s.app) return;
    ui::Root root(*g.window, g.fonts, ui::Theme::dark());
    TcpHarness tcp;
    views::ArrangeView* arrange = tcp.mount(root, s);
    arrange->setViewport({0, 40, 0});
    root.damageAll();
    root.frame(false);
    ui::Node* header = root.find("tcp-header");
    REQUIRE(header);
    CHECK(header->valueText() == "Tracks");
    auto rect = [&](const char* id) {
        const ui::Node* n = root.find(id);
        REQUIRE(n);
        return n->bounds();
    };
    auto about = [](float got, float want) { return std::abs(got - want) < 0.5f; };
    auto layoutHolds = [&] {
        const ui::Rect h = header->bounds(), add = rect("tcp-header.add");
        const ui::Rect mixer = rect("tcp-header.mixer"), racks = rect("tcp-header.racks");
        const ui::Rect chords = rect("tcp-header.chords"), clips = rect("tcp-header.clips");
        CHECK(about(add.right(), h.right() - 10));
        CHECK(add.h >= 28);
        CHECK(add.w >= 100);
        float x = h.x + 8;
        for (const auto& tab : {mixer, racks, chords, clips}) {
            CHECK(tab.h >= 40);
            CHECK(tab.w >= 46);
            CHECK(about(tab.w, mixer.w));
            CHECK(about(tab.x, x));
            CHECK(about(tab.y, mixer.y));
            CHECK(tab.y > add.bottom());
            CHECK(about(tab.bottom(), h.bottom() - 6));
            x = tab.right();
        }
        CHECK(about(x, h.right() - 8));
    };
    layoutHolds();
    const auto tallBefore = header->bounds().h;
    arrange->setChordRow(!arrange->chordRowShown());
    root.frame(false);
    CHECK(header->bounds().h != tallBefore);
    layoutHolds();
    arrange->setChordRow(!arrange->chordRowShown());
    root.frame(false);

    // Mixer and Racks run the app's callbacks and are lit while it says
    // each is shown, by whatever route it opened.
    CHECK(root.find("tcp-header.mixer")->hint.action == "ui.mixer");
    CHECK(root.find("tcp-header.racks")->hint.action == "ui.rack");
    CHECK(root.find("tcp-header.chords")->hint.action == "ui.view.chords");
    CHECK(root.find("tcp-header.clips")->hint.action == "ui.clips");
    CHECK(root.find("tcp-header.mixer")->valueText() == "off");
    press(root, root.find("tcp-header.mixer"));
    CHECK(tcp.mixerOpen);
    CHECK(root.find("tcp-header.mixer")->valueText() == "on");
    press(root, root.find("tcp-header.racks"));
    CHECK(tcp.racksOpen);
    CHECK(root.find("tcp-header.racks")->valueText() == "on");
    // Closed elsewhere (a key, the panel's own Close): the next pass redraws
    // the header, and the toggle's accent tint is gone.
    root.pointer({ui::PointerEvent::Type::Move, {header->bounds().right() + 300, 400}});
    root.frame(false);
    auto mixerFill = [&] {
        const gui::Image image = root.readBack();
        const float ratio = static_cast<float>(image.width) / g.window->width();
        const ui::Rect r = root.find("tcp-header.mixer")->bounds();
        const auto x = static_cast<std::size_t>((r.x + 4) * ratio);
        const auto y = static_cast<std::size_t>((r.y + r.h / 2) * ratio);
        const std::size_t i = (y * static_cast<std::size_t>(image.width) + x) * 4;
        return std::array<int, 3>{image.rgba[i], image.rgba[i + 1], image.rgba[i + 2]};
    };
    const auto lit = mixerFill();
    tcp.mixerOpen = false;
    arrange->refreshPanelToggles();
    root.frame(false);
    CHECK(root.find("tcp-header.mixer")->valueText() == "off");
    CHECK(mixerFill() != lit);
}

TEST_CASE("a double-click on the TCP's empty space adds a channel; on a row it does not") {
    Gl& g = gl();
    if (!g.ok) return;
    Session s;
    REQUIRE(s.build(2));
    ui::Root root(*g.window, g.fonts, ui::Theme::dark());
    TcpHarness tcp;
    views::ArrangeView* arrange = tcp.mount(root, s);
    arrange->setViewport({0, 40, 0});
    root.damageAll();
    root.frame(false);
    const ui::Rect rows = root.find("tcp.rows")->bounds();
    const std::size_t before = s.app->head().tracks.size();
    auto doubleClick = [&](ui::Point at) {
        root.pointer({ui::PointerEvent::Type::Down, at, 1, 1});
        root.pointer({ui::PointerEvent::Type::Up, at, 1, 1});
        root.pointer({ui::PointerEvent::Type::Down, at, 1, 2});
        root.pointer({ui::PointerEvent::Type::Up, at, 1, 2});
        root.frame(false);
    };
    // On a row (its empty part): no new track.
    auto* panel = static_cast<views::TcpPanel*>(root.find("tcp"));
    const ui::Node* first = panel->rowNode(s.app->head().tracks.find(model::kMaster)->children[0]);
    REQUIRE(first);
    doubleClick({first->bounds().x + first->bounds().w * 0.6f, first->bounds().bottom() - 8});
    CHECK(s.app->head().tracks.size() == before);
    // Below the last row: a channel, selected.
    doubleClick({rows.x + rows.w / 2, rows.bottom() - 10});
    CHECK(s.app->head().tracks.size() == before + 1);
    REQUIRE(tcp.selected().size() == 1);
    const model::Track* created = s.app->head().tracks.find(tcp.selected()[0]);
    REQUIRE(created);
    CHECK(created->type == model::StripType::Channel);
    // A single click there adds nothing.
    root.pointer({ui::PointerEvent::Type::Down, {rows.x + rows.w / 2, rows.bottom() - 10}, 1, 1});
    root.pointer({ui::PointerEvent::Type::Up, {rows.x + rows.w / 2, rows.bottom() - 10}, 1, 1});
    CHECK(s.app->head().tracks.size() == before + 1);
    // A right-click there: the "+ track" menu at the pointer; its second row adds a buss.
    const ui::Point at{rows.x + rows.w / 2, rows.bottom() - 10};
    root.pointer({ui::PointerEvent::Type::Down, at, 3, 1});
    root.pointer({ui::PointerEvent::Type::Up, at, 3, 1});
    root.frame(false);
    ui::Node* menu = root.find("tcp.addmenu");
    REQUIRE(menu);
    CHECK(std::abs(menu->bounds().x - at.x) < 2);
    const ui::Point buss = ui::menuRowCentre(*menu, static_cast<std::size_t>(1));
    root.pointer({ui::PointerEvent::Type::Move, buss});
    root.pointer({ui::PointerEvent::Type::Down, buss, 1, 1});
    root.pointer({ui::PointerEvent::Type::Up, buss, 1, 1});
    CHECK(s.app->head().tracks.size() == before + 2);
    REQUIRE(tcp.selected().size() == 1);
    CHECK(s.app->head().tracks.find(tcp.selected()[0])->type == model::StripType::Buss);
    CHECK(tcp.error.empty());
}

TEST_CASE("the TCP meters take readings from the feed and hold peaks") {
    Gl& g = gl();
    if (!g.ok) return;
    Session& s = panelSong();
    if (!s.app) return;
    std::vector<gui::StripReading> readings;
    gui::MeterFeed feed([&readings] { return readings; });
    ui::Root root(*g.window, g.fonts, ui::Theme::dark());
    TcpHarness tcp;
    views::ArrangeView* arrange = tcp.mount(root, s, &feed);
    arrange->setViewport({0, 40, 0});
    root.damageAll();
    root.frame(false);
    const model::Id tr1 = *model::Id::parse("tr_1");
    ui::Meter* meter = static_cast<ui::Meter*>(arrange->tcpPanel().controlNode(tr1, "meter"));
    REQUIRE(meter);
    // A reading for tr_1 (and one for a track the panel does not show).
    gui::StripReading r;
    r.track = "tr_1";
    r.peak[0] = r.peak[1] = 0.5f;  // -6 dBFS
    r.rms[0] = r.rms[1] = 0.25f;
    readings = {r};
    feed.poll();
    CHECK(meter->shownPeakDb(0) == doctest::Approx(static_cast<double>(-6.02f)).epsilon(0.2));
    // The hold keeps it for a while, then the decay ticks it down.
    readings.clear();
    feed.poll();
    const float held = meter->shownPeakDb(0);
    CHECK(held > -10.0f);
    for (int i = 0; i < 30; ++i) feed.poll();
    CHECK(meter->shownPeakDb(0) < held);
    // A clip (a reading at or over full scale) latches until the meter is
    // clicked, which also clears the hold.
    gui::StripReading hot;
    hot.track = "tr_1";
    hot.peak[0] = hot.peak[1] = 1.2f;
    hot.rms[0] = hot.rms[1] = 0.5f;
    readings = {hot};
    feed.poll();
    CHECK(meter->clipped());
    press(root, meter);
    CHECK_FALSE(meter->clipped());
}

TEST_CASE("the meters repaint only themselves, not the arrange content") {
    Gl& g = gl();
    if (!g.ok) return;
    Session& s = panelSong();
    if (!s.app) return;
    std::vector<gui::StripReading> readings;
    gui::MeterFeed feed([&readings] { return readings; });
    ui::Root root(*g.window, g.fonts, ui::Theme::dark());
    TcpHarness tcp;
    views::ArrangeView* arrange = tcp.mount(root, s, &feed);
    arrange->setViewport({0, 40, 0});
    root.frame(false);
    const std::uint64_t repaints = root.stats().repaints;
    const double area = root.stats().repaintedArea;
    const model::Id tr1 = *model::Id::parse("tr_1");
    ui::Meter* meter = static_cast<ui::Meter*>(arrange->tcpPanel().controlNode(tr1, "meter"));
    REQUIRE(meter);
    ui::Rect meterRect = meter->bounds();
    gui::StripReading r;
    r.track = "tr_1";
    r.peak[0] = r.peak[1] = 0.7f;
    readings = {r};
    feed.poll();
    root.frame(false);
    // Only the meter's own rectangle (or a little more) was repainted.
    CHECK(root.stats().repaintedArea - area < 4000.0);
    CHECK(root.stats().repaintedArea - area > 0.0);
    (void)repaints;
    (void)meterRect;
}

TEST_CASE("the strip's input button names the ports and hands the anchor to the app") {
    Gl& g = gl();
    if (!g.ok) return;
    Session& s = panelSong();
    if (!s.app) return;
    const cmd::Origin test{cmd::Origin::Type::Test, "gui-test", {}};
    auto add = json::Value::object({{"name", "Rec"}});
    auto created = requireValue(s.dispatcher->execute({"track.add", std::move(add), test}));
    const std::string track = created["track"].asString();
    auto rec = json::Value::object({{"track", track}, {"record_input", json::Value::array()}});
    rec["record_input"].push_back(json::Value(static_cast<std::int64_t>(1)));
    rec["record_input"].push_back(json::Value(static_cast<std::int64_t>(2)));
    REQUIRE(s.dispatcher->execute({"track.set", std::move(rec), test}));
    ui::Root root(*g.window, g.fonts, ui::Theme::dark());
    TcpHarness tcp;
    views::ArrangeView* arrange = tcp.mount(root, s);
    views::Viewport v;
    v.pixelsPerSecond = 40;
    v.scrollY = 1e6f;  // the new strip is the last row
    arrange->setViewport(v);
    root.damageAll();
    root.frame(false);
    ui::Node* button = arrange->tcpPanel().controlNode(*model::Id::parse(track), "input");
    REQUIRE(button);
    // The strip shows the port names; a narrow strip clips the tail, so the
    // name is a prefix (the menu shows them whole).
    CHECK(button->valueText().rfind("AUX0", 0) == 0);
    pressAt(root, *button);  // and the app is asked to pick
    CHECK(tcp.pickedTrack == track);
    CHECK(tcp.pickedAnchor.w > 0);
    CHECK(tcp.pickedAnchor.x > 0);
    CHECK(tcp.pickedAnchor.y > 0);
    CHECK(tcp.pickedAnchor.x == button->bounds().x);
    CHECK(tcp.pickedAnchor.y == button->bounds().y);
}

TEST_CASE("meters ignore hidden ancestors and reset their hold on reopening") {
    Gl& g = gl();
    REQUIRE(g.ok);
    ui::Root root(*g.window, g.fonts, ui::Theme::dark());
    auto parent = std::make_unique<ui::Node>("panel");
    auto* panel = parent.get();
    auto& meter = parent->emplace<ui::Meter>("meter");
    meter.layout.width = ui::SizeRule::fixed(24);
    root.setContent(std::move(parent));
    std::vector<gui::StripReading> readings = {{"tr_1", {1.2f, 1.2f}, {0.5f, 0.5f}}};
    gui::MeterFeed feed([&] { return readings; });
    feed.attach("tr_1", &meter);
    root.frame(false);
    feed.poll();
    CHECK(meter.clipped());
    panel->visible = false;
    root.damageAll();
    root.frame(false);
    const auto repaints = root.stats().repaints;
    for (int i = 0; i < 30; ++i) {
        feed.poll();
        root.frame(false);
    }
    CHECK(root.stats().repaints == repaints);
    panel->visible = true;
    readings.clear();
    feed.poll();
    CHECK_FALSE(meter.clipped());
    CHECK(meter.shownPeakDb(0) < -100);
    feed.detach(&meter);
}

TEST_CASE("pan controls: lane names, percentages and compensation switch editing") {
    for (const std::string param : {"width", "pan_left", "pan_right", "pan_boost"}) {
        model::Envelope env;
        env.target = {{model::Kind::Track, 1}, param};
        const auto scale = views::envScale(env);
        REQUIRE(scale);
        if (param == "pan_boost") {
            CHECK(views::envTitle(env) == "Gain compensation");
            CHECK(scale->toNorm(.49) == 0);
            CHECK(scale->toNorm(.5) == 1);
            CHECK(scale->fromNorm(.49) == 0);
            CHECK(scale->fromNorm(.5) == 1);
            CHECK(scale->text(.49) == "off");
            CHECK(scale->text(.5) == "on");
        } else {
            CHECK(scale->toNorm(-100) == 0);
            CHECK(scale->toNorm(100) == 1);
            CHECK(scale->fromNorm(.5) == 0);
            CHECK(scale->fromNorm(2) == 100);
            CHECK(views::envTitle(env) == (param == "width"      ? "Width"
                                           : param == "pan_left" ? "Pan left"
                                                                 : "Pan right"));
            if (param == "width") CHECK(scale->text(35) == "+35 %");
        }
        const std::vector<model::EnvPoint> pts{{0, 0}};
        const auto moved = views::movePoints(pts, pts, 0, 1, *scale);
        CHECK(moved.points[0].value == (param == "pan_boost" ? 1 : 100));
    }
}
