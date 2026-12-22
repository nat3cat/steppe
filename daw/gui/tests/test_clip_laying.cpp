// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Clips and scenes laid on the timeline, items dropped into cells, and what is
// said about their keys.
#include <doctest/doctest.h>

#include <algorithm>
#include <fstream>
#include <functional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "arrange/clip_clipboard.h"
#include "arrange/launch_capture.h"
#include "gui_fixture.h"
#include "image_checks.h"
#include "launcher_fixture.h"
#include "settings/audio_device.h"
#include "shell/app_actions.h"
#include "shell/edit_runner.h"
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
using Pointer = ui::PointerEvent::Type;
using namespace supple::gui::test::launcher;

TEST_CASE("launcher: playing, held and queued cells, the Arr dots, a playing scene and dim lanes") {
    LauncherFixture f;
    f.song();
    views::LauncherPane& pane = f.view->launcherPane();
    const model::Id kit = *model::Id::parse("cl_1"), kitB = *model::Id::parse("cl_2");
    const model::Id root = *model::Id::parse("cl_3");
    const model::Id drums = *model::Id::parse("tr_1"), bass = *model::Id::parse("tr_2");
    // Nothing plays: every channel follows the arrangement.
    CHECK(pane.stats.arrLit == 3);
    CHECK(pane.stats.playing == 0);
    // Drums play Kit A with Kit B queued; the bass holds its ended once clip.
    views::LaunchViews state;
    state[drums] = {views::LaunchView::Plays::Clip, kit, 1.0, views::LaunchView::Queued::Clip,
                    kitB};
    state[bass] = {views::LaunchView::Plays::Held, root, std::nullopt,
                   views::LaunchView::Queued::None, std::nullopt};
    f.view->setLaunchState(state);
    f.sync();
    CHECK(pane.stats.playing == 1);
    CHECK(pane.stats.held == 1);
    CHECK(pane.stats.queued == 1);
    CHECK(pane.stats.arrLit == 1);  // Keys alone follows the arrangement
    CHECK(f.view->trackLayout().heldTracks == std::set<model::Id>{drums, bass});
    // Verse plays when every one of its clips does.
    const model::Id verse = *model::Id::parse("sc_2");
    CHECK_FALSE(views::LauncherGrid(f.app->head()).scenePlaying(state, verse));
    state[drums] = {views::LaunchView::Plays::Clip, kitB, 0.0, views::LaunchView::Queued::None,
                    std::nullopt};
    state[bass].plays = views::LaunchView::Plays::Clip;
    f.view->setLaunchState(state);
    f.sync();
    CHECK(views::LauncherGrid(f.app->head()).scenePlaying(state, verse));
    f.snapshot("launcher-playing.png");
    f.view->setLaunchState({});
    f.sync();
    CHECK(f.view->trackLayout().heldTracks.empty());
    CHECK(pane.stats.arrLit == 3);
}

TEST_CASE(
    "launcher: a clip drags onto the timeline as an item; an item into an empty cell as a clip") {
    LauncherFixture f;
    f.song();
    views::LauncherPane& pane = f.view->launcherPane();
    const std::size_t drums = f.row("tr_1"), keys = f.row("tr_3");
    const model::Id keysTrack = *model::Id::parse("tr_3");
    auto beatX = [&](double beat) { return f.view->xAt(f.app->head().timeMap->secondsAt(beat)); };
    // Kit A onto the Keys' lane at beat 4: a ghost while held, an item on drop.
    const ui::Point from = centre(views::LauncherPane::bodyRect(pane.cellRect(drums, 0)));
    const ui::Rect lane = f.view->rowRect(keys);
    const ui::Point to{beatX(4.0) + 1, lane.y + lane.h / 2};
    REQUIRE(f.view->lanesRect().contains(to));
    f.pointer(Pointer::Down, from);
    f.pointer(Pointer::Move, {from.x + 12, from.y});
    f.pointer(Pointer::Move, to);
    const auto& ghost = f.view->gestures().clipGhost();
    REQUIRE(ghost);
    CHECK(ghost->track == keysTrack);
    CHECK(ghost->start == doctest::Approx(4));
    const double length = f.app->head().clips.find(*model::Id::parse("cl_1"))->length;
    CHECK(ghost->end == doctest::Approx(4 + length));
    f.pointer(Pointer::Up, to);
    f.sync();
    CHECK_FALSE(f.view->gestures().clipGhost());
    CHECK(f.ran == std::vector<std::string>{"item.add"});
    const model::Item* laid = nullptr;
    for (const auto& e : f.app->head().items)
        if (e.value->track == keysTrack) laid = &*e.value;
    REQUIRE(laid);
    CHECK(model::itemSpan(f.app->head(), *laid).startBeat == doctest::Approx(4));
    CHECK(f.app->head().clips.find(*model::Id::parse("cl_1")));  // the clip stays

    // That item into the Keys' empty Intro cell: outlined while held, a clip on drop.
    f.ran.clear();
    const std::size_t items = f.app->head().items.size();
    const ui::Point grab{beatX(4.5), lane.y + 8};
    const ui::Rect cell = pane.cellRect(keys, 0);
    const ui::Point into{cell.x + 8, cell.bottom() - 8};
    f.pointer(Pointer::Down, grab);
    f.pointer(Pointer::Move, {grab.x - 20, grab.y});
    f.pointer(Pointer::Move, into);
    f.sync();
    CHECK(pane.stats.dropShown == 1);
    f.pointer(Pointer::Up, into);
    f.sync();
    CHECK(pane.stats.dropShown == 0);
    CHECK(f.ran == std::vector<std::string>{"clip.add"});
    const auto made = views::LauncherGrid(f.app->head()).clip(keysTrack, *model::Id::parse("sc_1"));
    REQUIRE(made);
    CHECK(f.view->selection().clips() == std::vector<model::Id>{*made});
    CHECK(f.app->head().items.size() == items);  // the item stays where it was
    CHECK(f.errors.empty());
}

TEST_CASE("launcher: selected items dragged into a cell make a clip each, in one undo step") {
    LauncherFixture f;
    f.song();
    // The gestures run their steps as the app does: one transaction.
    f.view->gestures().run = [&f](const std::string& label,
                                  const std::vector<views::EditStep>& steps) {
        for (const views::EditStep& step : steps) f.ran.push_back(step.command);
        return gui::runEditSteps(*f.commands, label, steps);
    };
    auto itemOn = [&](const char* track) {
        const json::Value made =
            f.exec("item.add", std::string(R"({"track":")") + track +
                                   R"(","position":8,"length":4,"notation":"1: C4:q E4:q G4:h"})");
        return *model::Id::parse(made.find("item")->asString());
    };
    const model::Id bass = *model::Id::parse("tr_2"), keys = *model::Id::parse("tr_3");
    const model::Id verse = *model::Id::parse("sc_2"), chorus = *model::Id::parse("sc_3");
    const model::Id onBass = itemOn("tr_2"), onKeys = itemOn("tr_3");
    f.sync();
    views::LauncherPane& pane = f.view->launcherPane();
    auto beatX = [&](double beat) { return f.view->xAt(f.app->head().timeMap->secondsAt(beat)); };
    auto grabOn = [&](model::Id track) {
        const ui::Rect lane = f.view->rowRect(f.row(track.str().c_str()));
        return ui::Point{beatX(9.5), lane.y + lane.h / 2};
    };
    auto rowOf = [&](model::Id track) { return f.row(track.str().c_str()); };
    // Both selected, the Bass item pressed, held over Bass's Chorus cell: two
    // cells outlined, Bass's and the Keys' one row down.
    // `on`: the pressed item's track.
    auto dragInto = [&](model::Id on, std::size_t row, std::size_t column, bool hold) {
        f.view->gestures().select({onBass, onKeys});
        const ui::Point grab = grabOn(on);
        const ui::Rect cell = pane.cellRect(row, column);
        const ui::Point into{cell.x + 8, cell.bottom() - 8};
        f.pointer(Pointer::Down, grab);
        f.pointer(Pointer::Move, {grab.x - 20, grab.y});
        f.pointer(Pointer::Move, into);
        f.sync();
        const std::size_t shown = pane.stats.dropShown;
        if (hold) f.snapshot("launcher-items-drop.png");
        f.pointer(Pointer::Up, into);
        f.sync();
        return shown;
    };
    const std::size_t items = f.app->head().items.size();
    const std::size_t clips = f.app->head().clips.size();
    auto steps = [&] { return f.exec("history.list", "{}").find("versions")->size(); };
    const std::size_t before = steps();
    CHECK(dragInto(bass, rowOf(bass), 2, true) == 2);
    CHECK(f.errors.empty());
    CHECK(f.ran == std::vector<std::string>{"clip.add", "clip.add"});
    const auto onBassClip = views::LauncherGrid(f.app->head()).clip(bass, chorus);
    const auto onKeysClip = views::LauncherGrid(f.app->head()).clip(keys, chorus);
    REQUIRE(onBassClip);
    REQUIRE(onKeysClip);
    CHECK(f.app->head().clips.size() == clips + 2);
    CHECK(f.app->head().items.size() == items);  // the items stay where they were
    CHECK(steps() == before + 1);                // one undo step
    std::vector<model::Id> selected = f.view->selection().clips();
    std::sort(selected.begin(), selected.end());
    std::vector<model::Id> made{*onBassClip, *onKeysClip};
    std::sort(made.begin(), made.end());
    CHECK(selected == made);
    f.exec("history.undo", "{}");
    f.sync();
    CHECK(f.app->head().clips.size() == clips);  // both go with one undo
    // A taken cell refuses the whole drop with clip.add's message: Bass's
    // Verse cell holds Root, so the Keys' Verse cell stays empty too.
    auto tried = [&] {
        return std::ranges::count(f.app->records(), "clip.add", &cmd::LogRecord::command);
    };
    const auto triedBefore = tried();
    CHECK(dragInto(bass, rowOf(bass), 1, false) == 2);
    REQUIRE(f.errors.size() == 1);
    CHECK(tried() == triedBefore + 1);  // the first refused: rolled back
    CHECK(f.errors[0].code == "clip.occupied");
    CHECK(f.errors[0].message == "Root is already in Bass's Verse");  // names, not ids
    CHECK_FALSE(views::LauncherGrid(f.app->head()).clip(keys, verse));
    CHECK(f.app->head().clips.size() == clips);
    // A track that holds no clips: the Keys' item lands on Verb (a buss), and
    // clip.add refuses it, so nothing is made.
    f.errors.clear();
    CHECK(dragInto(bass, rowOf(keys), 2, false) == 2);
    REQUIRE(f.errors.size() == 1);
    CHECK(f.errors[0].code != "gui.launcher.drop");
    CHECK_FALSE(views::LauncherGrid(f.app->head()).clip(keys, chorus));
    CHECK(f.app->head().clips.size() == clips);
    // Off the rows: the Keys' item pressed, Bass's one row up from the Drums
    // row is above the first track. Refused before anything is sent.
    f.errors.clear();
    f.ran.clear();
    CHECK(dragInto(keys, rowOf(*model::Id::parse("tr_1")), 2, false) == 1);
    REQUIRE(f.errors.size() == 1);
    CHECK(f.errors[0].code == "gui.launcher.drop");
    CHECK(f.errors[0].message.find("above the first track") != std::string::npos);
    CHECK(f.ran.empty());
    CHECK(f.app->head().clips.size() == clips);
    // One item alone onto a taken cell: clip.add says so too.
    f.errors.clear();
    f.view->gestures().select({});
    const ui::Point grab = grabOn(bass);
    const ui::Rect taken = pane.cellRect(rowOf(bass), 1);
    f.pointer(Pointer::Down, grab);
    f.pointer(Pointer::Move, {grab.x - 20, grab.y});
    f.pointer(Pointer::Move, {taken.x + 8, taken.bottom() - 8});
    f.pointer(Pointer::Up, {taken.x + 8, taken.bottom() - 8});
    f.sync();
    REQUIRE(f.errors.size() == 1);
    CHECK(f.errors[0].code == "clip.occupied");
    CHECK(f.app->head().clips.size() == clips);
}

TEST_CASE("launcher: items on one track dropped into cells take the scenes after, in time order") {
    LauncherFixture f;
    f.song();  // Intro, Verse, Chorus; Bass's Verse holds Root
    f.view->gestures().run = [&f](const std::string& label,
                                  const std::vector<views::EditStep>& steps) {
        for (const views::EditStep& step : steps) f.ran.push_back(step.command);
        return gui::runEditSteps(*f.commands, label, steps);
    };
    // Items told apart by length: 2, 4 and 6 beats.
    auto itemAt = [&](const char* track, double position, double length) {
        auto args = json::Value::object({{"track", track},
                                         {"position", position},
                                         {"length", length},
                                         {"notation", "1: C4:q r:*"}});
        const json::Value made = f.exec("item.add", *json::write(args));
        return *model::Id::parse(made.find("item")->asString());
    };
    const model::Id keys = *model::Id::parse("tr_3"), bass = *model::Id::parse("tr_2");
    const model::Id intro = *model::Id::parse("sc_1"), verse = *model::Id::parse("sc_2"),
                    chorus = *model::Id::parse("sc_3");
    const model::Id early = itemAt("tr_3", 8, 2), middle = itemAt("tr_3", 16, 4),
                    late = itemAt("tr_3", 24, 6), onBass = itemAt("tr_2", 8, 2);
    f.sync();
    views::LauncherPane& pane = f.view->launcherPane();
    auto beatX = [&](double beat) { return f.view->xAt(f.app->head().timeMap->secondsAt(beat)); };
    auto lengthIn = [&](model::Id track, model::Id scene) {
        const auto clip = views::LauncherGrid(f.app->head()).clip(track, scene);
        return clip ? f.app->head().clips.find(*clip)->length : -1.0;
    };
    std::size_t hidden = 0;  // the last drop's cells out of view, while held
    // `press`: the item pressed (at its start); `at`: the point in the cell.
    auto drop = [&](std::vector<model::Id> selection, model::Id press, double beat, std::size_t row,
                    std::size_t column, bool centre, const char* shot = nullptr) {
        f.ran.clear();
        f.errors.clear();
        f.view->gestures().select(selection);
        const model::Item* it = f.app->head().items.find(press);
        REQUIRE(it);
        const ui::Rect lane = f.view->rowRect(f.row(it->track.str().c_str()));
        const ui::Point grab{beatX(beat + 0.5), lane.y + lane.h / 2};
        const ui::Rect cell = pane.cellRect(row, column);
        const ui::Point into = centre ? ui::Point{cell.x + cell.w / 2, cell.y + cell.h / 2}
                                      : ui::Point{cell.x + 8, cell.bottom() - 8};
        f.pointer(Pointer::Down, grab);
        f.pointer(Pointer::Move, {grab.x - 20, grab.y});
        f.pointer(Pointer::Move, into);
        f.sync();
        const auto held = std::pair{pane.stats.dropShown, pane.stats.dropTakes};
        hidden = pane.stats.dropHidden;
        if (shot) f.snapshot(shot);
        f.pointer(Pointer::Up, into);
        f.sync();
        return held;
    };
    const std::size_t clips = f.app->head().clips.size();
    // Two on Keys, the later one pressed, dropped on Keys's Intro: the earlier
    // takes Intro, the later Verse, both outlined while held.
    auto held = drop({early, middle}, middle, 16, f.row("tr_3"), 0, false);
    CHECK(held == std::pair<std::size_t, bool>{2, true});
    CHECK(f.errors.empty());
    CHECK(lengthIn(keys, intro) == doctest::Approx(2));
    CHECK(lengthIn(keys, verse) == doctest::Approx(4));
    CHECK(f.app->head().clips.size() == clips + 2);
    f.exec("history.undo", "{}");
    f.sync();
    // Three on Keys and one on Bass, dropped on Keys's Intro: Keys's run
    // takes all three scenes, Bass's its own from Intro, one row up.
    held = drop({early, middle, late, onBass}, early, 8, f.row("tr_3"), 0, false,
                "launcher-items-run.png");
    CHECK(held == std::pair<std::size_t, bool>{4, true});
    CHECK(f.errors.empty());
    CHECK(f.ran.size() == 4);
    CHECK(lengthIn(keys, intro) == doctest::Approx(2));
    CHECK(lengthIn(keys, verse) == doctest::Approx(4));
    CHECK(lengthIn(keys, chorus) == doctest::Approx(6));
    CHECK(lengthIn(bass, intro) == doctest::Approx(2));
    CHECK(f.app->head().clips.size() == clips + 4);
    f.exec("history.undo", "{}");
    f.sync();
    CHECK(f.app->head().clips.size() == clips);
    // Too few scenes: three on Keys from Verse need three, and there are two.
    // Refused before anything is sent; the cell under the pointer says so.
    held = drop({early, middle, late}, early, 8, f.row("tr_3"), 1, false);
    CHECK(held == std::pair<std::size_t, bool>{2, false});
    REQUIRE(f.errors.size() == 1);
    CHECK(f.errors[0].code == "gui.launcher.drop");
    CHECK(f.errors[0].message == "Keys's 3 items need 3 scenes from Verse, and there are 2");
    CHECK(f.errors[0].hint == "add 1 scene after the last, or drop further left");
    CHECK(f.ran.empty());
    CHECK(f.app->head().clips.size() == clips);
    // A taken cell in a run refuses the whole drop with clip.add's answer:
    // two on Bass from Intro reach Verse, which holds Root.
    const model::Id bassLater = itemAt("tr_2", 16, 4);
    f.sync();
    held = drop({onBass, bassLater}, onBass, 8, f.row("tr_2"), 0, false);
    CHECK(held == std::pair<std::size_t, bool>{2, true});  // Verse's outline says no
    REQUIRE(f.errors.size() == 1);
    CHECK(f.errors[0].code == "clip.occupied");
    CHECK(f.errors[0].message.find("Root") != std::string::npos);
    CHECK_FALSE(views::LauncherGrid(f.app->head()).clip(bass, intro));  // rolled back
    // A pane two scenes wide: of Keys's three, Chorus's cell is out of view,
    // said as "+1" at the pane's edge while held; the drop still makes all
    // three, and the pane does not scroll.
    f.view->setLauncherWidth(views::LauncherColumns::kMinWidth);
    f.sync();
    held =
        drop({early, middle, late}, early, 8, f.row("tr_3"), 0, false, "launcher-items-hidden.png");
    CHECK(held == std::pair<std::size_t, bool>{3, true});
    CHECK(hidden == 1);
    CHECK(f.errors.empty());
    CHECK(lengthIn(keys, chorus) == doctest::Approx(6));
    f.exec("history.undo", "{}");
    f.view->setLauncherWidth(0);
    f.sync();
    // In a pane wide enough, nothing is out of view.
    held = drop({early, middle}, early, 8, f.row("tr_3"), 0, false);
    CHECK(hidden == 0);
    f.exec("history.undo", "{}");
    f.sync();
    // The centre of an empty cell (its stop square) takes a drop as the rest
    // of the cell does: outlined as taking, and a clip made.
    held = drop({}, early, 8, f.row("tr_3"), 2, true);
    CHECK(held == std::pair<std::size_t, bool>{1, true});
    CHECK(f.errors.empty());
    CHECK(lengthIn(keys, chorus) == doctest::Approx(2));
}

TEST_CASE("launcher: an item on a hidden track refuses a drop of the selection into cells") {
    LauncherFixture f;
    f.song();
    f.exec("track.add", R"({"type":"channel","name":"Strings"})");  // tr_5
    f.exec("item.add",
           R"({"track":"tr_2","position":8,"length":4,"notation":"1: C4:q r:*"})");  // it_1
    f.exec("item.add",
           R"({"track":"tr_5","position":8,"length":4,"notation":"1: C4:q r:*"})");  // it_2
    // Strings hidden from the track panel, as an imported project can have it.
    const auto path = f.dir / ("hidden." + std::string(product::kSlug));
    auto save = json::Value::object({{"path", path.string()}});
    f.exec("project.save", *json::write(save));
    std::stringstream text;
    {
        std::ifstream in(path);
        text << in.rdbuf();
    }
    auto doc = json::parse(text.str()).value();
    doc["tracks"]["tr_5"]["hidden_tcp"] = true;
    {
        std::ofstream out(path, std::ios::trunc);
        out << json::writeCanonical(doc);
    }
    f.exec("project.open", *json::write(save));
    f.sync();
    REQUIRE_FALSE(f.view->trackLayout().indexOf(*model::Id::parse("tr_5")));
    const model::Id onBass = *model::Id::parse("it_1"), hidden = *model::Id::parse("it_2");
    REQUIRE(f.app->head().items.find(hidden));
    f.ran.clear();
    f.view->gestures().select({onBass, hidden});
    views::LauncherPane& pane = f.view->launcherPane();
    const ui::Rect lane = f.view->rowRect(f.row("tr_2"));
    const ui::Point grab{f.view->xAt(f.app->head().timeMap->secondsAt(8.5)), lane.y + lane.h / 2};
    const ui::Rect cell = pane.cellRect(f.row("tr_2"), 2);
    const ui::Point into{cell.x + 8, cell.bottom() - 8};
    f.pointer(Pointer::Down, grab);
    f.pointer(Pointer::Move, {grab.x - 20, grab.y});
    f.pointer(Pointer::Move, into);
    f.sync();
    CHECK_FALSE(pane.stats.dropTakes);  // refused while held
    f.pointer(Pointer::Up, into);
    f.sync();
    REQUIRE(f.errors.size() == 1);
    CHECK(f.errors[0].code == "gui.launcher.drop");
    CHECK(f.errors[0].message.find("is on a hidden track") != std::string::npos);
    CHECK(f.ran.empty());
    CHECK_FALSE(views::LauncherGrid(f.app->head())
                    .clip(*model::Id::parse("tr_2"), *model::Id::parse("sc_3")));
}

TEST_CASE("launcher: Lay out's rows follow the rows before them until edited by hand") {
    LauncherFixture f;
    f.song();
    // 3/4 from bar 2: Verse's four beats take one bar at bar 1, two from bar 2.
    f.exec("timesig.set", R"({"bar":2,"meter":"3/4"})");
    views::LauncherHeader& header = f.view->launcherHeader();
    f.rightClick({header.sceneRect(0).x + 40, header.sceneRect(0).y + 8});
    ui::Node* menu = f.root->find("launcher.scene.menu");
    REQUIRE(menu);
    std::function<void()> layOut;
    for (const auto& item : ui::menuItems(*menu))
        if (item.label == "Lay out scenes…") layOut = item.run;
    f.root->closePopups();
    REQUIRE(layOut);
    layOut();
    f.sync();
    REQUIRE(f.root->find("launcher.layout"));
    auto field = [&](const std::string& id) {
        auto* t = dynamic_cast<ui::TextField*>(f.root->find(id));
        REQUIRE(t);
        return t;
    };
    auto use = [&](std::size_t i) {
        auto* c =
            dynamic_cast<ui::Checkbox*>(f.root->find("launcher.layout.use." + std::to_string(i)));
        REQUIRE(c);
        return c;
    };
    auto type = [&](const std::string& id, const std::string& text) {
        field(id)->setText(text);
        REQUIRE(field(id)->onChange);
        field(id)->onChange(text);  // as typing does
    };
    REQUIRE(field("launcher.layout.bar")->text() == "1");
    CHECK(field("launcher.layout.bars.0")->text() == "1");  // Intro at bar 1, 4/4
    CHECK(field("launcher.layout.bars.1")->text() == "2");  // Verse at bar 2, 3/4
    // Intro unticked: Verse lands at bar 1, in 4/4, and is one bar.
    use(0)->toggle();
    CHECK_FALSE(use(0)->checked());
    CHECK(field("launcher.layout.bars.1")->text() == "1");
    use(0)->toggle();
    CHECK(field("launcher.layout.bars.1")->text() == "2");
    // Intro's bars by hand: 2, so Verse starts at bar 3 (3/4), still two.
    type("launcher.layout.bars.0", "2");
    CHECK(field("launcher.layout.bars.1")->text() == "2");
    // From bar 2: Intro keeps its 2 (edited); Verse at bar 4 is two bars.
    type("launcher.layout.bar", "2");
    CHECK(field("launcher.layout.bars.0")->text() == "2");
    CHECK(field("launcher.layout.bars.1")->text() == "2");
    // Back to bar 1 with Intro at 0 bars typed: Verse lands at bar 1, one bar.
    type("launcher.layout.bar", "1");
    type("launcher.layout.bars.0", "0");
    CHECK(field("launcher.layout.bars.1")->text() == "1");
    // Verse edited by hand is never worked out again, whatever moves before it.
    type("launcher.layout.bars.1", "5");
    type("launcher.layout.bars.0", "1");
    CHECK(field("launcher.layout.bars.1")->text() == "5");
    use(0)->toggle();
    CHECK(field("launcher.layout.bars.1")->text() == "5");
    // A From bar that is not a whole number from 1 changes no row.
    const std::string chorus = field("launcher.layout.bars.2")->text();
    type("launcher.layout.bar", "x");
    CHECK(field("launcher.layout.bars.2")->text() == chorus);
    f.root->closePopups();
}

TEST_CASE("launcher: the pane's look, playing, queued, held, empty and selected, in both themes") {
    LauncherFixture f;
    f.song();
    const model::Id drums = *model::Id::parse("tr_1"), bass = *model::Id::parse("tr_2");
    views::LaunchViews state;
    state[drums] = {views::LaunchView::Plays::Clip, *model::Id::parse("cl_1"), 2.0,
                    views::LaunchView::Queued::Clip, *model::Id::parse("cl_2")};
    state[bass] = {views::LaunchView::Plays::Held, *model::Id::parse("cl_3"), std::nullopt,
                   views::LaunchView::Queued::None, std::nullopt};
    f.view->setLaunchState(state);
    f.view->selectCell(views::ArrangeView::Cell{bass, *model::Id::parse("sc_3")});
    f.view->setCaptureArmed(true);  // Capture lit
    f.sync();
    f.golden("launcher-dark.png");
    f.root->setTheme(ui::Theme::light());
    f.sync();
    f.golden("launcher-light.png");
}

TEST_CASE("launcher: a playing clip's ▶ reads on every clip colour, in both themes") {
    LauncherFixture f;
    f.exec("scene.add", R"({"name":"Play"})");
    views::LaunchViews state;
    int i = 0;
    for (const std::string_view colour : model::kTrackColors) {
        ++i;
        f.exec("track.add", R"({"type":"channel","name":")" + std::string(colour) + R"("})");
        const std::string track = "tr_" + std::to_string(i), clip = "cl_" + std::to_string(i);
        f.exec("clip.add", R"({"track":")" + track +
                               R"(","scene":"sc_1","notation":"voice v; 1: C4:q E4:q G4:h"})");
        f.exec("clip.set", R"({"clip":")" + clip + R"(","color":")" + std::string(colour) +
                               R"(","name":")" + std::string(colour) + R"("})");
        state[*model::Id::parse(track)] = {views::LaunchView::Plays::Clip, *model::Id::parse(clip),
                                           1.0 + 0.3 * i, views::LaunchView::Queued::None,
                                           std::nullopt};
    }
    f.view->setLaunchState(state);
    f.view->trackLayout().setGlobalHeight(60);  // all eight colours fit the test window
    f.sync();
    CHECK(f.view->launcherPane().stats.playing == model::kTrackColors.size());
    f.golden("launcher-playing-dark.png");
    f.root->setTheme(ui::Theme::light());
    f.sync();
    f.golden("launcher-playing-light.png");
}

TEST_CASE("launcher: a scene dragged onto the timeline lies there; its menu inserts it") {
    LauncherFixture f;
    f.song();
    f.view->installOverlay(*f.root);  // the ghost layer draws the drop marker
    views::LauncherHeader& header = f.view->launcherHeader();
    const model::Session* s = &f.app->head();
    // Verse's longest clip, two bars on the Keys, sets its span; Intro's takes one.
    f.exec("clip.add", R"({"track":"tr_3","scene":"sc_2","notation":"voice k; 1: C4:w; 2: E4:w"})");
    s = &f.app->head();
    CHECK(views::sceneBars(*s, *model::Id::parse("sc_2"), 1) == 2);
    CHECK(views::sceneBars(*s, *model::Id::parse("sc_1"), 1) == 1);
    CHECK(views::barAtOrAfter(*s->timeMap, 0) == 1);
    CHECK(views::barAtOrAfter(*s->timeMap, 4) == 2);
    CHECK(views::barAtOrAfter(*s->timeMap, 4.5) == 3);
    CHECK(views::barAfterArrangement(*s) == 1);
    auto beatX = [&](double beat) { return f.view->xAt(f.app->head().timeMap->secondsAt(beat)); };
    // Verse onto the lanes in bar 3: a drop marker and its span while held.
    const ui::Rect verse = header.sceneRect(1);
    const ui::Point from{verse.x + 40, verse.y + verse.h / 2};
    const ui::Rect lane = f.view->rowRect(f.row("tr_3"));
    const ui::Point to{beatX(9.5), lane.y + lane.h / 2};
    REQUIRE(f.view->lanesRect().contains(to));
    f.pointer(Pointer::Down, from);
    f.pointer(Pointer::Move, {from.x, from.y + 20});
    f.pointer(Pointer::Move, to);
    const auto& ghost = f.view->gestures().sceneGhost();
    REQUIRE(ghost);
    CHECK(ghost->start == doctest::Approx(8));
    CHECK(ghost->end == doctest::Approx(16));
    CHECK(ghost->tracks.size() == 3);
    f.snapshot("launcher-scene-drop.png");
    f.pointer(Pointer::Up, to);
    f.sync();
    CHECK_FALSE(f.view->gestures().sceneGhost());
    CHECK(f.ran == std::vector<std::string>{"scene.insert"});
    s = &f.app->head();
    REQUIRE(s->regions.size() == 1);
    CHECK(s->regions.begin()->value->name == "Verse");
    CHECK(s->regions.begin()->value->start == doctest::Approx(8));
    CHECK(s->regions.begin()->value->end == doctest::Approx(16));
    CHECK(s->items.size() == 3);
    CHECK(views::scenesInOrder(*s)[1] == model::Id::parse("sc_2"));  // not moved
    CHECK(views::barAfterArrangement(*s) == 5);
    // Again on the same bars: refused, and the reason reaches onError.
    f.drag(from, to);
    REQUIRE(f.errors.size() == 1);
    CHECK(f.errors[0].code == "scene.insert.occupied");
    f.errors.clear();
    // The menu: Insert at playhead (the next bar line), Insert at end.
    auto menuRun = [&](std::size_t column, std::size_t row) {
        f.rightClick({header.sceneRect(column).x + 40, verse.y + 8});
        ui::Node* menu = f.root->find("launcher.scene.menu");
        REQUIRE(menu);
        const auto run = ui::menuItems(*menu)[row].run;
        f.root->closePopups();
        run();
        f.sync();
    };
    f.rightClick({header.sceneRect(0).x + 40, verse.y + 8});
    ui::Node* menu = f.root->find("launcher.scene.menu");
    REQUIRE(menu);
    std::vector<std::string> rows;
    for (const auto& item : ui::menuItems(*menu)) rows.push_back(item.label);
    CHECK(rows == std::vector<std::string>{"Rename…", "Colour…", "Insert at playhead",
                                           "Insert at end", "Follow the song's key and chords",
                                           "Write harmony to the context track", "Lay out scenes…",
                                           "", "Delete"});
    f.root->closePopups();
    menuRun(0, 3);  // Intro at the end: bar 5
    f.view->setPlayhead(f.app->head().timeMap->secondsAt(30.5));
    menuRun(0, 2);  // Intro at the playhead: bar 9
    std::vector<std::pair<double, double>> spans;
    for (const auto& e : f.app->head().regions) spans.push_back({e.value->start, e.value->end});
    std::sort(spans.begin(), spans.end());
    CHECK(spans == std::vector<std::pair<double, double>>{{8, 16}, {16, 20}, {32, 36}});
    // An empty scene refuses: Chorus has no clips.
    menuRun(2, 3);
    REQUIRE(f.errors.size() == 1);
    CHECK(f.errors[0].code == "scene.empty");
    // A length between bar lines rounds up: five beats take two bars.
    f.exec("clip.set", R"({"clip":"cl_1","length":5})");
    CHECK(views::sceneBars(f.app->head(), *model::Id::parse("sc_1"), 3) == 2);
}

TEST_CASE("launcher: the scene menu's checks say how scenes are laid; Lay out scenes… builds") {
    LauncherFixture f;
    f.song();
    // Root, Bass's clip in Verse, was written in D minor.
    f.exec("clip.set", R"({"clip":"cl_3","context":"1: key D minor ~:w"})");
    views::LauncherHeader& header = f.view->launcherHeader();
    const float y = header.sceneRect(0).y + 8;
    auto menu = [&](std::size_t column) {
        f.rightClick({header.sceneRect(column).x + 40, y});
        ui::Node* m = f.root->find("launcher.scene.menu");
        REQUIRE(m);
        std::vector<ui::MenuItem> rows(ui::menuItems(*m).begin(), ui::menuItems(*m).end());
        f.root->closePopups();
        return rows;
    };
    auto menuRun = [&](std::size_t column, std::size_t row) {
        const auto rows = menu(column);
        rows[row].run();
        f.sync();
    };
    // Both checks start unchecked: Insert at end sends neither.
    auto rows = menu(1);
    CHECK(rows[4].label == "Follow the song's key and chords");
    CHECK(rows[5].label == "Write harmony to the context track");
    CHECK_FALSE(rows[4].checked);
    CHECK_FALSE(rows[5].checked);
    menuRun(0, 3);  // Intro at the end: bar 1
    REQUIRE(f.ran.back() == "scene.insert");
    CHECK_FALSE(f.sent.back().find("follow"));
    CHECK_FALSE(f.sent.back().find("write_context"));
    // Checked, each pick toggling one: the menu shows them, Insert sends them.
    menuRun(1, 4);
    menuRun(1, 5);
    CHECK(f.view->sceneLaying() == views::SceneLaying{true, true});
    rows = menu(1);
    CHECK(rows[4].checked);
    CHECK(rows[5].checked);
    f.rightClick({header.sceneRect(1).x + 40, y});
    f.snapshot("launcher-scene-menu-checks.png");
    f.root->closePopups();
    menuRun(1, 3);  // Verse at the end: bar 2, its harmony written under it
    REQUIRE(f.ran.back() == "scene.insert");
    CHECK(f.errors.empty());
    CHECK(f.sent.back().find("follow")->asString() == "chords");
    CHECK(f.sent.back().find("write_context")->asBool());
    const model::Session* s = &f.app->head();
    REQUIRE(s->context.size() == 1);
    CHECK(s->context.begin()->value->beat == doctest::Approx(4));
    // One state per project view, in the sidecar's clips entry, and back.
    const json::Value saved = f.view->saveLayout();
    const json::Value* clips = saved.find("clips");
    REQUIRE(clips);
    CHECK(clips->find("follow_song")->asBool());
    CHECK(clips->find("write_context")->asBool());
    f.view->setSceneLaying({});
    CHECK_FALSE(f.view->saveLayout().find("clips"));  // nothing chosen: nothing saved
    f.view->loadLayout(saved);
    CHECK(f.view->sceneLaying() == views::SceneLaying{true, true});
    // A project choice, not screen layout: a screenset neither stores the
    // checks nor changes them when recalled, whatever it holds.
    const json::Value screen = f.view->saveScreenLayout();
    CHECK_FALSE(screen.find("clips"));
    f.view->setSceneLaying({});
    f.view->loadScreenLayout(saved);  // one holding them, as an old file might
    CHECK(f.view->sceneLaying() == views::SceneLaying{});
    f.view->setSceneLaying({true, true});
    f.view->loadScreenLayout(screen);  // one without them (an older screenset)
    CHECK(f.view->sceneLaying() == views::SceneLaying{true, true});
    // A drop uses them too.
    const ui::Rect intro = header.sceneRect(0);
    const ui::Rect lane = f.view->rowRect(f.row("tr_1"));
    const double bar5 = f.app->head().timeMap->beatOfBar(5) + 0.5;
    const ui::Point to{f.view->xAt(f.app->head().timeMap->secondsAt(bar5)), lane.y + lane.h / 2};
    f.drag({intro.x + 40, intro.y + intro.h / 2}, to);
    REQUIRE(f.ran.back() == "scene.insert");
    CHECK(f.sent.back().find("bar")->asInt() == 5);
    CHECK(f.sent.back().find("follow")->asString() == "chords");
    CHECK(f.sent.back().find("write_context")->asBool());
    f.view->setSceneLaying({});
    // Lay out scenes…: every scene in pane order, checked, with its bars,
    // from the first bar after the arrangement (bar 6).
    menuRun(0, 6);
    REQUIRE(f.root->find("launcher.layout"));
    auto field = [&](const std::string& id) {
        auto* t = dynamic_cast<ui::TextField*>(f.root->find(id));
        REQUIRE(t);
        return t;
    };
    auto check = [&](const std::string& id) {
        auto* c = dynamic_cast<ui::Checkbox*>(f.root->find(id));
        REQUIRE(c);
        return c;
    };
    CHECK(check("launcher.layout.use.0")->text() == "Intro");
    CHECK(check("launcher.layout.use.1")->text() == "Verse");
    CHECK(check("launcher.layout.use.2")->text() == "Chorus");
    CHECK(check("launcher.layout.use.2")->checked());
    CHECK(field("launcher.layout.bars.0")->text() == "1");
    CHECK(field("launcher.layout.bars.1")->text() == "1");
    CHECK(field("launcher.layout.bar")->text() == "6");
    CHECK_FALSE(check("launcher.layout.follow")->checked());
    // The dialog's checks are the menu's state.
    check("launcher.layout.follow")->toggle();
    CHECK(f.view->sceneLaying() == views::SceneLaying{true, false});
    f.snapshot("launcher-layout-dialog.png");
    // Chorus has no clips: the command's refusal shows, by the scene's name
    // (not sc_3), with its hint and Chorus's row marked; the dialog stays.
    const std::size_t regions = f.app->head().regions.size();
    f.errors.clear();
    REQUIRE(f.root->click("launcher.layout.run"));
    f.sync();
    REQUIRE(f.errors.size() == 1);
    CHECK(f.errors[0].code == "scene.empty");
    CHECK(f.errors[0].path == "/args/sequence/2/scene");
    REQUIRE(f.root->find("launcher.layout"));
    ui::Node* status = f.root->find("launcher.layout.status");
    REQUIRE(status);
    // Names, not ids, in what reaches the user (objectNames).
    CHECK(f.errors[0].message.find("sc_") == std::string::npos);
    CHECK(f.errors[0].message.find("Chorus") != std::string::npos);
    CHECK(status->valueText().find("sc_") == std::string::npos);
    CHECK(status->valueText().find("Chorus") != std::string::npos);
    CHECK(status->valueText().ends_with("; " + f.errors[0].hint));
    auto mark = [&](const std::string& row) {
        auto* m = dynamic_cast<ui::Label*>(f.root->find("launcher.layout.mark." + row));
        REQUIRE(m);
        return m->text();
    };
    CHECK(mark("2") == "•");
    CHECK(mark("0").empty());
    CHECK(mark("from").empty());
    CHECK(check("launcher.layout.use.2")->checked());  // the entries are kept
    // Bars that are not a whole number from 1 are the dialog's to say:
    // nothing is sent. Spaces at the ends are trimmed; one between digits is
    // not a number.
    check("launcher.layout.use.2")->toggle();
    f.errors.clear();
    const std::size_t sentBefore = f.ran.size();
    for (const char* bad : {"two", "0", "1 6", "-2", "1.5", ""}) {
        field("launcher.layout.bars.1")->setText(bad);
        REQUIRE(f.root->click("launcher.layout.run"));
        f.sync();
        CHECK(f.ran.size() == sentBefore);
        CHECK(status->valueText() == "Verse: give its bars as a whole number from 1");
        CHECK(mark("1") == "•");
    }
    field("launcher.layout.bars.1")->setText("2");
    field("launcher.layout.bar")->setText("");
    REQUIRE(f.root->click("launcher.layout.run"));
    CHECK(f.ran.size() == sentBefore);
    CHECK(status->valueText() == "From bar: give a whole number from 1");
    CHECK(mark("from") == "•");
    CHECK(mark("1").empty());
    // A whole number of any length goes to the command, whose limit answers:
    // Verse named, its row marked, the hint after.
    field("launcher.layout.bar")->setText("6");
    for (const char* many : {"100001", "20000000", "99999999999999", " 100001 "}) {
        field("launcher.layout.bars.1")->setText(many);
        f.errors.clear();
        REQUIRE(f.root->click("launcher.layout.run"));
        f.sync();
        REQUIRE(f.errors.size() == 1);
        CHECK(f.errors[0].code == "scene.bars");
        CHECK(f.errors[0].path == "/args/sequence/1/bars");
        CHECK(status->valueText() == "Verse: " + f.errors[0].message + "; " + f.errors[0].hint);
        CHECK(mark("1") == "•");
    }
    f.snapshot("launcher-layout-refused.png");
    field("launcher.layout.bars.1")->setText("2");
    f.errors.clear();
    // Past the command's last bar: its own refusal, From bar named and marked.
    field("launcher.layout.bar")->setText("999999");
    REQUIRE(f.root->click("launcher.layout.run"));
    f.sync();
    REQUIRE(f.errors.size() == 1);
    CHECK(f.errors[0].code == "command.invalid_args");
    REQUIRE_FALSE(f.errors[0].details.empty());
    CHECK(status->valueText().starts_with("From bar: " + f.errors[0].message + ": " +
                                          f.errors[0].details[0].message));
    CHECK(mark("from") == "•");
    REQUIRE(f.root->find("launcher.layout"));
    field("launcher.layout.bar")->setText("6");
    // Nothing checked: Lay out is disabled, and nothing is sent.
    check("launcher.layout.use.0")->toggle();
    check("launcher.layout.use.1")->toggle();
    f.sync();
    REQUIRE(f.root->find("launcher.layout.run"));
    CHECK_FALSE(f.root->find("launcher.layout.run")->enabled);
    (void)f.root->click("launcher.layout.run");
    f.sync();
    CHECK(f.ran.size() == sentBefore + 5);
    check("launcher.layout.use.0")->toggle();
    check("launcher.layout.use.1")->toggle();
    CHECK(f.root->find("launcher.layout.run")->enabled);
    // Corrected: Intro for one bar, then Verse for two, from bar 6.
    field("launcher.layout.bars.1")->setText("2");
    REQUIRE(f.root->click("launcher.layout.run"));
    f.sync();
    CHECK(f.errors.size() == 1);  // the one above
    CHECK_FALSE(f.root->find("launcher.layout"));
    REQUIRE(f.ran.back() == "arrangement.build");
    const json::Value& args = f.sent.back();
    CHECK(args.find("bar")->asInt() == 6);
    CHECK(args.find("follow")->asString() == "chords");
    CHECK_FALSE(args.find("write_context"));
    const auto& sequence = args.find("sequence")->asArray();
    REQUIRE(sequence.size() == 2);
    CHECK(sequence[0].find("scene")->asString() == "sc_1");
    CHECK(sequence[0].find("bars")->asInt() == 1);
    CHECK(sequence[1].find("scene")->asString() == "sc_2");
    CHECK(sequence[1].find("bars")->asInt() == 2);
    CHECK(f.app->head().regions.size() == regions + 2);
    CHECK(views::barAfterArrangement(f.app->head()) == 9);
    // Past eight scenes the dialog's rows scroll; it stays in the window.
    for (int i = 4; i <= 12; ++i)
        f.exec("scene.add", R"({"name":"S)" + std::to_string(i) + R"("})");
    menuRun(0, 6);
    f.sync();
    auto* list = dynamic_cast<ui::ScrollView*>(f.root->find("launcher.layout.scenes"));
    REQUIRE(list);
    CHECK(list->bounds().h <= 8 * 26 + 7 * 6 + 0.5f);
    CHECK(list->contentHeight() > list->bounds().h);
    REQUIRE(f.root->find("launcher.layout"));
    CHECK(f.root->find("launcher.layout")->bounds().bottom() <= 600);
    f.root->closePopups();
}

TEST_CASE("launcher: what write_context left unwritten reaches the status line") {
    LauncherFixture f;
    f.song();
    const model::Session& s = f.app->head();
    const json::Value present = *json::parse(
        R"({"items":[],"context":{"written":false,"reason":"present","message":"…"}})");
    CHECK(views::followNotice(s, "scene.insert", *json::parse(R"({"scene":"sc_2","bar":3})"),
                              present) ==
          "Verse at bar 3: Verse's harmony is not written: the context track has points there");
    const json::Value disagree = *json::parse(
        R"({"items":[],"context":{"written":false,"reason":"disagree","bar":4,"clips":["cl_2","cl_3"]}})");
    CHECK(views::followNotice(s, "scene.insert", *json::parse(R"({"scene":"sc_2","bar":3})"),
                              disagree) ==
          "Verse at bar 3: Verse's harmony is not written: its clips disagree at bar 4");
    // Written, held already or nothing to write: nothing to say.
    for (const char* quiet :
         {R"({"written":true,"keys":1,"chords":0})", R"({"written":false,"reason":"holds"})",
          R"({"written":false,"reason":"no_context"})"})
        CHECK_FALSE(views::followNotice(
            s, "scene.insert", *json::parse(R"({"scene":"sc_2","bar":3})"),
            *json::parse(std::string(R"({"items":[],"context":)") + quiet + "}")));
    // arrangement.build: each segment as scene.insert's, under one head.
    const json::Value built = *json::parse(
        R"({"segments":[{"scene":"sc_1","items":[],"context":{"written":true}},)"
        R"({"scene":"sc_2","items":[],"context":{"written":false,"reason":"present"}}]})");
    CHECK(views::followNotice(s, "arrangement.build", *json::parse(R"({"bar":5})"), built) ==
          "2 scenes from bar 5: Verse's harmony is not written: the context track has points "
          "there");
    const json::Value one = *json::parse(
        R"({"segments":[{"scene":"sc_2","items":[],"context":{"written":false,"reason":"present"}}]})");
    CHECK(views::followNotice(s, "arrangement.build", *json::parse(R"({"bar":5})"), one) ==
          "Verse from bar 5: Verse's harmony is not written: the context track has points there");
    CHECK_FALSE(views::followNotice(s, "arrangement.build", *json::parse(R"({"bar":5})"),
                                    *json::parse(R"({"segments":[{"scene":"sc_1","items":[]}]})")));
}

TEST_CASE("launcher: laying clips on the timeline says in the status line what their keys did") {
    // The answers' followed blocks, in a few words, no dialog.
    LauncherFixture f;
    f.song();
    views::LauncherPane& pane = f.view->launcherPane();
    views::LauncherHeader& header = f.view->launcherHeader();
    // C minor, then F minor from bar 7. Root (Verse, Bass) is in D minor and
    // follows the key; Pad (Verse, Keys) is in D minor and follows nothing.
    f.exec("key.set", R"({"at": 0, "tonic": "C", "scale": "minor"})");
    f.exec("key.set", R"({"at": 24, "tonic": "F", "scale": "minor"})");
    f.exec("clip.set", R"({"clip":"cl_3","context":"1: key D minor ~:w","follow":"key"})");
    f.exec("clip.add", R"({"track":"tr_3","scene":"sc_2","notation":"voice k; 1: D4:w",)"
                       R"("context":"1: key D minor ~:w","name":"Pad"})");
    auto beatX = [&](double beat) { return f.view->xAt(f.app->head().timeMap->secondsAt(beat)); };
    // Root dragged onto the Bass lane at bar 5: moved down a tone.
    const ui::Point from = centre(views::LauncherPane::bodyRect(pane.cellRect(f.row("tr_2"), 1)));
    const ui::Rect lane = f.view->rowRect(f.row("tr_2"));
    f.drag(from, {beatX(16) + 1, lane.y + lane.h / 2});
    REQUIRE(f.ran == std::vector<std::string>{"item.add"});
    REQUIRE(f.notices.size() == 1);
    CHECK(f.notices[0] == "Root follows: sounds in C minor, −2");
    // The clip menu's Lay on timeline at playhead: Pad at bar 9 is copied
    // under F minor, and says so.
    auto layAtPlayhead = [&](std::size_t row, std::size_t column, double beat) {
        f.view->setPlayhead(f.app->head().timeMap->secondsAt(beat));
        f.rightClick(centre(views::LauncherPane::bodyRect(pane.cellRect(row, column))));
        ui::Node* menu = f.root->find("launcher.clip.menu");
        REQUIRE(menu);
        std::function<void()> lay;
        for (const auto& item : ui::menuItems(*menu))
            if (item.label == "Lay on timeline at playhead") lay = item.run;
        REQUIRE(lay);
        f.root->closePopups();
        lay();
        f.sync();
    };
    layAtPlayhead(f.row("tr_3"), 1, 32);
    REQUIRE(f.notices.size() == 2);
    CHECK(f.notices[1] == "Pad is laid as written: its key D minor differs from F minor at bar 9");
    // A clip with nothing to say (Kit B: no key, follows nothing) says nothing.
    layAtPlayhead(f.row("tr_1"), 1, 64);
    CHECK(f.notices.size() == 2);
    // The scene menu's Insert at playhead: Verse at bar 21, each clip that
    // followed or was copied in another key (Kit B says nothing).
    f.view->setPlayhead(f.app->head().timeMap->secondsAt(80));
    f.rightClick({header.sceneRect(1).x + 40, header.sceneRect(1).y + 8});
    ui::Node* menu = f.root->find("launcher.scene.menu");
    REQUIRE(menu);
    const auto insert = ui::menuItems(*menu)[2].run;
    f.root->closePopups();
    insert();
    f.sync();
    REQUIRE(f.notices.size() == 3);
    CHECK(f.notices[2] ==
          "Verse at bar 21: Root sounds in F minor, +3; Pad is laid as written: its key D "
          "minor differs from F minor at bar 21");
    CHECK(f.errors.empty());
}

TEST_CASE("launcher: a clip laid as written over another chord says the chords, not empty keys") {
    // followed.mismatch {kind: chord} (the same key, another chord) has no keys to name; the
    // line names the chords, as the engine's answer gives them.
    LauncherFixture f;
    f.song();
    f.exec("key.set", R"({"at": 0, "tonic": "C", "scale": "major"})");
    f.exec("chord.set", R"({"at": 0, "symbol": "C"})");
    f.exec("clip.set", R"({"clip":"cl_3","context":"1: key C major {Am}:w"})");
    const std::string add = R"({"clip":"cl_3","track":"tr_2","bar":1,"follow":"none"})";
    const json::Value args = *json::parse(add);
    const json::Value answer = f.exec("item.add", add);
    const json::Value* followed = answer.find("followed");
    const json::Value* m = followed ? followed->find("mismatch") : nullptr;
    REQUIRE(m);
    REQUIRE(m->find("kind"));
    CHECK(m->find("kind")->asString() == "chord");
    CHECK(views::followNotice(f.app->head(), "item.add", args, answer) ==
          "Root is laid as written: its chord Am differs from C at bar 1");
    // A key mismatch still names the keys, with or without its kind; a commit's list the same.
    auto laid = [&](const std::string& mismatch) {
        return views::followNotice(
            f.app->head(), "item.add", args,
            *json::parse(R"({"item":"it_1","followed":{"mode":"none","mismatch":)" + mismatch +
                         "}}"));
    };
    CHECK(laid(R"({"kind":"key","clip_key":"D minor","key":"C major","bar":3})") ==
          "Root is laid as written: its key D minor differs from C major at bar 3");
    CHECK(laid(R"({"clip_key":"D minor","key":"C major","bar":3})") ==
          "Root is laid as written: its key D minor differs from C major at bar 3");
    CHECK(views::followNotice(
              f.app->head(), "launch.commit", json::Value::object(),
              *json::parse(R"({"items":["it_2"],"mismatches":[{"clip":"cl_3","kind":"chord",)"
                           R"("clip_chord":"Am","chord":"F","bar":5}]})")) ==
          "Committed: Root is laid as written: its chord Am differs from F at bar 5");
}

TEST_CASE("launcher: followNotice words key changes, chords, folding, and sums up a long scene") {
    LauncherFixture f;
    f.song();
    const model::Session& s = f.app->head();
    auto item = [](const std::string& followed) {
        return *json::parse(R"({"item":"it_1","followed":)" + followed + "}");
    };
    const json::Value root = *json::parse(R"({"clip":"cl_3"})");
    // Two runs of bars: the second says where it starts.
    CHECK(
        views::followNotice(
            s, "item.add", root,
            item(
                R"({"mode":"key","regions":[)"
                R"({"from_bar":5,"to_bar":6,"from_key":"D minor","to_key":"C minor","by":"transpose","interval":-2},)"
                R"({"from_bar":7,"to_bar":8,"from_key":"D minor","to_key":"F minor","by":"degree"}],"folded":2})")) ==
        "Root follows: sounds in C minor, then F minor from bar 7 (2 folded into range)");
    // Chords; a run already in the key (copy) is not a change.
    CHECK(views::followNotice(s, "item.add", root,
                              item(R"({"mode":"chords","regions":[{"from_bar":1,"to_bar":1,)"
                                   R"("from_key":"C minor","to_key":"C minor","by":"copy"},)"
                                   R"({"from_bar":2,"to_bar":2,"from_key":"C minor",)"
                                   R"("to_key":"C minor","by":"chords"}]})")) ==
          "Root follows the chords: sounds in C minor");
    CHECK_FALSE(
        views::followNotice(s, "item.add", root,
                            item(R"({"mode":"key","regions":[{"from_bar":1,"to_bar":1,)"
                                 R"("from_key":"C minor","to_key":"C minor","by":"copy"}]})")));
    // Already in the key as the engine answers it (Walk, C major under C
    // major): a transpose by 0, or degrees from a key to itself, say nothing.
    CHECK_FALSE(views::followNotice(
        s, "item.add", root,
        item(R"({"mode":"key","regions":[{"from_bar":23,"to_bar":23,"from_key":"C major",)"
             R"("to_key":"C major","by":"transpose","interval":0}]})")));
    CHECK_FALSE(views::followNotice(
        s, "item.add", root,
        item(R"({"mode":"key","regions":[{"from_bar":23,"to_bar":23,"from_key":"C major",)"
             R"("to_key":"C major","by":"degree"}]})")));
    CHECK(views::followNotice(s, "item.add", root, item(R"({"mode":"none","copied":"drums"})")) ==
          "Root is laid as written: drums don't follow");
    CHECK(views::followNotice(s, "item.add", root, item(R"({"mode":"none","copied":"audio"})")) ==
          "Root is laid as written: audio doesn't follow");
    CHECK_FALSE(views::followNotice(s, "item.add", root, item(R"({"mode":"none"})")));
    // A scene whose phrases would not fit the line: counts and names.
    const std::string moved =
        R"({"mode":"key","regions":[{"from_bar":3,"to_bar":4,"to_key":"G minor","by":"transpose","interval":5}]})";
    const std::string off =
        R"({"mode":"none","mismatch":{"clip_key":"D minor","key":"G minor","bar":3}})";
    const json::Value answer =
        *json::parse(R"({"items":[{"clip":"cl_1","followed":)" + moved +
                     R"(},{"clip":"cl_2","followed":)" + moved + R"(},{"clip":"cl_3","followed":)" +
                     off + R"(},{"clip":"cl_2","followed":{"mode":"none"}}]})");
    CHECK(views::followNotice(s, "scene.insert", *json::parse(R"({"scene":"sc_2","bar":3})"),
                              answer) ==
          "Verse at bar 3: 2 follow (Kit A, Kit B); 1 laid as written (Root)");
    // Other commands, and refusals' empty answers, say nothing.
    CHECK_FALSE(views::followNotice(s, "clip.duplicate", root, item(moved)));
}
