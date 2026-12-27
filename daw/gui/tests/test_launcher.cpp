// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The clip launcher pane (docs/specs/gui-arrange.md#clip-launcher; ADR-0097), driven through the
// same pointer paths as the app.
#include <SDL3/SDL_keycode.h>
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <fstream>
#include <functional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <vector>

#include "arrange/clip_clipboard.h"
#include "arrange/launch_capture.h"
#include "arrange/launch_views.h"
#include "gui_fixture.h"
#include "image_checks.h"
#include "launcher_fixture.h"
#include "settings/audio_device.h"
#include "shell/app_actions.h"
#include "supple/audio/audio_file.h"
#include "supple/gui/window.h"
#include "supple/json/parse.h"
#include "supple/json/write.h"
#include "supple/peaks/peaks.h"
#include "supple/product.h"
#include "supple/time/timeline.h"
#include "supple/ui/forms.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"
#include "supple/views/arrange.h"
#include "supple/views/follow_words.h"
#include "ui_driver.h"

using namespace supple;
using gui::test::ids;
using gui::test::texts;
using Pointer = ui::PointerEvent::Type;
using namespace supple::gui::test::launcher;

namespace {

// Geometry is in floats; doctest compares in doubles.
template <typename T>
doctest::Approx near(T value) {
    return doctest::Approx(static_cast<double>(value));
}

}  // namespace

TEST_CASE("launcher: hidden without scenes; with them, a column per scene on the track rows") {
    LauncherFixture f;
    f.exec("track.add", R"({"type":"channel","name":"Lead"})");
    CHECK_FALSE(f.view->launcherShown());
    CHECK_FALSE(f.view->launcherPane().visible);
    const float lanesX = f.view->lanesRect().x;
    f.snapshot("launcher-hidden.png");
    f.song();
    REQUIRE(f.view->launcherShown());
    views::LauncherPane& pane = f.view->launcherPane();
    views::LauncherHeader& header = f.view->launcherHeader();
    // Between the track panel and the lanes, wide enough for its columns
    // (three scenes, the + cell and the Arr column), its header cell above it.
    CHECK(pane.bounds().x == near(lanesX));
    CHECK(pane.bounds().w ==
          near(3 * views::LauncherColumns::kColumn + 2 * views::LauncherColumns::kArr));
    CHECK(f.view->lanesRect().x == near(pane.bounds().right()));
    CHECK(header.bounds().x == near(pane.bounds().x));
    CHECK(header.bounds().w == near(pane.bounds().w));
    CHECK(header.bounds().bottom() == near(pane.bounds().y));
    // Scene keys sit directly above their cells with room to press.
    CHECK(header.scenesRow().bottom() == near(pane.bounds().y));
    CHECK(header.scenesRow().h >= 26);
    // One row model: a cell's top and height are its track row's.
    for (const char* track : {"tr_1", "tr_2", "tr_3"}) {
        const std::size_t r = f.row(track);
        CHECK(pane.cellRect(r, 0).y == near(f.view->rowRect(r).y));
        CHECK(pane.cellRect(r, 0).h == near(f.view->rowRect(r).h));
    }
    CHECK(pane.cellRect(f.row("tr_1"), 1).x ==
          near(pane.bounds().x + views::LauncherColumns::kColumn));
    // Channels have cells (the buss none): three clips and six empty cells.
    CHECK(pane.stats.cells == 12);  // Lead, Drums, Bass and Keys
    CHECK(pane.stats.clips == 3);
    CHECK(pane.stats.empty == 9);
    CHECK(pane.stats.names == std::vector<std::string>{"Kit A", "Kit B", "Root"});
    // Each clip's content by the shared item-body drawing: 4 + 3 + 2 notes.
    CHECK(pane.stats.notes == 9);
    f.snapshot("launcher-pane.png");
}

TEST_CASE("launcher: a clip that repeats a part of its content shows what is heard of it") {
    LauncherFixture f;
    f.song();
    views::LauncherPane& pane = f.view->launcherPane();
    f.exec("clip.remove", R"({"clip":"cl_2"})");
    f.exec("clip.remove", R"({"clip":"cl_3"})");
    f.sync();
    CHECK(pane.stats.notes == 4);  // C D C D, a beat each
    const auto loop = [&](const char* args) {
        f.exec("clip.set", std::string(R"({"clip":"cl_1","loop":)") + args + "}");
        f.sync();
        return pane.stats.notes;
    };
    CHECK(loop(R"({"on":true,"start":0,"length":1})") == 4);    // C C C C
    CHECK(loop(R"({"on":true,"start":0,"length":1.5})") == 5);  // C D' C D' C
    f.snapshot("launcher-loop-part.png");
    // The rest of the second C, struck where the loop begins, and the last D, three times.
    CHECK(loop(R"({"on":true,"start":2.5,"length":1.5})") == 6);
    CHECK(loop(R"({"on":true,"start":0,"length":4})") == 4);  // all of it
    CHECK(loop(R"({"on":true,"start":0,"length":0.0000001})") == 8192);
    CHECK(loop(R"({"on":false})") == 4);
}

TEST_CASE(
    "launcher: View > Clip launcher chooses; a drag sets the width, all the way fills the view") {
    LauncherFixture f;
    f.song();
    views::LauncherPane& pane = f.view->launcherPane();
    // The choice beats the project's rule, and the UI file keeps it.
    f.view->setLauncherShown(false);
    f.sync();
    CHECK_FALSE(pane.visible);
    json::Value saved = f.view->saveLayout();
    REQUIRE(saved.find("clips"));
    CHECK_FALSE(saved["clips"]["shown"].asBool());
    f.view->loadLayout(json::Value::object());  // a project that never chose
    f.sync();
    CHECK(pane.visible);
    // A drag on the pane's right edge sets its width.
    const float edge = pane.bounds().right() - 2;
    const float y = pane.bounds().y + 200;
    f.drag({edge, y}, {edge + 60, y});
    CHECK(pane.bounds().w ==
          near(3 * views::LauncherColumns::kColumn + 2 * views::LauncherColumns::kArr + 60));
    CHECK(f.view->lanesRect().x == near(pane.bounds().right()));
    // Past the room the lanes need, it fills the view: the lanes and the
    // ruler hide; a drag back brings them.
    f.drag({pane.bounds().right() - 2, y}, {1090, y});
    CHECK(f.view->launcherFull());
    CHECK_FALSE(f.view->ruler().visible);
    saved = f.view->saveLayout();
    CHECK(saved["clips"]["full"].asBool());
    f.drag({pane.bounds().right() - 2, y}, {500, y});
    CHECK_FALSE(f.view->launcherFull());
    CHECK(f.view->ruler().visible);
    CHECK(f.view->lanesRect().w > 100);
    CHECK(f.view->lanesRect().x == near(pane.bounds().right()));
    // A reopened project gets the width back.
    saved = f.view->saveLayout();
    const float width = pane.bounds().w;
    f.view->loadLayout(json::Value::object());
    f.sync();
    CHECK(pane.bounds().w ==
          near(3 * views::LauncherColumns::kColumn + 2 * views::LauncherColumns::kArr));
    f.view->loadLayout(saved);
    f.sync();
    CHECK(pane.bounds().w == near(width));
    CHECK(f.errors.empty());
}

TEST_CASE("launcher: the engine's launch state reaches the pane (launch.clip, dummy audio)") {
    LauncherFixture f;
    f.song();
    f.exec("engine.start", R"({"backend":"dummy"})");
    const double at = f.exec("launch.clip", R"({"clip":"cl_1"})")["beat"].asDouble();
    // Until the engine hears it, as the app's loop sees it each pass.
    CHECK(f.runUntil(
        [&] {
            f.view->setLaunchState(gui::launchViews(f.app->launchState()));
            f.sync();
            return f.view->launcherPane().stats.playing == 1;
        },
        at, "Kit A heard"));
    const auto& state = f.view->launchState();
    const auto it = state.find(*model::Id::parse("tr_1"));
    REQUIRE(it != state.end());
    CHECK(it->second.clip == model::Id::parse("cl_1"));
    f.exec("engine.stop", "{}");
}

TEST_CASE("launcher: click zones: a clip's ▶ launches, its body selects, the square stops") {
    LauncherFixture f;
    f.song();
    f.exec("engine.start", R"({"backend":"dummy"})");
    views::LauncherPane& pane = f.view->launcherPane();
    const std::size_t drums = f.row("tr_1"), bass = f.row("tr_2"), keys = f.row("tr_3");
    const model::Id kitA = *model::Id::parse("cl_1"), kitB = *model::Id::parse("cl_2");
    // Empty cells show the stop square only on tracks with clips: one on the
    // Drums, two on the Bass; the Keys have no clips, so nothing to stop.
    CHECK(pane.stats.squares == 3);
    // A click on a body selects it and launches nothing.
    f.click(centre(views::LauncherPane::bodyRect(pane.cellRect(drums, 1))));
    CHECK(f.view->selection().clips() == std::vector<model::Id>{kitB});
    CHECK(f.ran.empty());
    // Ctrl adds one.
    f.click(centre(views::LauncherPane::bodyRect(pane.cellRect(drums, 0))), {.mods = ui::kCtrl});
    CHECK(f.view->selection().clips() == std::vector<model::Id>{kitB, kitA});
    CHECK(pane.stats.selected == 2);
    f.snapshot("launcher-selected.png");
    // A click on a ▶ launches and keeps the selection.
    f.click(centre(views::LauncherPane::playZone(pane.cellRect(drums, 0))));
    CHECK(f.ran == std::vector<std::string>{"launch.clip"});
    CHECK(f.view->selection().clips() == std::vector<model::Id>{kitB, kitA});
    // An empty cell's square stops the track and selects nothing.
    f.ran.clear();
    f.click(centre(views::LauncherPane::stopZone(pane.cellRect(bass, 0))));
    CHECK(f.ran == std::vector<std::string>{"launch.stop"});
    CHECK(f.view->selection().clips() == std::vector<model::Id>{kitB, kitA});
    CHECK_FALSE(f.view->selectedCell());
    // Beside the square, a click selects the cell and stops nothing; so does
    // the middle of a cell on a track without clips.
    f.ran.clear();
    f.click({pane.cellRect(bass, 2).x + 8, pane.cellRect(bass, 2).bottom() - 8});
    CHECK(f.ran.empty());
    CHECK(f.view->selectedCell()->scene == model::Id::parse("sc_3"));
    const ui::Rect cell = pane.cellRect(keys, 0);
    f.click(centre(views::LauncherPane::stopZone(cell)));
    CHECK(f.ran.empty());
    REQUIRE(f.view->selectedCell());
    CHECK(f.view->selectedCell()->scene == model::Id::parse("sc_1"));
    CHECK(f.view->selection().clips().empty());
    CHECK(pane.stats.selected == 1);
    // A press on the lanes clears it.
    f.click({f.view->lanesRect().x + 300, f.view->lanesRect().y + 400});
    CHECK_FALSE(f.view->selectedCell());
    f.exec("engine.stop", "{}");
    CHECK(f.errors.empty());
}

TEST_CASE("launcher: a double-click opens a clip, or makes a one-bar MIDI clip and opens it") {
    LauncherFixture f;
    f.song();
    views::LauncherPane& pane = f.view->launcherPane();
    const std::size_t drums = f.row("tr_1"), keys = f.row("tr_3");
    f.click(centre(views::LauncherPane::bodyRect(pane.cellRect(drums, 0))), {.clicks = 2});
    CHECK(f.opened == std::vector<model::Id>{*model::Id::parse("cl_1")});
    const ui::Rect cell = pane.cellRect(keys, 2);
    f.click({cell.x + 8, cell.bottom() - 8}, {.clicks = 2});
    const auto made = views::LauncherGrid(f.app->head())
                          .clip(*model::Id::parse("tr_3"), *model::Id::parse("sc_3"));
    REQUIRE(made);
    const model::Clip* clip = f.app->head().clips.find(*made);
    CHECK(clip->kind == model::ClipKind::Midi);
    CHECK(clip->length == doctest::Approx(4));  // one 4/4 bar
    CHECK(f.opened.back() == *made);
    CHECK(f.view->selection().clips() == std::vector<model::Id>{*made});
    CHECK(f.ran == std::vector<std::string>{"clip.add"});
}

TEST_CASE("launcher: a clip drags to an empty cell (Ctrl copies); an occupied one refuses it") {
    LauncherFixture f;
    f.song();
    views::LauncherPane& pane = f.view->launcherPane();
    const std::size_t drums = f.row("tr_1"), bass = f.row("tr_2"), keys = f.row("tr_3");
    const ui::Point kitA = centre(views::LauncherPane::bodyRect(pane.cellRect(drums, 0)));
    // Onto Root's cell: refused, nothing changes.
    f.drag(kitA, centre(pane.cellRect(bass, 1)));
    CHECK(f.ran.empty());
    // Onto the Keys' empty Chorus cell: moved.
    const ui::Rect target = pane.cellRect(keys, 2);
    f.drag(kitA, {target.x + 8, target.bottom() - 8});
    CHECK(f.ran == std::vector<std::string>{"clip.move"});
    const model::Clip* moved = f.app->head().clips.find(*model::Id::parse("cl_1"));
    CHECK(moved->track == model::Id::parse("tr_3"));
    CHECK(moved->scene == model::Id::parse("sc_3"));
    // With Ctrl, Kit B is copied into the Drums' Chorus cell and the copy selected.
    f.ran.clear();
    const ui::Rect empty = pane.cellRect(drums, 2);
    f.drag(centre(views::LauncherPane::bodyRect(pane.cellRect(drums, 1))),
           {empty.x + 8, empty.bottom() - 8}, {.mods = ui::kCtrl});
    CHECK(f.ran == std::vector<std::string>{"clip.duplicate"});
    const auto copy = views::LauncherGrid(f.app->head())
                          .clip(*model::Id::parse("tr_1"), *model::Id::parse("sc_3"));
    REQUIRE(copy);
    CHECK(f.view->selection().clips() == std::vector<model::Id>{*copy});
    CHECK(f.app->head().clips.find(*model::Id::parse("cl_2")));  // the original stays
    CHECK(f.errors.empty());
}

TEST_CASE("launcher: a press on a selected clip gives the keys back to the clips") {
    LauncherFixture f;
    f.song();
    views::Selection& selection = f.view->selection();
    const ui::Rect cell = f.view->launcherPane().cellRect(f.row("tr_1"), 0);
    f.click(centre(views::LauncherPane::bodyRect(cell)));
    const std::vector<model::Id> clips = selection.clips();
    REQUIRE(clips.size() == 1);
    selection.selectTracks({*model::Id::parse("tr_2")});  // Delete would remove the track
    f.click(centre(views::LauncherPane::bodyRect(cell)));
    CHECK(selection.focusOn(views::Selection::Focus::Clips));
    CHECK(selection.clips() == clips);
}

TEST_CASE("launcher: another project starts with no clip selected") {
    LauncherFixture f;
    f.song();
    const model::Id clip = *model::Id::parse("cl_1");
    f.view->selectClips({clip});
    // The next project has a cl_1 of its own.
    f.view->show(f.app->head(), nullptr, 1);
    CHECK(f.view->selection().clips().empty());
}

TEST_CASE("launcher: a cancelled drag lets go of what it held") {
    LauncherFixture f;
    f.song();
    views::LauncherPane& pane = f.view->launcherPane();
    views::LauncherHeader& header = f.view->launcherHeader();
    const std::size_t drums = f.row("tr_1"), keys = f.row("tr_3");
    const ui::Rect lanes = f.view->lanesRect();
    // Presses at `from`, drags to `held`, loses the drag there; the pointer
    // then moves on and a button is let go over `to`.
    auto cancelled = [&](ui::Point from, ui::Point held, ui::Point to) {
        f.pointer(Pointer::Down, from);
        f.pointer(Pointer::Move, {from.x + 6, from.y});
        f.pointer(Pointer::Move, held);
        f.pointer(Pointer::Cancel, held);
        f.pointer(Pointer::Move, to);
        f.pointer(Pointer::Up, to);
        f.sync();
    };
    const ui::Point clip = centre(views::LauncherPane::bodyRect(pane.cellRect(drums, 0)));
    const ui::Point lane{lanes.x + 200, f.view->rowRect(drums).y + 20};
    f.pointer(Pointer::Down, clip);
    f.pointer(Pointer::Move, lane);
    REQUIRE(f.view->gestures().clipGhost());
    f.pointer(Pointer::Cancel, lane);
    CHECK_FALSE(f.view->gestures().clipGhost());
    cancelled(clip, lane, centre(pane.cellRect(keys, 2)));
    const ui::Rect intro = header.sceneRect(0);
    cancelled({intro.x + 40, intro.y + 8}, lane, {header.sceneRect(2).x + 40, intro.y + 8});
    CHECK_FALSE(f.view->gestures().sceneGhost());
    CHECK(f.ran.empty());
    const float width = pane.bounds().w;
    const ui::Point edge{pane.bounds().right() - 2, pane.bounds().y + 200};
    cancelled(edge, {edge.x + 6, edge.y}, {edge.x + 60, edge.y});
    CHECK(pane.bounds().w == near(width + 6));
}

TEST_CASE("launcher: the header's buttons, scene ▶, rename, move, + and the scene and clip menus") {
    LauncherFixture f;
    f.song();
    f.exec("engine.start", R"({"backend":"dummy"})");
    views::LauncherHeader& header = f.view->launcherHeader();
    views::LauncherPane& pane = f.view->launcherPane();
    f.click(centre(header.stopRect()));
    f.click(centre(header.arrangementRect()));
    const ui::Rect verse = header.sceneRect(1);
    f.click({verse.x + 8, verse.y + verse.h / 2});
    CHECK(f.ran == std::vector<std::string>{"launch.stop", "launch.arrangement", "launch.scene"});
    // A double-click on a name renames the scene.
    f.ran.clear();
    f.click({verse.x + 40, verse.y + verse.h / 2}, {.clicks = 2});
    REQUIRE(f.root->find("launcher-name"));
    f.root->frame(false);
    f.root->text("Hook");
    f.root->key(SDLK_RETURN);
    f.sync();
    CHECK(f.app->head().scenes.find(*model::Id::parse("sc_2"))->name == "Hook");
    // A drag moves the column: Intro to the end.
    const ui::Rect intro = header.sceneRect(0);
    f.drag({intro.x + 40, intro.y + 8}, {header.sceneRect(2).x + 40, intro.y + 8});
    CHECK(views::scenesInOrder(f.app->head()).back() == model::Id::parse("sc_1"));
    // + adds a scene at the end.
    f.click(centre(header.addRect()));
    CHECK(f.app->head().scenes.size() == 4);
    // The scene menu.
    f.rightClick({header.sceneRect(0).x + 40, intro.y + 8});
    ui::Node* menu = f.root->find("launcher.scene.menu");
    REQUIRE(menu);
    std::vector<std::string> rows;
    for (const auto& item : ui::menuItems(*menu)) rows.push_back(item.label);
    CHECK(rows == std::vector<std::string>{"Rename…", "Colour…", "Insert at playhead",
                                           "Insert at end", "Follow the song's key and chords",
                                           "Write harmony to the context track", "Lay out scenes…",
                                           "", "Delete"});
    f.root->closePopups();
    // The clip menu: its rows, and Mode sets the clip's.
    const std::size_t drums = f.row("tr_1");
    f.rightClick(centre(views::LauncherPane::bodyRect(pane.cellRect(drums, 2))));
    menu = f.root->find("launcher.clip.menu");
    REQUIRE(menu);
    rows.clear();
    for (const auto& item : ui::menuItems(*menu)) rows.push_back(item.label);
    CHECK(rows == std::vector<std::string>{"Rename…", "Colour…", "", "Mode: Loop", "Mode: Once",
                                           "Quantize…", "", "Duplicate",
                                           "Lay on timeline at playhead", "Take FX…", "Delete"});
    const auto once = ui::menuItems(*menu)[4].run;
    const auto takeFx = ui::menuItems(*menu)[9].run;
    const auto remove = ui::menuItems(*menu)[10].run;
    f.root->closePopups();
    // Take FX… hands the app the clip's active take (it opens that chain).
    takeFx();
    {
        const auto fill =
            views::LauncherGrid(f.app->head())
                .clip(*model::Id::parse("tr_1"), views::scenesInOrder(f.app->head())[2]);
        REQUIRE(fill);
        REQUIRE(f.takeFx.size() == 1);
        CHECK(f.takeFx.front() == f.app->head().clips.find(*fill)->activeTake);
    }
    once();
    f.sync();
    const auto clip = views::LauncherGrid(f.app->head())
                          .clip(*model::Id::parse("tr_1"), views::scenesInOrder(f.app->head())[2]);
    REQUIRE(clip);
    CHECK(f.app->head().clips.find(*clip)->mode == model::ClipMode::Once);
    // Delete hands the app the selected clips, which the right-click selected.
    remove();
    CHECK(f.removed == std::vector<model::Id>{*clip});
    CHECK(f.view->selection().clips().empty());
    f.exec("engine.stop", "{}");
    CHECK(f.errors.empty());
}

TEST_CASE("launcher: the scene and clip menus, their second menus and Rename open at the pointer") {
    LauncherFixture f;
    f.song();
    views::LauncherHeader& header = f.view->launcherHeader();
    views::LauncherPane& pane = f.view->launcherPane();
    // The popup holding `id` touches the pointer: its left edge at the
    // click, its top just below it or its bottom just above (never the
    // window's centre, where a right-click once put them).
    auto atPointer = [&](const char* id, ui::Point at) {
        f.root->frame(false);
        const ui::Node* content = f.root->find(id);
        INFO(std::string(id));
        REQUIRE(content);
        const ui::Rect b = content->bounds();
        INFO(id << " at " << b.x << "," << b.y << " " << b.w << "x" << b.h << ", pointer " << at.x
                << "," << at.y);
        CHECK(std::abs(b.x - at.x) <= 4);
        CHECK((std::abs(b.y - at.y) <= 6 || std::abs(b.bottom() - at.y) <= 6));
    };
    auto run = [&](const char* menu, std::size_t row) {
        const ui::Node* m = f.root->find(menu);
        REQUIRE(m);
        ui::menuItems(*m)[row].run();
    };
    // A scene's menu, its Colour… and Rename…, at a scene on the right.
    const ui::Rect last = header.sceneRect(2);
    const ui::Point scene{last.x + 30, last.y + last.h / 2};
    f.rightClick(scene);
    atPointer("launcher.scene.menu", scene);
    run("launcher.scene.menu", 1);
    atPointer("launcher.scene.color", scene);
    f.root->closePopups();
    f.rightClick(scene);
    run("launcher.scene.menu", 0);
    atPointer("launcher-name", scene);
    f.root->closePopups();
    // A clip's menu, its Colour…, Quantize… and Rename….
    const std::size_t drums = f.row("tr_1");
    // Intro's (the first column's) drum clip.
    const ui::Point clip = centre(views::LauncherPane::bodyRect(pane.cellRect(drums, 0)));
    f.rightClick(clip);
    atPointer("launcher.clip.menu", clip);
    run("launcher.clip.menu", 1);
    atPointer("launcher.clip.color", clip);
    f.root->closePopups();
    f.rightClick(clip);
    run("launcher.clip.menu", 5);
    atPointer("launcher.clip.quantize", clip);
    f.root->closePopups();
    f.rightClick(clip);
    run("launcher.clip.menu", 0);
    atPointer("launcher-name", clip);
    f.root->closePopups();
    CHECK(f.errors.empty());
}

TEST_CASE("launcher: Stop all, Arrangement and Capture share one row; narrow, they are glyphs") {
    LauncherFixture f;
    f.song();
    views::LauncherHeader& header = f.view->launcherHeader();
    auto apart = [](const ui::Rect& a, const ui::Rect& b) {
        return a.right() <= b.x || b.right() <= a.x || a.bottom() <= b.y || b.bottom() <= a.y;
    };
    std::vector<float> widths{views::LauncherColumns::kMinWidth, 180, 200, 233, 234, 260, 400};
    bool sawGlyphs = false, sawWords = false;
    for (const float width : widths) {
        f.view->setLauncherWidth(width);
        f.sync();
        f.root->damageAll();
        f.root->frame(false);
        const ui::Rect b = header.bounds();
        const ui::Rect stop = header.stopRect(), arr = header.arrangementRect(),
                       cap = header.captureRect();
        INFO("width " << width);
        // One row, inside the header and above the scene names, apart.
        CHECK(stop.y == arr.y);
        CHECK(arr.y == cap.y);
        for (const ui::Rect& r : {stop, arr, cap}) {
            CHECK(r.x >= b.x);
            CHECK(r.right() <= b.right());
            CHECK(r.bottom() <= header.scenesRow().y);
        }
        CHECK(apart(stop, arr));
        CHECK(apart(arr, cap));
        CHECK(apart(stop, cap));
        CHECK(header.stats.glyphCells == header.glyphCells());
        if (header.glyphCells()) {
            sawGlyphs = true;
            CHECK(stop.w == views::LauncherHeader::kGlyphCell);
            CHECK(cap.w == views::LauncherHeader::kGlyphCell);
        } else {
            sawWords = true;
        }
        // Each says its name where the pointer rests, words or glyph.
        CHECK(header.hintAt({stop.x + stop.w / 2, stop.y + stop.h / 2}).name == "Stop all");
        CHECK(header.hintAt({arr.x + arr.w / 2, arr.y + arr.h / 2}).name == "Arrangement");
        CHECK(header.hintAt({cap.x + cap.w / 2, cap.y + cap.h / 2}).name == "Capture");
        if (width == views::LauncherColumns::kMinWidth) f.golden("launcher-header-glyphs.png");
        if (width == 260) f.snapshot("launcher-header-words.png");
    }
    CHECK(sawGlyphs);
    CHECK(sawWords);
    // A pane fitted to three scenes (the + cell and Arr after them) has the words.
    f.view->setLauncherWidth(0);
    f.sync();
    CHECK(f.view->launcherWidth() >= 3 * views::LauncherColumns::kColumn);
    CHECK_FALSE(header.glyphCells());
    // The glyph cells still press: Stop all and Capture at the narrowest.
    f.view->setLauncherWidth(views::LauncherColumns::kMinWidth);
    f.sync();
    f.ran.clear();
    const ui::Rect stop = header.stopRect();
    f.click({stop.x + stop.w / 2, stop.y + stop.h / 2});
    CHECK(f.ran == std::vector<std::string>{"launch.stop"});
}

TEST_CASE("launcher: refusals name clips, tracks and scenes, never their ids") {
    LauncherFixture f;
    f.song();
    // An unnamed scene and clip: Scene 4 (its place), Keys's clip in Scene 4.
    f.exec("scene.add", "{}");
    f.exec("clip.add", R"({"track":"tr_3","scene":"sc_4","notation":"1: C4:w"})");
    const model::Session& s = f.app->head();
    CHECK(views::objectNames(s, "cl_3 is already in tr_2's sc_2") ==
          "Root is already in Bass's Verse");
    CHECK(views::objectNames(s, "sc_4 is empty") == "Scene 4 is empty");
    CHECK(views::objectNames(s, "cl_4 can't play") == "Keys's clip in Scene 4 can't play");
    CHECK(views::objectNames(s, "sc_9 and cl_9 and tr_9") ==
          "a removed scene and a removed clip and a removed track");
    // Only whole ids: part of a word, or a prefix with no number, stays.
    CHECK(views::objectNames(s, "disc_3, tr_2x, sc_ and (tr_1)") ==
          "disc_3, tr_2x, sc_ and (Drums)");
    // A message that gives the name and the id says the name once (freeze.cpp's
    // "Bass (tr_2) is frozen"); another name stays.
    CHECK(views::objectNames(s, "Bass (tr_2) is frozen") == "Bass is frozen");
    CHECK(views::objectNames(s, "Old (tr_2) is frozen") == "Old (Bass) is frozen");
    // Only a whole name collapses: a longer name that ends in the id's is
    // another name, and keeps both.
    CHECK(views::objectNames(s, "Sub Bass (tr_2) is frozen") == "Sub Bass (Bass) is frozen");
    CHECK(views::objectNames(s, "SubBass (tr_2)") == "SubBass (Bass)");
    // Joined by a hyphen, dot or slash: another, longer name.
    CHECK(views::objectNames(s, "Sub-Bass (tr_2) is frozen") == "Sub-Bass (Bass) is frozen");
    CHECK(views::objectNames(s, "Sub.Bass (tr_2)") == "Sub.Bass (Bass)");
    CHECK(views::objectNames(s, "Sub/Bass (tr_2)") == "Sub/Bass (Bass)");
    CHECK(views::objectNames(s, "frozen: Bass (tr_2)") == "frozen: Bass");
    CHECK(views::objectNames(s, "\"Bass (tr_2)\"") == "\"Bass\"");
    CHECK(views::objectNames(s, "track Bass (tr_2): kept") == "track Bass: kept");
    CHECK(views::objectNames(s, "Drums (tr_1), Bass (tr_2)") == "Drums, Bass");
    // The Error form: the message, the hint and each listed error; the code
    // and path stay as the command gave them.
    Error e("clip.occupied", "cl_3 is in sc_2", "/clip", "move cl_3 out of tr_2 first");
    e.details.push_back(Error("x", "sc_1 has none", "/scene", "add one to sc_1"));
    const Error named = views::objectNames(s, e);
    CHECK(named.code == "clip.occupied");
    CHECK(named.path == "/clip");
    CHECK(named.message == "Root is in Verse");
    CHECK(named.hint == "move Root out of Bass first");
    REQUIRE(named.details.size() == 1);
    CHECK(named.details[0].message == "Intro has none");
    CHECK(named.details[0].hint == "add one to Intro");
    // Through the pane: Insert at end of an empty scene names it.
    views::LauncherHeader& header = f.view->launcherHeader();
    f.rightClick({header.sceneRect(2).x + 40, header.sceneRect(2).y + 8});
    ui::Node* menu = f.root->find("launcher.scene.menu");
    REQUIRE(menu);
    std::function<void()> insertAtEnd;
    for (const auto& item : ui::menuItems(*menu))
        if (item.label == "Insert at end") insertAtEnd = item.run;
    f.root->closePopups();
    REQUIRE(insertAtEnd);
    insertAtEnd();
    f.sync();
    REQUIRE(f.errors.size() == 1);
    CHECK(f.errors[0].code == "scene.empty");
    CHECK(f.errors[0].message.find("sc_") == std::string::npos);
    CHECK(f.errors[0].message.find("Chorus") != std::string::npos);
    // Items, takes, envelopes and sections too. An unnamed MIDI item on Keys
    // at bar 5: its track and bar; its take, as its item.
    const json::Value made =
        f.exec("item.add", R"({"track":"tr_3","position":16,"length":4,"notation":"1: C4:w"})");
    const model::Id item = *model::Id::parse(made.find("item")->asString());
    const model::Item* it = f.app->head().items.find(item);
    REQUIRE(it);
    REQUIRE(it->activeTake);
    const model::Session& now = f.app->head();
    CHECK(views::objectNames(now, item.str() + " is in the way") ==
          "Keys's item at bar 5 is in the way");
    CHECK(views::objectNames(now, it->activeTake->str() + " is warped") ==
          "Keys's item at bar 5 is warped");
    {  // Another unnamed item in bar 5: each says its beat.
        const json::Value other = f.exec(
            "item.add", R"({"track":"tr_3","position":18,"length":1,"notation":"1: E4:q r:*"})");
        const model::Session& two = f.app->head();
        CHECK(views::objectNames(two, item.str()) == "Keys's item at bar 5, beat 1");
        CHECK(views::objectNames(two, other.find("item")->asString()) ==
              "Keys's item at bar 5, beat 3");
        f.exec("history.undo", "{}");
        CHECK(views::objectNames(f.app->head(), item.str()) == "Keys's item at bar 5");
    }
    const json::Value env = f.exec("env.add", R"({"track":"tr_2","param":"volume"})");
    CHECK(
        views::objectNames(f.app->head(), env.find("env")->asString() + " has automation items") ==
        "Bass's volume automation has automation items");
    f.exec("region.add", R"({"start":8,"end":16})");
    f.exec("region.add", R"({"start":16,"end":20,"name":"Bridge"})");
    std::vector<std::string> regions;
    for (const auto& entry : f.app->head().regions) regions.push_back(entry.id.str());
    REQUIRE(regions.size() == 2);
    CHECK(views::objectNames(f.app->head(), regions[0] + " and " + regions[1]) ==
          "the section at bar 3 and Bridge");
    CHECK(views::objectNames(f.app->head(), "it_99, tk_99, en_99, rg_99") ==
          "a removed item, a removed take, a removed envelope, a removed section");
    // The other kinds the GUI refers to: a marker, a meter change and a send
    // without names of their own, a group; any whole id of a known kind.
    f.exec("marker.add", R"({"pos":8})");
    f.exec("timesig.set", R"({"bar":9,"meter":"3/4"})");
    f.exec("route.add", R"({"from":"tr_1","to":"tr_4"})");
    f.exec("group.add", R"({"name":"Rhythm","members":["tr_1","tr_2"]})");
    auto last = [](const auto& map) {
        std::string id;
        for (const auto& entry : map) id = entry.id.str();
        return id;
    };
    const model::Session& more = f.app->head();
    CHECK(views::objectNames(more, last(more.markers)) == "the marker at bar 3");
    CHECK(views::objectNames(more, last(more.meters)) == "the meter change at bar 9");
    CHECK(views::objectNames(more, last(more.routes)) == "the send from Drums to Verb");
    CHECK(views::objectNames(more, last(more.groups)) == "Rhythm");
    CHECK(views::objectNames(more, "fx_99 and mo_99") == "a removed plug-in and a removed module");
    // Not an id: an unknown prefix, upper case, or no digits.
    CHECK(views::objectNames(more, "zz_3, TR_1 and tr_x") == "zz_3, TR_1 and tr_x");
    {  // Unnamed groups by their place, as tracks.
        const std::string first = last(f.app->head().groups);
        f.exec("group.add", R"({"name":"Pads"})");
        const std::string second = last(f.app->head().groups);
        f.exec("group.set", R"({"group":")" + first + R"(","name":""})");
        f.exec("group.set", R"({"group":")" + second + R"(","name":""})");
        const model::Session& unnamed = f.app->head();
        CHECK(views::objectNames(unnamed, first + " and " + second) == "Group 1 and Group 2");
        for (int i = 0; i < 3; ++i) f.exec("history.undo", "{}");
        CHECK(views::objectNames(f.app->head(), first) == "Rhythm");
    }
    // An unnamed item draws no name on its lane, never its id.
    f.root->damageAll();
    f.root->frame(false);
    const auto& labels = f.view->lanes().stats().labels;
    CHECK(std::find(labels.begin(), labels.end(), std::string()) != labels.end());
    for (const std::string& label : labels) CHECK(label.find("it_") == std::string::npos);
    // The header draws what refusals say: an unnamed scene as "Scene 4".
    f.root->damageAll();
    f.root->frame(false);
    CHECK(header.stats.names == std::vector<std::string>{"Intro", "Verse", "Chorus", "Scene 4"});
    // An unnamed clip's cell draws no name (its row and column say it),
    // never an id: the song's three named clips, then Scene 4's empty name.
    CHECK(f.view->launcherPane().stats.names ==
          std::vector<std::string>{"Kit A", "Kit B", "Root", ""});
    // Insert at playhead over that item: scene.insert.occupied names it.
    f.errors.clear();
    f.view->setPlayhead(f.app->head().timeMap->secondsAt(16));  // bar 5
    f.rightClick({header.sceneRect(2).x + 40, header.sceneRect(2).y + 8});
    menu = f.root->find("launcher.scene.menu");
    REQUIRE(menu);
    std::function<void()> atPlayhead;
    for (const auto& row : ui::menuItems(*menu))
        if (row.label == "Insert at playhead") atPlayhead = row.run;
    f.root->closePopups();
    REQUIRE(atPlayhead);
    f.exec("clip.add", R"({"track":"tr_3","scene":"sc_3","notation":"1: C4:w"})");
    atPlayhead();
    f.sync();
    REQUIRE(f.errors.size() == 1);
    CHECK(f.errors[0].code == "scene.insert.occupied");
    CHECK(f.errors[0].message.find("Keys's item at bar 5") != std::string::npos);
    for (const char* prefix : {"it_", "tr_", "sc_", "cl_", "tk_"})
        CHECK(f.errors[0].message.find(prefix) == std::string::npos);
}

// The lanes' drawn labels are this paint's, also when the GL layers failed
// (paintGl, which resets the stats, then draws nothing).
TEST_CASE("lanes: the drawn labels are each paint's own when the GL layers failed") {
    LauncherFixture f;
    f.song();
    f.exec("item.add", R"({"track":"tr_3","position":0,"length":4,"notation":"1: C4:w"})");
    f.exec("item.add", R"({"track":"tr_2","position":4,"length":4,"notation":"1: C2:w"})");
    f.root->damageAll();
    f.root->frame(false);
    const std::size_t drawn = f.view->lanes().stats().labels.size();
    REQUIRE(drawn > 0);
    f.view->lanes().failGlForTests();
    for (int i = 0; i < 3; ++i) {
        f.root->damageAll();
        f.root->frame(false);
        CHECK(f.view->lanes().stats().labels.size() == drawn);
    }
}

TEST_CASE(
    "launcher: the Capture cell is lit by an agent's capture; a click ends it on the quantize and "
    "commits it") {
    LauncherFixture f;
    f.song();
    views::LauncherHeader& header = f.view->launcherHeader();
    gui::CaptureControl capture(*f.app, *f.dispatcher);
    views::LauncherCallbacks callbacks = f.view->launcherCallbacks();
    callbacks.capture = [&](bool on) { REQUIRE(capture.set(on)); };
    f.view->setLauncherCallbacks(callbacks);
    auto show = [&] {  // as the shell does once a pass
        capture.service();
        f.view->setCaptureArmed(capture.lit());
        f.sync();
    };
    f.startPlayback();
    show();
    CHECK_FALSE(header.stats.captureLit);
    // Another caller arms it: the cell lights, though the toggle did not.
    f.exec("launch.capture", R"({"on":true})");
    show();
    CHECK_FALSE(capture.armed());
    CHECK(capture.lit());
    CHECK(header.stats.captureLit);
    f.hear("cl_1", "tr_1", "Kit A", show);
    // A click on the lit cell ends that capture on the next launch quantize
    // boundary, as the toggle's own; the cell stays lit until it is heard,
    // then the app commits it.
    const std::uint64_t before = f.app->head().version;
    f.click(centre(header.captureRect()));
    show();
    CHECK(capture.ending());
    CHECK(capture.lit());
    CHECK(header.stats.captureLit);
    CHECK(f.app->head().version == before);
    const auto pending = f.app->engine()->launchCapture();
    REQUIRE(pending);
    REQUIRE(pending->endsBeat);
    REQUIRE(f.runUntil([&] { return !f.app->launchCapturing(); }, *pending->endsBeat,
                       "the capture's end", show));
    show();
    CHECK_FALSE(f.app->launchCapturing());
    CHECK_FALSE(capture.lit());
    CHECK_FALSE(header.stats.captureLit);
    CHECK(f.app->head().version == before + 1);
    CHECK(f.laidOn("tr_1"));
    f.exec("engine.stop", "{}");
    CHECK(f.errors.empty());
}

namespace {

// The pane against the engine: the clips drawn dimmed and the scenes whose ▶
// is dimmed are exactly those a press would be refused for now
// (EngineApp::launchRefusal, sceneLaunchRefusal), each clip by the code the
// view holds. The refused clips' ids.
std::set<model::Id> agreeWithEngine(LauncherFixture& f, const char* when) {
    INFO(when);
    f.sync();
    f.root->damageAll();
    f.root->frame(false);
    const views::LauncherPane& pane = f.view->launcherPane();
    const views::LauncherHeader& header = f.view->launcherHeader();
    const views::LaunchRefusals& held = f.view->launchRefusals();
    std::set<model::Id> clips, scenes;
    const auto refusals = f.app->launchRefusals();
    for (const auto& [id, refused] : refusals.clips) {
        clips.insert(id);
        const auto it = held.clips.find(id);
        INFO(id.str() << " " << refused.code);
        CHECK((it != held.clips.end() && it->second == refused.code));
    }
    for (const auto& [id, refused] : refusals.scenes) scenes.insert(id);
    CHECK(std::set<model::Id>(pane.stats.refusedClips.begin(), pane.stats.refusedClips.end()) ==
          clips);
    CHECK(pane.stats.refused == static_cast<int>(clips.size()));
    CHECK(std::set<model::Id>(header.stats.refusedScenes.begin(),
                              header.stats.refusedScenes.end()) == scenes);
    CHECK(header.stats.refused == static_cast<int>(scenes.size()));
    return clips;
}

}  // namespace

TEST_CASE("launcher: the pane dims what a press would be refused for, as the engine answers") {
    // The pane keeps no copy of the engine's rule: it asks
    // EngineApp::launchRefusal and sceneLaunchRefusal, again whenever
    // launchRefusalGeneration moves. Audio clips launch under a pitch-keeping
    // playrate, one read through a take chain (here a take envelope) too. A
    // frozen track's clips are refused (track.frozen), engine or not; a scene
    // left with nothing to play answers launch.scene.
    LauncherFixture f;
    f.song();
    using model::Id;
    const auto id = [](const char* text) { return *Id::parse(text); };
    // Keys: a plain audio clip in Chorus, and one with a take envelope in Intro.
    const Id pad = id(addAudioClip(f, "tr_3", "sc_3", writeTone(f, "pad.wav", 0.25f)).c_str());
    const Id chained =
        id(addAudioClip(f, "tr_3", "sc_1", writeTone(f, "chained.wav", 0.5f)).c_str());
    auto env = json::Value::object(
        {{"take", f.app->head().clips.find(chained)->activeTake->str()}, {"param", "volume"}});
    env["points"] =
        json::parse(R"([{"seconds":0,"value":0},{"seconds":1,"value":"-6 dB"}])").value();
    f.exec("env.add", *json::write(env));
    views::LauncherPane& pane = f.view->launcherPane();
    views::LauncherHeader& header = f.view->launcherHeader();
    // No engine: nothing is refused for the clip itself (a press answers
    // engine.stopped, which is not shown).
    CHECK(agreeWithEngine(f, "stopped").empty());
    f.exec("engine.start", R"({"backend":"dummy"})");
    CHECK(agreeWithEngine(f, "running at 1").empty());
    // A rate that moves the pitch: every clip launches.
    f.exec("transport.playrate.set", R"({"rate":1.5})");
    CHECK(agreeWithEngine(f, "1.5 moving the pitch").empty());
    // Keeping the pitch: nothing dims, the take-envelope clip and its scene
    // included.
    f.exec("transport.playrate.set", R"({"rate":1.5,"preserve_pitch":true})");
    CHECK(agreeWithEngine(f, "1.5 keeping the pitch").empty());
    CHECK_FALSE(f.app->launchRefusals().clips.contains(pad));
    CHECK_FALSE(f.app->launchRefusals().clips.contains(chained));
    CHECK(header.stats.refusedScenes.empty());
    // At 1 with the pitch still kept, and with it off: whatever the plan
    // then answers, the pane says the same; off, nothing dims.
    f.exec("transport.playrate.set", R"({"rate":1.0,"preserve_pitch":true})");
    agreeWithEngine(f, "1 keeping the pitch");
    f.exec("transport.playrate.set", R"({"rate":1.0,"preserve_pitch":false})");
    CHECK(agreeWithEngine(f, "1, pitch not kept").empty());
    // A clip with new audio, just added: its load waits for the audio's
    // preparation, so until then a press answers launch.clip (wait for the
    // edit) and the pane dims it, and Outro's ▶ with it (Outro holds only
    // this clip); prepared and loaded, nothing is dimmed.
    f.exec("scene.add", R"({"name":"Outro"})");  // sc_4
    const Id fresh = id(addAudioClip(f, "tr_2", "sc_4", writeTone(f, "fresh.wav", 0.4f)).c_str());
    REQUIRE(f.app->preparingAudio());  // the load waits for it
    CHECK(agreeWithEngine(f, "a clip added, its audio preparing") == std::set<Id>{fresh});
    CHECK(f.view->launchRefusals().clips.at(fresh) == "launch.clip");
    CHECK(f.view->launchRefusals().scenes.at(id("sc_4")) == "launch.clip");
    // Prepared, then loaded on a later service (a load also waits while a
    // rate change is in flight, as the one above may be).
    for (int i = 0; f.app->preparingAudio() || f.app->launchRefusals().clips.contains(fresh); ++i) {
        REQUIRE(i < 100'000);  // a hang guard, not a timing check
        f.app->tick();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    {
        const std::set<Id> loaded = agreeWithEngine(f, "the added clip prepared and loaded");
        std::string held;
        for (const auto& [clip, code] : f.view->launchRefusals().clips)
            held += clip.str() + " " + code + "; ";
        for (const auto& [scene, code] : f.view->launchRefusals().scenes)
            held += scene.str() + " " + code + "; ";
        INFO("refused: " << held);
        CHECK(loaded.empty());
    }
    // Freezing needs an item on the track: Bass gets an audio one.
    {
        auto item = json::Value::object(
            {{"track", "tr_2"}, {"bar", 1}, {"audio_file", writeTone(f, "bass.wav", 0.3f)}});
        f.exec("item.add", *json::write(item));
    }
    // Freezing Bass: its clips are refused from the edit on, before its print
    // plays; Outro has nothing left to play (launch.scene), Verse still
    // launches Kit B.
    f.exec("transport.stop", "{}");
    const std::uint64_t plans = f.app->engine()->planGeneration();
    f.exec("track.freeze", R"({"track":"tr_2"})");
    CHECK(agreeWithEngine(f, "frozen, before its print") == std::set<Id>{id("cl_3"), fresh});
    CHECK(f.view->launchRefusals().clips.at(fresh) == "track.frozen");
    CHECK(header.stats.refusedScenes == std::vector<Id>{id("sc_4")});
    CHECK(f.view->launchRefusals().scenes.at(id("sc_4")) == "launch.scene");
    f.golden("launcher-refused-dark.png");
    f.click(centre(views::LauncherPane::playZone(pane.cellRect(f.row("tr_2"), 1))));
    REQUIRE(f.errors.size() == 1);
    CHECK(f.errors.back().code == "track.frozen");
    // Outro's dimmed ▶ still asks, and launch.scene's refusal reaches the
    // status line.
    const ui::Rect outro = header.sceneRect(3);
    f.click({outro.x + 8, outro.y + outro.h / 2});
    REQUIRE(f.errors.size() == 2);
    CHECK(f.errors.back().code == "launch.scene");
    // Once the print's plan is published the answers are the same.
    const auto start = std::chrono::steady_clock::now();
    while (f.app->engine()->planGeneration() == plans &&
           std::chrono::steady_clock::now() - start < std::chrono::minutes(2)) {
        f.app->tick();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHECK(f.app->engine()->planGeneration() != plans);  // a hang guard, not a timing check
    CHECK(agreeWithEngine(f, "frozen, its print published") == std::set<Id>{id("cl_3"), fresh});
    // (A frozen track locks timing: the playrate cannot change now.)
    f.snapshot("launcher-refusals-frozen.png");
    // Stopped: a frozen track's clips are still refused (launch.clip checks
    // the freeze before the engine); no scene is (launch.scene asks for the
    // engine first), and the take-envelope clip is not.
    f.exec("engine.stop", "{}");
    CHECK(agreeWithEngine(f, "stopped, Bass frozen") == std::set<Id>{id("cl_3"), fresh});
    CHECK(header.stats.refused == 0);
}

TEST_CASE("launcher: every refusal code dims its clip as a muted one; the set comes from the app") {
    // The views do not see the engine: whatever the app sets is drawn, each
    // code the same way (no text, no mark of its own).
    LauncherFixture f;
    f.song();
    using model::Id;
    const auto id = [](const char* text) { return *Id::parse(text); };
    views::LaunchRefusals refusals;
    refusals.clips = {
        {id("cl_1"), "launch.clip"}, {id("cl_2"), "track.frozen"}, {id("cl_3"), "launch.clip"}};
    refusals.scenes = {{id("sc_2"), "launch.clip"}};
    f.view->setLaunchRefusals(refusals);
    f.root->damageAll();
    f.root->frame(false);
    views::LauncherPane& pane = f.view->launcherPane();
    views::LauncherHeader& header = f.view->launcherHeader();
    CHECK(pane.stats.refusedClips == std::vector<Id>{id("cl_1"), id("cl_2"), id("cl_3")});
    CHECK(header.stats.refusedScenes == std::vector<Id>{id("sc_2")});
    // The clips draw no more than they did: names and key marks unchanged.
    CHECK(pane.stats.names == std::vector<std::string>{"Kit A", "Kit B", "Root"});
    f.view->setLaunchRefusals({});
    f.root->damageAll();
    f.root->frame(false);
    CHECK(pane.stats.refused == 0);
    CHECK(header.stats.refused == 0);
}

TEST_CASE(
    "launcher: an audio clip's cell draws its fades where there is room; a MIDI clip's none") {
    LauncherFixture f;
    f.song();
    audio::AudioData tone;
    tone.sampleRate = 48000;
    tone.channels.assign(1, std::vector<float>(96000));
    for (std::size_t i = 0; i < tone.channels[0].size(); ++i)
        tone.channels[0][i] = 0.6f * static_cast<float>(std::sin(static_cast<double>(i) * 0.03));
    const auto wav = f.dir / "pad.wav";
    REQUIRE(audio::writeWav(wav, tone));
    auto add =
        json::Value::object({{"track", "tr_3"}, {"scene", "sc_3"}, {"audio_file", wav.string()}});
    const std::string pad = f.exec("clip.add", *json::write(add))["clip"].asString();
    f.exec("clip.set", R"({"clip":")" + pad + R"(","name":"Pad"})");
    views::LauncherPane& pane = f.view->launcherPane();
    // Frames until the waveform's peaks are in (a deadline: the worker can be slow).
    auto draw = [&] {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        do {
            f.root->damageAll();
            f.root->frame(false);
            if (pane.stats.pending == 0) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        } while (std::chrono::steady_clock::now() < deadline);
        FAIL("peaks never became ready");
    };
    draw();
    CHECK(pane.stats.fades == 0);  // none yet; the MIDI clips have none
    f.exec("clip.set",
           R"({"clip":")" + pad + R"(","fade_in":0.5,"fade_out":0.75,"fade_out_shape":"cos"})");
    draw();
    CHECK(pane.stats.columns > 0);
    CHECK(pane.stats.fades == 2);
    f.golden("launcher-fades-dark.png");
    // One fade, one curve.
    f.exec("clip.set", R"({"clip":")" + pad + R"(","fade_out":0})");
    draw();
    CHECK(pane.stats.fades == 1);
    // A fade under 2 units wide is not drawn (a 2 s period across one cell).
    f.exec("clip.set", R"({"clip":")" + pad + R"(","fade_in":0.04})");
    draw();
    CHECK(pane.stats.fades == 0);
    f.exec("clip.set", R"({"clip":")" + pad + R"(","fade_in":0.5})");
    draw();
    CHECK(pane.stats.fades == 1);
    // A body too low for them shows none.
    f.view->trackLayout().setTrackHeight(*model::Id::parse("tr_3"), 26);
    f.sync();
    draw();
    REQUIRE(views::LauncherPane::bodyRect(pane.cellRect(f.row("tr_3"), 2)).h <
            views::LauncherPane::kFadeRoom);
    CHECK(pane.stats.fades == 0);
    CHECK(f.errors.empty());
}

TEST_CASE("launcher: an audio clip's menu has the audio edits, of every clip selected with it") {
    LauncherFixture f;
    f.song();
    audio::AudioData tone;
    tone.sampleRate = 48000;
    tone.channels.assign(1, std::vector<float>(96000, .5f));
    const auto wav = f.dir / "pad.wav";
    REQUIRE(audio::writeWav(wav, tone));
    std::vector<model::Id> pads;
    for (const char* track : {"tr_2", "tr_3"}) {
        auto add = json::Value::object(
            {{"track", track}, {"scene", "sc_3"}, {"audio_file", wav.string()}});
        pads.push_back(*model::Id::parse(f.exec("clip.add", *json::write(add))["clip"].asString()));
    }
    std::vector<std::pair<std::vector<model::Id>, std::string>> asked;
    f.view->gestures().installOverlay(*f.root);
    f.view->gestures().onAudioEdit = [&](const auto& clips, const std::string& operation, double) {
        asked.emplace_back(clips, operation);
    };
    f.view->gestures().run = [&](const std::string&, const std::vector<views::EditStep>& steps) {
        return Result<json::Value>(f.exec(steps.at(0).command, *json::write(steps[0].args)));
    };
    f.view->selectClips(pads);
    f.sync();
    views::LauncherPane& pane = f.view->launcherPane();
    const auto run = [&](const char* menu, const char* label) {
        const auto rows = ui::menuItems(*f.root->find(menu));
        const auto found = std::ranges::find(rows, label, &ui::MenuItem::label);
        REQUIRE(found != rows.end());
        const ui::MenuItem row = *found;  // the rows go with the menu
        f.root->closePopups();
        if (row.enabled) row.run();
        return row.enabled;
    };
    const auto open = [&](const char* track, std::size_t scene) {
        f.rightClick(centre(views::LauncherPane::bodyRect(pane.cellRect(f.row(track), scene))));
    };
    open("tr_3", 2);
    gui::test::snapshot(*f.root, "launcher-audio-clip-menu.png");
    CHECK_FALSE(run("launcher.clip.menu", "Remove warping"));  // nothing to remove
    open("tr_3", 2);
    CHECK(run("launcher.clip.menu", "Quantize audio…"));
    CHECK(run("item.quantize.menu", "1/8"));
    CHECK(f.view->gestures().audioGrid == .5);
    REQUIRE(asked.size() == 1);
    CHECK(asked[0] == std::pair{pads, std::string("warp")});
    // One that isn't selected is taken alone.
    f.view->selectClips({pads[0]});
    open("tr_3", 2);
    CHECK(run("launcher.clip.menu", "Detect hits"));
    CHECK(asked.back() == std::pair{std::vector{pads[1]}, std::string("detect")});
    // Both play one file; with another they can be one recording.
    f.view->selectClips(pads);
    open("tr_3", 2);
    CHECK_FALSE(run("launcher.clip.menu", "Recorded together"));
    tone.channels[0].assign(96000, .25f);
    const auto other = f.dir / "other.wav";
    REQUIRE(audio::writeWav(other, tone));
    auto add =
        json::Value::object({{"track", "tr_1"}, {"scene", "sc_3"}, {"audio_file", other.string()}});
    pads.push_back(*model::Id::parse(f.exec("clip.add", *json::write(add))["clip"].asString()));
    f.view->selectClips(pads);
    f.sync();
    const auto linked = [&] {
        return std::ranges::count_if(f.app->head().media,
                                     [](const auto& e) { return !e.value->recording.empty(); });
    };
    for (const int files : {2, 0}) {
        open("tr_3", 2);
        CHECK(run("launcher.clip.menu", "Recorded together"));
        f.sync();
        CHECK(linked() == files);
    }
    CHECK(f.errors.empty());
}

// A fade longer than the period is accepted, and the cell shows only the share a
// pass reaches, as the engine plays it: an 8 s linear fade-in on a 2 s pass ends
// at gain 0.25, so at the pass's end the shade covers the top three quarters of
// the body. Overlapping fades are each drawn on their own.
TEST_CASE("launcher: a fade longer than its clip's period shows the share a pass reaches") {
    LauncherFixture f;
    f.song();
    audio::AudioData silence;  // no waveform: the shade alone changes the pixels
    silence.sampleRate = 48000;
    silence.channels.assign(1, std::vector<float>(96000, 0.0f));
    const auto wav = f.dir / "silence.wav";
    REQUIRE(audio::writeWav(wav, silence));
    auto add =
        json::Value::object({{"track", "tr_3"}, {"scene", "sc_3"}, {"audio_file", wav.string()}});
    const std::string pad = f.exec("clip.add", *json::write(add))["clip"].asString();
    views::LauncherPane& pane = f.view->launcherPane();
    auto frame = [&] {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        do {
            f.root->damageAll();
            f.root->frame(false);
            if (pane.stats.pending == 0) return f.root->readBack();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        } while (std::chrono::steady_clock::now() < deadline);
        FAIL("peaks never became ready");
        return gui::Image{};
    };
    const ui::Rect body = views::LauncherPane::bodyRect(pane.cellRect(f.row("tr_3"), 2));
    REQUIRE(body.h >= 20);
    // How far a pixel moved from the unfaded cell's (RGBA, summed).
    auto moved = [](const gui::Image& a, const gui::Image& b, float x, float y) {
        const auto i = (static_cast<std::size_t>(y) * static_cast<std::size_t>(a.width) +
                        static_cast<std::size_t>(x)) *
                       4;
        int d = 0;
        for (std::size_t c = 0; c < 4; ++c) d += std::abs(int(a.rgba[i + c]) - int(b.rgba[i + c]));
        return d;
    };
    const gui::Image plain = frame();
    const float high = body.y + body.h * 0.35f, low = body.y + body.h * 0.9f;
    // Fade-in: at the pass's end the gain is 0.25 (the curve a quarter up).
    f.exec("clip.set", R"({"clip":")" + pad + R"(","fade_in":8})");
    gui::Image faded = frame();
    CHECK(pane.stats.fades == 1);
    const float end = body.right() - 2;
    CHECK(moved(plain, faded, end, high) > 12);  // above the curve: shaded
    CHECK(moved(plain, faded, end, low) < 6);    // under it: as it was
    // Fade-out: it starts a pass at 0.25, the same at the pass's start.
    f.exec("clip.set", R"({"clip":")" + pad + R"(","fade_in":0,"fade_out":8})");
    faded = frame();
    CHECK(pane.stats.fades == 1);
    const float start = body.x + 2;
    CHECK(moved(plain, faded, start, high) > 12);
    CHECK(moved(plain, faded, start, low) < 6);
    // Overlapping fades, 1.5 s each on a 2 s pass: two curves, each on its own.
    f.exec("clip.set", R"({"clip":")" + pad + R"(","fade_in":1.5,"fade_out":1.5})");
    (void)frame();
    CHECK(pane.stats.fades == 2);
    CHECK(f.errors.empty());
}

TEST_CASE("launcher: copied clips paste from the selected cell, in their layout, one undo step") {
    LauncherFixture f;
    f.song();
    const model::Session* s = &f.app->head();
    std::vector<model::Id> channels;
    for (const views::TrackRow& row : f.view->trackLayout().rows())
        if (!row.lane() && row.type == model::StripType::Channel) channels.push_back(row.track);
    REQUIRE(texts(channels) == std::vector<std::string>{"tr_1", "tr_2", "tr_3"});
    // Kit B (Drums, Verse) and Root (Bass, Verse) pasted from Keys' Chorus... runs
    // past the last channel: refused, nothing changes.
    const std::vector<model::Id> both = ids({"cl_2", "cl_3"});
    auto refused = requireError(gui::pasteClips(*f.commands, both, cell("tr_3", "sc_3"), channels));
    CHECK(refused.code == "clip.paste");
    // From Drums' Chorus: Kit B there, Root under it.
    const std::uint64_t before = f.app->head().version;
    auto made = requireValue(gui::pasteClips(*f.commands, both, cell("tr_1", "sc_3"), channels));
    REQUIRE(made.size() == 2);
    s = &f.app->head();
    CHECK(s->version == before + 1);
    const auto kit =
        views::LauncherGrid(*s).clip(*model::Id::parse("tr_1"), *model::Id::parse("sc_3"));
    const auto root =
        views::LauncherGrid(*s).clip(*model::Id::parse("tr_2"), *model::Id::parse("sc_3"));
    REQUIRE(kit);
    REQUIRE(root);
    CHECK(*kit == made[0]);
    CHECK(s->clips.find(*kit)->name == "Kit B");
    CHECK(s->clips.find(*root)->name == "Root");
    // Onto an occupied cell: refused whole, one transaction rolled back.
    auto onto = gui::pasteClips(*f.commands, both, cell("tr_1", "sc_3"), channels);
    REQUIRE_FALSE(onto);
    CHECK(f.app->head().version == before + 1);
    // After a cut the paste moves them: Kit A from Intro to Keys' Intro.
    auto moved = requireValue(
        gui::pasteClips(*f.commands, ids({"cl_1"}), cell("tr_3", "sc_1"), channels, true));
    CHECK(texts(moved) == std::vector<std::string>{"cl_1"});
    CHECK(f.app->head().clips.find(*model::Id::parse("cl_1"))->track == model::Id::parse("tr_3"));
}

TEST_CASE("launcher: a cut pasted over its own cells moves front first") {
    LauncherFixture f;
    f.song();
    // Kit A (Drums, Intro) and Root (Bass, Verse), cut and pasted from Bass'
    // Verse: Kit A lands where Root is, so Root has to move first.
    const std::uint64_t before = f.app->head().version;
    auto moved =
        requireValue(gui::pasteClips(*f.commands, ids({"cl_1", "cl_3"}), cell("tr_2", "sc_2"),
                                     ids({"tr_1", "tr_2", "tr_3"}), true));
    CHECK(texts(moved) == std::vector<std::string>{"cl_1", "cl_3"});  // the clipboard's order
    const model::Session& s = f.app->head();
    CHECK(s.version == before + 1);
    CHECK(
        views::LauncherGrid(s).clip(*model::Id::parse("tr_2"), *model::Id::parse("sc_2"))->str() ==
        "cl_1");
    CHECK(
        views::LauncherGrid(s).clip(*model::Id::parse("tr_3"), *model::Id::parse("sc_3"))->str() ==
        "cl_3");
    CHECK_FALSE(views::LauncherGrid(s).clip(*model::Id::parse("tr_1"), *model::Id::parse("sc_1")));
}

TEST_CASE("launcher: the clip clipboard holds only for the project it was filled in") {
    LauncherFixture f;
    f.song();
    gui::ClipClipboard board;
    board.fill(ids({"cl_1"}), true, f.app->projectGeneration());
    CHECK(texts(board.in(f.app->projectGeneration())) == std::vector<std::string>{"cl_1"});
    CHECK(board.cut);
    // Another project with the same ids: cl_1 there is not the clip cut here,
    // so the clipboard empties and the paste refuses, moving nothing.
    f.exec("project.new", "{}");
    f.song();
    REQUIRE(f.app->head().clips.find(*model::Id::parse("cl_1")));
    const std::vector<model::Id> clips = board.in(f.app->projectGeneration());
    CHECK(clips.empty());
    CHECK_FALSE(board.cut);
    const std::uint64_t before = f.app->head().version;
    auto pasted = requireError(gui::pasteClips(*f.commands, clips, cell("tr_3", "sc_1"),
                                               ids({"tr_1", "tr_2", "tr_3"}), board.cut));
    CHECK(pasted.code == "clip.paste");
    CHECK(f.app->head().version == before);
    CHECK(f.app->head().clips.find(*model::Id::parse("cl_1"))->track == model::Id::parse("tr_1"));
}

TEST_CASE("launcher: a cell shows its clip's key, with a mark when the clip follows") {
    // Under the preview, kFollowMark before the key for Follow.
    LauncherFixture f;
    f.song();
    // Root (Bass, Verse) in D minor, following the key; a Keys clip in G
    // dorian as written; Kits A and B have no key.
    f.exec("clip.set", R"({"clip":"cl_3","context":"1: key D minor ~:w","follow":"key"})");
    f.exec("clip.add", R"({"track":"tr_3","scene":"sc_2","notation":"voice k; 1: D4:w",)"
                       R"("context":"1: key G dorian ~:w","name":"Modal"})");
    const views::LauncherPane& pane = f.view->launcherPane();
    std::map<std::string, std::string> keys;
    for (std::size_t i = 0; i < pane.stats.names.size(); ++i)
        keys[pane.stats.names[i]] = pane.stats.keys.at(i);
    CHECK(keys ==
          std::map<std::string, std::string>{{"Kit A", ""},
                                             {"Kit B", ""},
                                             {"Root", std::string(views::kFollowMark) + "Dm"},
                                             {"Modal", "G dor"}});
    // Following the chords marks it too; none takes the mark away.
    f.exec("clip.set", R"({"clip":"cl_3","follow":"chords"})");
    CHECK(views::clipKeyMark(*f.app->head().clips.find(*model::Id::parse("cl_3"))) ==
          std::string(views::kFollowMark) + "Dm");
    f.exec("clip.set", R"({"clip":"cl_3","follow":"none"})");
    CHECK(views::clipKeyMark(*f.app->head().clips.find(*model::Id::parse("cl_3"))) == "Dm");
    // Short names: minor "m", major bare, the minors' variants and the modes.
    f.exec("clip.set", R"({"clip":"cl_3","context":"1: key Eb harmonic_minor ~:w"})");
    CHECK(views::clipKeyMark(*f.app->head().clips.find(*model::Id::parse("cl_3"))) == "Eb hm");
    f.exec("clip.set", R"({"clip":"cl_3","context":"1: key F# major ~:w"})");
    CHECK(views::clipKeyMark(*f.app->head().clips.find(*model::Id::parse("cl_3"))) == "F#");
    f.snapshot("launcher-keys.png");
}

TEST_CASE("launcher: a fader drag asks for the refusals once a frame while shown, never hidden") {
    // A fader drag sends a coalesced track.set every frame, a new head version
    // each time, so the refusals' generation moves every frame. Shown, the pane
    // asks once per frame that moved it, no more, and each ask is one
    // EngineApp::launchRefusals call (every clip and scene in one pass);
    // hidden, it asks nothing during the drag and once when shown again.
    LauncherFixture f;
    f.song();
    std::size_t batches = 0;  // EngineApp::launchRefusals calls
    f.refusals = gui::RefusalWatch([&](const engine::EngineApp& app) {
        ++batches;
        return app.launchRefusals();
    });
    views::TcpCallbacks cb;
    cb.commit = [&](std::string_view command, json::Value args, std::string gesture) {
        cmd::Origin origin{cmd::Origin::Type::Ui, "gui", {}};
        origin.gesture = std::move(gesture);
        REQUIRE(f.dispatcher->execute({std::string(command), std::move(args), std::move(origin)}));
    };
    f.view->setTcpCallbacks(std::move(cb));
    f.exec("engine.start", R"({"backend":"dummy"})");
    const model::Id drums = *model::Id::parse("tr_1");
    // One drag of `moves` frames on Drums' fader; the frames in which the
    // head moved.
    auto drag = [&](int moves) {
        ui::Node* fader = f.view->tcpPanel().controlNode(drums, "fader");
        REQUIRE(fader);
        const ui::Rect fb = fader->bounds();
        const ui::Point at{fb.x + fb.w / 2, fb.y + fb.h / 2};
        std::size_t moved = 0;
        auto frame = [&](Pointer type, ui::Point p) {
            const std::uint64_t version = f.app->head().version;
            f.pointer(type, p);
            f.sync();
            moved += f.app->head().version != version;
        };
        frame(Pointer::Down, at);
        for (int i = 1; i <= moves; ++i)
            frame(Pointer::Move, {at.x - static_cast<float>(i) * 2, at.y});
        frame(Pointer::Up, {at.x - static_cast<float>(moves) * 2, at.y});
        return moved;
    };
    REQUIRE(f.view->launcherShown());
    f.sync();
    std::size_t before = f.refusals.asked();
    std::size_t batchesBefore = batches;
    REQUIRE(before >= 1);  // the watch asked on its first pass
    CHECK(batches == before);
    const double startDb = f.app->head().tracks.find(drums)->volumeDb;
    const std::size_t moved = drag(12);
    CHECK(f.app->head().tracks.find(drums)->volumeDb < startDb);  // the drag edited
    CHECK(moved >= 12);
    CHECK(f.refusals.asked() - before == moved);  // one ask per frame that moved the head
    CHECK(batches - batchesBefore == moved);      // each ask one batch call
    // Hidden: the same drag asks nothing; shown again, one ask, current.
    f.view->setLauncherShown(false);
    f.sync();
    REQUIRE_FALSE(f.view->launcherShown());
    before = f.refusals.asked();
    batchesBefore = batches;
    CHECK(drag(12) >= 12);
    CHECK(f.refusals.asked() == before);
    CHECK(batches == batchesBefore);
    f.view->setLauncherShown(true);
    f.sync();
    CHECK(f.refusals.asked() == before + 1);
    CHECK(batches == batchesBefore + 1);
    agreeWithEngine(f, "shown again after a hidden drag");
    CHECK(f.errors.empty());
    f.exec("engine.stop", "{}");
}

TEST_CASE(
    "launcher: a copy or a move that would loop a clip's modulation says so in the GUI's words") {
    // Onto the track a follower
    // modulating the clip's take FX hears, a copy goes ahead without the route
    // (modulation.not_copied, a note) and a move is refused
    // (modulation.cycle), each in the GUI's words through runLauncher.
    LauncherFixture f;
    f.song();
    REQUIRE(f.view->launcherShown());
    const model::Id clipId = *model::Id::parse("cl_3");
    const model::Clip& clip = *f.app->head().clips.find(clipId);
    const std::string take = clip.activeTake->str();
    // Drums, and a scene where its cell is empty.
    const model::Session at = f.app->head();
    std::string drums, scene;
    for (const auto& t : at.tracks)
        if (t.value->name == "Drums") drums = t.id.str();
    REQUIRE_FALSE(drums.empty());
    for (const auto& sc : at.scenes) {
        bool taken = false;
        for (const auto& c : at.clips)
            taken |= c.value->track.str() == drums && c.value->scene == sc.id;
        if (!taken) scene = sc.id.str();
    }
    REQUIRE_FALSE(scene.empty());
    const std::string fx =
        f.exec("fx.add", R"({"take":")" + take + R"(","plugin":"Hickory"})")["fx"].asString();
    const json::Value d = f.exec("fx.describe", R"({"fx":")" + fx + R"(","full":true})");
    std::string param;
    if (const json::Value* ps = d.find("params"); ps && ps->isObject())
        for (const auto& m : ps->asObject())
            if (const json::Value* mod = m.value.find("modulatable");
                param.empty() && mod && mod->asBool())
                param = m.key;
    if (param.empty()) {
        MESSAGE("skipped: Hickory has no modulatable parameter in this build");
        return;
    }
    // A follower listening to Drums: its rack hears Drums.
    (void)f.exec("modulate", R"({"target":{"fx":")" + fx + R"(","param":")" + param +
                                 R"("},"source":"follower","from":")" + drums + R"("})");
    const std::string home = drums;
    f.notices.clear();
    f.errors.clear();
    // A copy there: made, without the route, and the note says why.
    auto copied = f.view->runLauncher(
        "clip.duplicate",
        json::parse(R"({"clip":"cl_3","track":")" + home + R"(","scene":")" + scene + R"("})")
            .value());
    if (!copied) {
        MESSAGE("the copy was refused: " << copied.error().toString());
        FAIL("clip.duplicate onto the rack's track");
    }
    REQUIRE_FALSE(f.notices.empty());
    INFO(f.notices.back());
    CHECK(f.notices.back().find("was not copied") != std::string::npos);
    CHECK(f.notices.back().find("would loop") != std::string::npos);
    CHECK(f.notices.back().find("mr_") == std::string::npos);
    CHECK(f.notices.back().find("fx_") == std::string::npos);
    // A move there: refused, in the GUI's words, nothing changed.
    f.exec("history.undo", "{}");
    const auto version = f.app->head().version;
    auto moved = f.view->runLauncher("clip.move", json::parse(R"({"clip":"cl_3","track":")" + home +
                                                              R"(","scene":")" + scene + R"("})")
                                                      .value());
    CHECK_FALSE(moved);
    REQUIRE_FALSE(f.errors.empty());
    INFO(f.errors.back().message);
    CHECK(f.errors.back().code == "modulation.cycle");
    CHECK(f.errors.back().message.starts_with("Moving the clip there would loop its modulation"));
    CHECK(f.errors.back().hint.empty());
    CHECK(f.app->head().version == version);
    // Delete the clip's scene (the scene menu's Delete): the route goes with
    // the clip, named from the session before the delete (the layout's session
    // is the one before until the next frame, so this pins the naming, not
    // which session runLauncher reads).
    const model::Session prior = f.app->head();
    REQUIRE(prior.modulations.size() == 1);
    const std::string named = views::objectName(prior, prior.modulations.begin()->id);
    f.notices.clear();
    auto gone = json::Value::object({{"scene", prior.clips.find(clipId)->scene.str()}});
    REQUIRE(f.view->runLauncher("scene.remove", std::move(gone)));
    REQUIRE_FALSE(f.notices.empty());
    INFO(f.notices.back());
    CHECK(f.notices.back().find(named.substr(1) + " went with it.") != std::string::npos);
    CHECK(f.notices.back().find("A modulation route") == std::string::npos);
}

TEST_CASE("launcher: Stop all, Arrangement and Capture highlight under the pointer and pressed") {
    LauncherFixture f;
    f.song();
    views::LauncherHeader& header = f.view->launcherHeader();
    using Cell = views::LauncherHeader::Cell;
    // The colour drawn a little inside a cell's left edge, clear of its words
    // and glyph.
    auto face = [&](const ui::Rect& r) {
        f.root->frame(false);
        const gui::Image image = f.root->readBack();
        const float ratio = f.root->pixelRatio();
        const int x = static_cast<int>((r.x + 3) * ratio);
        const int y = static_cast<int>((r.y + r.h / 2) * ratio);
        REQUIRE(x < image.width);
        REQUIRE(y < image.height);
        const std::size_t i = (static_cast<std::size_t>(y) * image.width + x) * 4;
        return std::array<int, 3>{image.rgba[i], image.rgba[i + 1], image.rgba[i + 2]};
    };
    for (const bool light : {false, true}) {
        f.root->setTheme(light ? ui::Theme::light() : ui::Theme::dark());
        for (const float width : {views::LauncherColumns::kMinWidth, 260.0f}) {
            INFO((light ? "light" : "dark") << ", width " << width);
            f.view->setLauncherWidth(width);
            f.sync();
            f.root->damageAll();
            f.root->frame(false);
            CHECK(header.glyphCells() == (width == views::LauncherColumns::kMinWidth));
            const ui::Point away{header.bounds().right() - 4, header.stopRect().y + 2};
            REQUIRE(header.cellAt(away) == Cell::None);
            for (const auto& [cell, r, command] :
                 {std::tuple{Cell::Stop, header.stopRect(), "launch.stop"},
                  std::tuple{Cell::Arrangement, header.arrangementRect(), "launch.arrangement"},
                  std::tuple{Cell::Capture, header.captureRect(), ""}}) {
                INFO("cell " << static_cast<int>(cell));
                f.pointer(Pointer::Move, away);
                f.root->frame(false);
                CHECK(header.hotCell() == Cell::None);
                const auto idle = face(r);
                // Under the pointer: raised, and the move repaints it.
                f.pointer(Pointer::Move, f.centre(r));
                CHECK(f.root->wantsFrame());
                CHECK(header.hotCell() == cell);
                const auto hot = face(r);
                CHECK(header.stats.hot == cell);
                CHECK(hot != idle);
                // A move within the cell changes nothing and paints nothing.
                f.pointer(Pointer::Move, {f.centre(r).x + 1, f.centre(r).y});
                CHECK_FALSE(f.root->wantsFrame());
                // Pressed: the selection, until the release, wherever the pointer goes.
                f.ran.clear();
                f.pointer(Pointer::Down, f.centre(r));
                CHECK(f.root->wantsFrame());
                CHECK(header.pressedCell() == cell);
                const auto pressed = face(r);
                CHECK(header.stats.pressed == cell);
                CHECK(header.stats.hot == Cell::None);
                CHECK(pressed != hot);
                CHECK(pressed != idle);
                if (*command)
                    CHECK(f.ran == std::vector<std::string>{command});  // runs on the press
                f.pointer(Pointer::Move, away);
                CHECK(header.pressedCell() == cell);
                f.pointer(Pointer::Up, away);
                CHECK(f.root->wantsFrame());
                CHECK(header.pressedCell() == Cell::None);
                CHECK(header.hotCell() == Cell::None);
                CHECK(face(r) == idle);
                // Back under the pointer and released there: raised again.
                f.pointer(Pointer::Move, f.centre(r));
                f.pointer(Pointer::Down, f.centre(r));
                f.pointer(Pointer::Up, f.centre(r));
                CHECK(header.pressedCell() == Cell::None);
                CHECK(header.hotCell() == cell);
                CHECK(face(r) == hot);
                f.sync();
            }
            // Moving from one button straight onto the next repaints both.
            f.pointer(Pointer::Move, f.centre(header.stopRect()));
            f.root->frame(false);
            f.pointer(Pointer::Move, f.centre(header.arrangementRect()));
            CHECK(f.root->wantsFrame());
            CHECK(header.hotCell() == Cell::Arrangement);
            // Leaving the header for the ruler drops the highlight.
            const ui::Rect ruler = f.view->ruler().bounds();
            f.pointer(Pointer::Move, {ruler.x + 40, ruler.y + 10});
            CHECK(header.hotCell() == Cell::None);
        }
    }
    // Capture lit while armed keeps its wash over the hovered face.
    f.root->setTheme(ui::Theme::dark());
    f.view->setLauncherWidth(260);
    f.view->setCaptureArmed(true);
    f.sync();
    const ui::Rect cap = header.captureRect();
    f.pointer(Pointer::Move, {header.bounds().right() - 4, cap.y + 2});
    const auto litIdle = face(cap);
    CHECK(header.stats.captureLit);
    f.pointer(Pointer::Move, f.centre(cap));
    const auto litHot = face(cap);
    CHECK(header.stats.captureLit);
    CHECK(header.stats.hot == Cell::Capture);
    CHECK(litHot != litIdle);
    f.snapshot("launcher-header-capture-hot.png");
}
