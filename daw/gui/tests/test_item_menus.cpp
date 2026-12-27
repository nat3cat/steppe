// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The item menu, the Item menu and the clipboard of the arrange view.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <cmath>
#include <condition_variable>
#include <map>
#include <mutex>
#include <random>

#include "arrange/audio_edit.h"
#include "generated_media.h"
#include "gestures_fixture.h"
#include "gui_fixture.h"
#include "image_checks.h"
#include "supple/audio/audio_file.h"
#include "supple/base/files.h"
#include "supple/engine/app.h"
#include "supple/gui/window.h"
#include "supple/model/schemas.h"
#include "supple/peaks/peaks.h"
#include "supple/ui/list.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"
#include "supple/ui/widgets.h"
#include "supple/views/arrange.h"
#include "supple/views/envelope_lane.h"
#include "supple/views/tcp.h"
#include "ui_driver.h"

using namespace supple;
using gui::test::kUser;
using namespace supple::gui::test::arrange;

TEST_CASE("arrange clipboard: copy, cut, paste onto another channel, duplicate") {
    Fixture f;
    if (!f.ok) return;
    auto& g = f.view->gestures();
    const model::Id a = f.itemOnRow(0);
    const double len = f.item(a).length;
    g.select({a});
    // Copy, then paste at beat 200 onto row 1's channel: one undo step, selected.
    REQUIRE(g.copySelection());
    REQUIRE(g.canPaste());
    const model::Id row1 = f.view->trackLayout().rows()[1].track;
    auto steps = f.steps();
    REQUIRE(g.paste(200, row1));
    f.sync();
    REQUIRE(g.selection().size() == 1);
    const model::Id pasted = g.selection()[0];
    CHECK(pasted != a);
    CHECK(f.item(pasted).track == row1);
    CHECK(f.item(pasted).position == doctest::Approx(200));
    CHECK(f.item(pasted).length == doctest::Approx(len));
    CHECK(f.steps() == steps + 1);
    // Cut removes it; a paste brings it back as it was (from the copy's version).
    g.select({pasted});
    REQUIRE(g.cutSelection());
    f.sync();
    CHECK_FALSE(f.app->head().items.find(pasted));
    REQUIRE(g.paste(300));
    f.sync();
    REQUIRE(g.selection().size() == 1);
    CHECK(f.item(g.selection()[0]).track == row1);  // its own row (no target given)
    CHECK(f.item(g.selection()[0]).position == doctest::Approx(300));
    // Duplicate: right after itself, on the same track.
    const model::Id last = g.selection()[0];
    REQUIRE(g.duplicateSelection());
    f.sync();
    REQUIRE(g.selection().size() == 1);
    CHECK(f.item(g.selection()[0]).position == doctest::Approx(300 + len));
    CHECK(f.item(g.selection()[0]).track == f.item(last).track);
}

TEST_CASE("arrange item menu splits at the edit cursor and disables zero crossing for MIDI") {
    Fixture f;
    if (!f.ok) return;
    const auto audio = f.itemOnRow(0);
    const auto span = model::itemSpan(f.app->head(), f.item(audio));
    const double cursor = span.startSec + .25;
    f.view->setPlayhead(cursor);
    rightClick(f, onItem(f, audio, f.rectOf(audio).y + f.rectOf(audio).h / 2));
    auto* menu = f.root->find("item.menu");
    REQUIRE(menu);
    auto rows = ui::menuItems(*menu);
    REQUIRE(rows.size() > 7);
    CHECK(rows[menuIndex(f, "Split item at cursor")].label == "Split item at cursor");
    CHECK(rows[menuIndex(f, "Split item at prior zero crossing")].label ==
          "Split item at prior zero crossing");
    CHECK(rows[menuIndex(f, "Split item at prior zero crossing")].enabled);
    gui::test::snapshot(*f.root, "item-split-menu.png");
    // Export… is in the menu bar's Item menu.
    barMenu(f, audio);
    CHECK(ui::menuItems(*f.root->find("item.menu"))[menuIndex(f, "Export")].enabled);
    std::optional<model::Id> exported;
    f.view->gestures().onExport = [&](model::Id item) { exported = item; };
    pick(f, "Export");
    CHECK(exported == audio);
    rightClick(f, onItem(f, audio, f.rectOf(audio).y + f.rectOf(audio).h / 2));
    const auto count = f.app->head().items.size(), steps = f.steps();
    pick(f, "Split item at cursor");
    CHECK(f.app->head().items.size() == count + 1);
    CHECK(model::itemSpan(f.app->head(), f.item(audio)).endSec == doctest::Approx(cursor));
    CHECK(f.steps() == steps + 1);
    const auto midi = f.itemOnRow(1, true);
    rightClick(f, onItem(f, midi, f.rectOf(midi).y + f.rectOf(midi).h / 2));
    menu = f.root->find("item.menu");
    REQUIRE(menu);
    CHECK_FALSE(ui::menuItems(*menu)[menuIndex(f, "Split item at prior zero crossing")].enabled);
    const auto before = model::serializeProject(f.app->head());
    pick(f, "Split item at prior zero crossing");
    CHECK(f.root->find("item.menu"));  // a disabled entry does not activate
    CHECK(model::serializeProject(f.app->head()) == before);
    barMenu(f, midi);
    CHECK(
        ui::menuItems(*f.root->find("item.menu"))[menuIndex(f, "Export")].enabled);  // a MIDI file
}

TEST_CASE("arrange music code answers the MIDI item under the pointer or in the Item menu") {
    Fixture f;
    if (!f.ok) return;
    const auto midi = f.itemOnRow(1, true);
    std::optional<model::Id> selected;
    f.view->gestures().onAnswerMusic = [&](model::Id item) { selected = item; };
    rightClick(f, onItem(f, midi, f.rectOf(midi).y + f.rectOf(midi).h / 2));
    pick(f, "Answer with music code");
    CHECK(selected == midi);
    selected.reset();
    barMenu(f, midi);
    pick(f, "Answer with music code");
    CHECK(selected == midi);
}

TEST_CASE("arrange menu: update the scores that heard this recording from the item or the bar") {
    Fixture f;
    if (!f.ok) return;
    const auto lead = f.itemOnRow(0);
    std::optional<model::Id> selected;
    auto& g = f.view->gestures();
    g.recordingReaders = [&](model::Id id) -> std::size_t { return id == lead ? 3 : 0; };
    g.onUpdateMusic = [&](model::Id item) { selected = item; };
    rightClick(f, onItem(f, lead, f.rectOf(lead).y + f.rectOf(lead).h / 2));
    pick(f, "Scores using this recording (3)");
    CHECK(selected == lead);
    selected.reset();
    barMenu(f, lead);
    pick(f, "Scores using this recording (3)");
    CHECK(selected == lead);
}

TEST_CASE("the Item menu inserts a stretch marker at the cursor and skips MIDI") {
    Fixture f;
    if (!f.ok) return;
    const auto audio = f.itemOnRow(0), midi = f.itemOnRow(1, true);
    const auto take = *f.item(audio).activeTake;
    const auto span = model::itemSpan(f.app->head(), f.item(audio));
    f.view->setPlayhead(span.startSec + .25);
    auto& gestures = f.view->gestures();
    gestures.select({audio, midi});
    barMenu(f, audio);
    const auto* menu = f.root->find("item.menu");
    REQUIRE(menu);
    const auto rows = ui::menuItems(*menu);
    REQUIRE(rows.size() > 14);
    CHECK(rows[menuIndex(f, "Add stretch marker at cursor")].label ==
          "Add stretch marker at cursor");
    CHECK(rows[menuIndex(f, "Add stretch marker at cursor")].enabled);
    gui::test::snapshot(*f.root, "stretch-marker-menu.png");
    const auto steps = f.steps();
    pick(f, "Add stretch marker at cursor");
    const auto& markers = f.app->head().takes.find(take)->stretchMarkers;
    REQUIRE(markers.size() == 3);
    CHECK(markers[1].itemPos == .25);
    CHECK(f.steps() == steps + 1);
    CHECK(f.app->head().takes.find(*f.item(midi).activeTake)->stretchMarkers.empty());
    gestures.select({midi});
    barMenu(f, midi);
    menu = f.root->find("item.menu");
    REQUIRE(menu);
    CHECK_FALSE(ui::menuItems(*menu)[menuIndex(f, "Add stretch marker at cursor")].enabled);
    f.root->closePopups();
    gestures.select({audio});
    // One that is played like a tape takes markers, unless it is transposed as well.
    const auto offers = [&](const char* command, const std::string& args) {
        REQUIRE(f.dispatcher->execute({command, json::parse(args).value(), kUser}));
        f.sync();
        barMenu(f, audio);
        const bool enabled =
            ui::menuItems(*f.root->find("item.menu"))[menuIndex(f, "Add stretch marker at cursor")]
                .enabled;
        f.root->closePopups();
        REQUIRE(f.app->history().undo());
        f.sync();
        return enabled;
    };
    CHECK_FALSE(offers("item.set", R"({"locked":true,"item":")" + audio.str() + "\"}"));
    const std::string tape = R"({"preserve_pitch":false,"take":")" + take.str() + "\"";
    CHECK(offers("take.set", tape + "}"));
    CHECK_FALSE(offers("take.set", tape + R"(,"pitch":2})"));
    f.view->setPlayhead(span.endSec + 1);
    barMenu(f, audio);
    CHECK_FALSE(
        ui::menuItems(*f.root->find("item.menu"))[menuIndex(f, "Add stretch marker at cursor")]
            .enabled);
}

TEST_CASE("the Item menu says whether files were recorded together, and changes it") {
    Fixture f;
    if (!f.ok) return;
    std::vector<model::Id> items;
    for (const float level : {.1f, .2f, .3f}) {
        audio::AudioData tone;
        tone.channels.assign(1, std::vector<float>(24000, level));
        const auto file = f.dir / ("mic" + std::to_string(items.size()) + ".wav");
        REQUIRE(audio::writeWav(file, tone));
        const auto args = json::Value::object({{"track", f.item(f.itemOnRow(0)).track.str()},
                                               {"position", 100 + 4. * double(items.size())},
                                               {"audio_file", file.string()}});
        const auto added = requireValue(f.dispatcher->execute({"item.add", args, kUser}));
        items.push_back(*model::Id::parse(added.find("item")->asString()));
    }
    f.sync();
    auto& gestures = f.view->gestures();
    // What the row is for a selection, and then what clicking it did to the first file.
    const auto row = [&](std::vector<model::Id> selection) {
        gestures.select(selection);
        barMenu(f, selection.front());
        const auto rows = ui::menuItems(*f.root->find("item.menu"));
        const ui::MenuItem found = rows[menuIndex(f, "Recorded together")];
        f.root->closePopups();
        return std::pair(found.enabled, found.checked);
    };
    const auto click = [&](std::vector<model::Id> selection) {
        gestures.select(selection);
        barMenu(f, selection.front());
        pick(f, "Recorded together");
    };
    const std::pair off(true, false), on(true, true), none(false, false);
    CHECK(row({items[0]}) == none);
    CHECK(row({items[0], items[1]}) == off);
    CHECK(row({f.itemOnRow(1, true)}) == none);
    const auto steps = f.steps();
    click({items[0], items[1], f.itemOnRow(1, true)});  // MIDI has none
    CHECK(f.steps() == steps + 1);
    CHECK(row({items[0], items[1]}) == on);
    CHECK(row({items[0]}) == on);
    CHECK(row(items) == off);
    gestures.select({items[0], items[1]});
    barMenu(f, items[0]);
    gui::test::snapshot(*f.root, "recorded-together-menu.png");
    f.root->closePopups();
    click(items);
    CHECK(row(items) == on);
    click({items[2]});  // it alone leaves
    CHECK(row({items[2]}) == none);
    CHECK(row({items[0], items[1]}) == on);
    click({items[0], items[1]});
    CHECK(row({items[0], items[1]}) == off);
    CHECK(f.steps() == steps + 4);
}

TEST_CASE("arrange menu consolidates audio and heals compatible splits with shared enablement") {
    std::mutex mutex;
    std::condition_variable finished;
    bool done = false;
    Fixture f([&] {
        std::lock_guard lock(mutex);
        done = true;
        finished.notify_all();
    });
    if (!f.ok) return;
    const auto audio = f.itemOnRow(0), midi = f.itemOnRow(1, true);
    auto args = json::Value::object({{"item", audio.str()}});
    const auto span = model::itemSpan(f.app->head(), f.item(audio));
    args["at"] = f.app->head().timeMap->beatAt((span.startSec + span.endSec) / 2);
    auto split = requireValue(f.dispatcher->execute({"item.split", args, kUser}));
    const auto right = *model::Id::parse(split.find("right")->asString());
    f.sync();
    f.view->gestures().select({audio, right});
    rightClick(f, onItem(f, audio, f.rectOf(audio).y + f.rectOf(audio).h / 2));
    auto* menu = f.root->find("item.menu");
    REQUIRE(menu);
    auto rows = ui::menuItems(*menu);
    const auto consolidate = menuIndex(f, "Consolidate items");
    const auto heal = menuIndex(f, "Heal splits");
    CHECK(heal == consolidate + 1);
    CHECK(rows[consolidate].enabled);
    CHECK(rows[heal].enabled);
    gui::test::snapshot(*f.root, "consolidate-heal-menu.png");
    const auto steps = f.steps();
    pick(f, "Heal splits");
    CHECK(f.steps() == steps + 1);
    CHECK_FALSE(f.app->head().items.contains(right));
    CHECK(f.view->gestures().selection() == std::vector<model::Id>{audio});
    gui::AudioEdit edit(*f.commands);
    std::string status;
    f.notices.onSay = f.notices.onError = [&](const auto& text) { status = text; };
    f.view->gestures().onConsolidate = [&](const auto& selected) { edit.consolidate(selected); };
    rightClick(f, onItem(f, audio, f.rectOf(audio).y + f.rectOf(audio).h / 2));
    menu = f.root->find("item.menu");
    REQUIRE(menu);
    CHECK_FALSE(ui::menuItems(*menu)[menuIndex(f, "Heal splits")].enabled);
    pick(f, "Consolidate items");
    {
        std::unique_lock lock(mutex);
        finished.wait(lock, [&] { return done; });
    }
    f.dispatcher->flushJobEvents();
    edit.poll();
    f.sync();
    CHECK(status == "Items consolidated");
    CHECK(f.steps() == steps + 2);
    args = json::Value::object();
    args["item"] = midi.str();
    args["from"] = f.item(midi).takes.front().str();
    REQUIRE(f.dispatcher->execute({"take.add", args, kUser}));
    f.sync();
    f.view->gestures().select({midi});
    rightClick(f, onItem(f, midi, f.rectOf(midi).y + f.rectOf(midi).h / 2));
    menu = f.root->find("item.menu");
    REQUIRE(menu);
    rows = ui::menuItems(*menu);
    CHECK(rows[menuIndex(f, "Consolidate items")].enabled);  // layers its takes
    CHECK_FALSE(rows[menuIndex(f, "Heal splits")].enabled);
}

TEST_CASE(
    "arrange gestures: a right-click on an item opens its menu; Delete removes the selection") {
    Fixture f;
    if (!f.ok) return;
    auto& g = f.view->gestures();
    const model::Id midi = f.itemOnRow(0, true), audio = f.itemOnRow(0);
    const ui::Rect rm = f.rectOf(midi);
    const ui::Point on{rm.x + rm.w / 2, rm.y + rm.h / 2};
    f.rightClick(on);
    CHECK(g.selection() == std::vector<model::Id>{midi});  // the item under the pointer
    ui::Node* menu = f.root->find("item.menu");
    REQUIRE(menu);
    const auto before = f.steps();
    f.menuRow("item.menu", 4);  // Delete
    f.sync();
    CHECK_FALSE(f.app->head().items.find(midi));
    CHECK(f.app->head().items.find(audio));
    CHECK(f.steps() == before + 1);
    CHECK(g.selection().empty());
    // With several selected, Delete takes them all in one step.
    const model::Id a = f.itemOnRow(0), b = f.itemOnRow(1);
    g.select({a, b});
    const ui::Rect ra = f.rectOf(a);
    f.rightClick({ra.x + ra.w / 2, ra.y + ra.h / 2});
    REQUIRE(f.root->find("item.menu"));
    f.menuRow("item.menu", 4);
    f.sync();
    CHECK_FALSE(f.app->head().items.find(a));
    CHECK_FALSE(f.app->head().items.find(b));
    CHECK(f.steps() == before + 2);
    // A right-drag is still a marquee, not a menu.
    const ui::Rect lanes = f.view->lanesRect();
    f.drag({lanes.x + 4, f.view->rowRect(0).y + 4},
           {lanes.x + 200, f.view->rowRect(1).bottom() - 4}, {.button = 3});
    CHECK_FALSE(f.root->find("item.menu"));
}

TEST_CASE("arrange gestures: the menus paste where they open; the menu bar's has the rest") {
    Fixture f;
    if (!f.ok) return;
    auto& g = f.view->gestures();
    // Fit a seventh track into the fixture, just as in a compact saved session.
    f.view->trackLayout().setGlobalHeight(60);
    // Two MIDI items four bars apart on a new channel.
    auto exec = [&](const char* command, const char* args) {
        return requireValue(f.dispatcher->execute({command, json::parse(args).value(), kUser}));
    };
    const std::string track = exec("track.add", R"({"name":"Keys"})")["track"].asString();
    const std::string add =
        R"({"track":")" + track + R"(","bar":1,"notation":"voice k; 1: C4:q r:*"})";
    const model::Id one = *model::Id::parse(exec("item.add", add.c_str())["item"].asString());
    const std::string later =
        R"({"track":")" + track + R"(","bar":5,"notation":"voice k; 1: E4:q r:*"})";
    const model::Id two = *model::Id::parse(exec("item.add", later.c_str())["item"].asString());
    f.sync();
    // Copy the first, then Paste from the menu on empty space: at that beat, that track.
    const ui::Rect r1 = f.rectOf(one);
    f.rightClick({r1.x + 4, r1.y + r1.h / 2});
    REQUIRE(f.root->find("item.menu"));
    f.menuRow("item.menu", 1);  // Copy
    const ui::Rect r2 = f.rectOf(two);
    const ui::Point gap{r1.right() + (r2.x - r1.right()) / 2, r1.y + r1.h / 2};
    f.rightClick(gap);
    REQUIRE(f.root->find("arrange.space.menu"));
    f.menuRow("arrange.space.menu", 0);  // Paste, its one row
    REQUIRE(g.selection().size() == 1);
    const model::Id pasted = g.selection().front();
    CHECK(pasted != one);
    CHECK(f.item(pasted).track.str() == track);
    CHECK(f.item(pasted).position > f.item(one).position);
    // Several MIDI items combine with Consolidate items. The menu bar's Item
    // menu has the other entries, none of these.
    g.select({one, two});
    f.sync();
    f.rightClick({r1.x + 4, r1.y + r1.h / 2});
    const auto* menu = f.root->find("item.menu");
    REQUIRE(menu);
    std::vector<std::string> clicked;
    for (const auto& row : ui::menuItems(*menu)) clicked.push_back(row.label);
    CHECK(ui::menuItems(*menu)[menuIndex(f, "Consolidate items")].enabled);
    f.root->closePopups();
    const auto bar = g.itemBarMenu();
    CHECK(bar.front().label == "Export\u2026");
    for (const auto& row : bar)
        if (!row.separator)
            CHECK_MESSAGE(std::find(clicked.begin(), clicked.end(), row.label) == clicked.end(),
                          row.label);
}

TEST_CASE("arrange gestures: the Item menu sets how a MIDI take sounds against the song") {
    // Play as written, Follow the song's key or chords, and Bake into notes,
    // for an item whose heard take is MIDI.
    Fixture f;
    if (!f.ok) return;
    auto& g = f.view->gestures();
    auto exec = [&](const std::string& command, const std::string& args) {
        return requireValue(f.dispatcher->execute({command, json::parse(args).value(), kUser}));
    };
    const std::string track = exec("track.add", R"({"name":"Keys"})")["track"].asString();
    const model::Id midi = *model::Id::parse(
        exec("item.add", R"({"track":")" + track +
                             R"(","bar":1,"notation":"voice v; 1: C4:q E4:q G4:q C5:q"})")["item"]
            .asString());
    f.sync();
    std::vector<std::pair<model::Id, model::ClipFollow>> followed;
    std::vector<std::vector<model::Id>> baked;
    std::optional<std::string> refusal;
    g.onFollow = [&](model::Id item, model::ClipFollow follow) {
        followed.emplace_back(item, follow);
    };
    g.onBake = [&](const std::vector<model::Id>& items) { baked.push_back(items); };
    g.followRefusal = [&](model::Id) { return refusal; };
    g.select({midi});
    auto rows = [&] {
        std::map<std::string, const ui::MenuItem*> out;
        static std::vector<ui::MenuItem> held;
        held = g.itemBarMenu();
        for (const ui::MenuItem& m : held) out[m.label] = &m;
        return out;
    };
    {
        const auto r = rows();
        REQUIRE(r.contains("Play as written"));
        CHECK(r.at("Play as written")->checked);
        REQUIRE(r.contains("Follow the song's key"));
        CHECK(r.at("Follow the song's key")->enabled);
        CHECK(r.contains("Follow the song's chords"));
        REQUIRE(r.contains("Bake into notes"));
        CHECK_FALSE(r.at("Bake into notes")->enabled);  // nothing follows
    }
    barMenu(f, midi);
    pick(f, "Follow the song's key");
    REQUIRE(followed.size() == 1);
    CHECK(followed[0] == std::pair{midi, model::ClipFollow::Key});
    // A take that cannot follow says why, and Key and Chords are greyed.
    refusal = "no key in the song here";
    {
        const auto r = rows();
        REQUIRE(r.contains("Follow the song's key (no key in the song here)"));
        CHECK_FALSE(r.at("Follow the song's key (no key in the song here)")->enabled);
        CHECK(r.at("Play as written")->enabled);
    }
    refusal.reset();
    // Following: its entry is checked and Bake bakes it.
    const std::string take = f.app->head().items.find(midi)->activeTake->str();
    exec("take.set", R"({"take":")" + take + R"(","context":"1: key C major ~:w","follow":"key"})");
    f.sync();
    barMenu(f, midi);
    CHECK(ui::menuItems(*f.root->find("item.menu"))[menuIndex(f, "Follow the song's key")].checked);
    pick(f, "Bake into notes");
    REQUIRE(baked.size() == 1);
    CHECK(baked[0] == std::vector<model::Id>{midi});
    // An audio item has none of them.
    g.select({f.itemOnRow(0)});
    f.sync();
    CHECK_FALSE(rows().contains("Play as written"));
}

TEST_CASE("arrange gestures: the Item menu sets what items follow; a time item moves by beats") {
    Fixture f;
    if (!f.ok) return;
    auto& g = f.view->gestures();
    const model::Id audio = f.itemOnRow(0);
    barMenu(f, audio);
    REQUIRE(f.root->find("item.menu"));
    const double startSec = model::itemSpan(f.app->head(), f.item(audio)).startSec;
    pick(f, "Follow time");
    CHECK(f.item(audio).timebase == model::ItemTimebase::Time);
    CHECK(f.item(audio).position == doctest::Approx(startSec));  // seconds now, same place
    CHECK(g.selection() == std::vector<model::Id>{audio});
    // A drag still moves it by whole beats (snapped), now written in seconds.
    const ui::Rect moved = f.rectOf(audio);
    const float beat = f.beatPx();
    f.drag({moved.x + moved.w / 2, moved.y + moved.h / 2},
           {moved.x + moved.w / 2 + 2 * beat, moved.y + moved.h / 2});
    const model::Session& s = f.app->head();
    CHECK(model::itemSpan(s, f.item(audio)).startSec ==
          doctest::Approx(s.timeMap->secondsAt(s.timeMap->beatAt(startSec) + 2)).epsilon(1e-6));
    // The tempo halves: it stays at its seconds.
    const double before = model::itemSpan(s, f.item(audio)).startSec;
    REQUIRE(f.dispatcher->execute({"tempo.set",
                                   json::parse(R"({"points":[{"beat":0,"bpm":60}]})").value(),
                                   {cmd::Origin::Type::Ui, "gui", {}}}));
    f.sync();
    CHECK(model::itemSpan(f.app->head(), f.item(audio)).startSec == doctest::Approx(before));
}

TEST_CASE("clipboard channel offsets skip envelope rows and report missing targets") {
    Fixture f;
    REQUIRE(f.ok);
    auto& gestures = f.view->gestures();
    const auto a = f.itemOnRow(0), b = f.itemOnRow(1);
    const auto target = f.view->trackLayout().rows()[2].track;
    const auto next = f.view->trackLayout().rows()[3].track;
    const auto last = f.view->trackLayout().rows()[5].track;
    gestures.select({a, b});
    REQUIRE(gestures.copySelection());
    REQUIRE(f.dispatcher->execute(
        {"env.add",
         json::parse(R"({"track":")" + target.str() + R"(","param":"volume","points":[]})").value(),
         kUser}));
    f.sync();
    REQUIRE(gestures.paste(200, target));
    f.sync();
    REQUIRE(gestures.selection().size() == 2);
    CHECK(f.item(gestures.selection()[0]).track == target);
    CHECK(f.item(gestures.selection()[1]).track == next);
    std::string diagnostic;
    gestures.onError = [&](const Error& error) { diagnostic = error.message; };
    REQUIRE(gestures.paste(300, last));
    f.sync();
    REQUIRE(gestures.selection().size() == 1);
    CHECK(f.item(gestures.selection().front()).track == last);
    CHECK(diagnostic.find("dropped 1") != std::string::npos);
}

TEST_CASE("clipboard keeps a discarded redo version available until replaced") {
    Fixture f;
    if (!f.ok) return;
    const auto original = f.itemOnRow(0);
    auto& g = f.view->gestures();
    g.select({original});
    REQUIRE(g.duplicateSelection());
    f.sync();
    const auto copiedVersion = f.app->head().version;
    std::weak_ptr<const model::Session> weak = f.app->versions().pin(copiedVersion);
    REQUIRE(g.copySelection());
    REQUIRE(f.dispatcher->execute({"history.undo", json::Value::object(), kUser}));
    REQUIRE(f.dispatcher->execute(
        {"track.set", json::parse(R"({"track":"tr_1","name":"new edit"})").value(), kUser}));
    f.sync();
    REQUIRE(f.app->versions().version(copiedVersion));
    REQUIRE(g.paste(200));
    f.sync();
    CHECK(f.item(g.selection()[0]).position == 200);
    REQUIRE(g.copySelection());
    f.app->history().store().collectUnused();
    CHECK_FALSE(f.app->versions().version(copiedVersion));
    CHECK(weak.expired());
}

TEST_CASE("audio edits of an item and a clip detect missing hits, then commit the edit alone") {
    std::mutex mutex;
    std::condition_variable done;
    bool finished = false;
    Fixture f([&] {
        {
            std::lock_guard lock(mutex);
            finished = true;
        }
        done.notify_one();
    });
    if (!f.ok) return;
    audio::AudioData audio;
    audio.sampleRate = 48000;
    audio.channels.assign(1, std::vector<float>(48000));
    for (int at : {4800, 19200, 33600})
        for (int i = 0; i < 2400; ++i)
            audio.channels[0][static_cast<std::size_t>(at + i)] =
                static_cast<float>(.8 * std::exp(-double(i) / 400) * std::cos(double(i) * .08));
    const auto path = f.dir / "attacks.wav";
    REQUIRE(audio::writeWav(path, audio));
    auto args = json::Value::object(
        {{"track", f.item(f.itemOnRow(0)).track.str()}, {"audio_file", path.string()}});
    const auto add = [&](const char* command, const char* what) {
        const auto added = requireValue(f.dispatcher->execute({command, args, kUser}));
        return *model::Id::parse(added.find(what)->asString());
    };
    gui::AudioEdit edits(*f.commands);
    std::string message;
    f.notices.onSay = f.notices.onError = [&](const auto& text) { message = text; };
    const auto run = [&](model::Id owner, const char* operation) {
        const auto steps = f.steps();
        edits.run({owner}, operation, .5);
        {
            std::unique_lock lock(mutex);
            done.wait(lock, [&] { return finished; });
        }
        f.dispatcher->flushJobEvents();
        edits.poll();
        CHECK(f.steps() == steps + 2);
    };
    SUBCASE("slices of an item") {
        args["position"] = 0;
        const auto item = add("item.add", "item");
        const auto count = f.app->head().items.size();
        run(item, "slice");
        INFO(message);
        CHECK(f.app->head().items.size() == count + 3);
    }
    SUBCASE("a clip on the grid") {
        (void)requireValue(
            f.dispatcher->execute({"scene.add", *json::parse(R"({"name":"Verse"})"), kUser}));
        args["scene"] = "sc_1";
        const auto id = add("clip.add", "clip");
        run(id, "warp");
        CHECK(message == "Audio edit complete");
        const auto taken = [&] {
            return *f.app->head().takes.find(*f.app->head().clips.find(id)->activeTake);
        };
        // At 120 BPM the lines are a quarter of a second apart.
        REQUIRE(taken().stretchMarkers.size() == 4);
        for (std::size_t i = 0; i < 3; ++i)
            CHECK(std::abs(std::remainder(taken().stretchMarkers[i].itemPos, .25)) < 1e-9);
        const auto steps = f.steps();
        edits.run({id}, "reset", .5);
        CHECK(taken().stretchMarkers.empty());
        CHECK(f.steps() == steps + 1);
    }
}

TEST_CASE("Quantize audio asks for its grid, at any zoom, and the layout keeps the choice") {
    Fixture f;
    if (!f.ok) return;
    auto& g = f.view->gestures();
    const auto item = f.itemOnRow(0);
    std::vector<double> asked;
    g.onAudioEdit = [&](const auto& items, const std::string& operation, double grid) {
        CHECK(items == std::vector<model::Id>{item});
        CHECK(operation == "warp");
        asked.push_back(grid);
    };
    const auto choose = [&](const char* grid) {
        barMenu(f, item);
        pick(f, "Quantize audio…");
        auto* menu = dynamic_cast<ui::List*>(f.root->find("item.quantize.menu"));
        REQUIRE(menu);
        gui::test::snapshot(*f.root, "item-quantize-menu.png");
        const auto rows = ui::menuItems(*menu);
        std::string checked;
        std::optional<std::size_t> row;
        for (std::size_t i = 0; i < rows.size(); ++i) {
            if (rows[i].checked) checked += rows[i].label;
            if (rows[i].label == grid) row = i;
        }
        REQUIRE(row);
        const auto activate = menu->onActivate;  // closes (destroys) the menu
        activate(*row);
        f.sync();
        return checked;
    };
    auto viewport = f.view->viewport();
    for (const double zoom : {4.0, 400.0}) {
        viewport.pixelsPerSecond = zoom;
        f.view->setViewport(viewport);
        CHECK(choose("1/16") == "1/16");
    }
    CHECK(choose("1/8T") == "1/16");
    const json::Value layout = f.view->saveLayout();
    CHECK(choose("1/4") == "1/8T");
    CHECK(asked == std::vector<double>{.25, .25, 1.0 / 3, 1});
    // A screenset is a view of the song, not a choice of how to edit it.
    f.view->loadScreenLayout(f.view->saveScreenLayout());
    CHECK(g.audioGrid == 1);
    f.view->loadLayout(layout);
    CHECK(choose("1/16") == "1/8T");
}

TEST_CASE("quantized audio says how many hits are not on the grid") {
    Fixture f;
    if (!f.ok) return;
    audio::AudioData silence;
    silence.sampleRate = 48000;
    silence.channels.assign(1, std::vector<float>(96000));
    const auto path = f.dir / "flam.wav";
    REQUIRE(audio::writeWav(path, silence));
    auto args = json::Value::object({{"track", f.item(f.itemOnRow(0)).track.str()},
                                     {"audio_file", path.string()},
                                     {"position", 0}});
    auto added = requireValue(f.dispatcher->execute({"item.add", args, kUser}));
    const auto item = *model::Id::parse(added.find("item")->asString());
    requireValue(
        f.dispatcher->execute({"take.hits.set",
                               json::Value::object({{"take", f.item(item).activeTake->str()},
                                                    {"positions", json::Array{0.26, 0.28, 0.76}}}),
                               kUser}));
    gui::AudioEdit edits(*f.commands);
    std::string message;
    f.notices.onSay = f.notices.onError = [&](const auto& text) { message = text; };
    edits.run({item}, "warp", .5);
    CHECK(message ==
          "Audio edit complete. 1 hit is not on the grid: another hit is nearer to the same line, "
          "the line is outside the item, or the hit is on its start");
}

TEST_CASE("imported files are one undo step, and whoever asked hears how it went") {
    Fixture f;
    if (!f.ok) return;
    audio::AudioData tone;
    tone.channels.assign(2, std::vector<float>(24000, 0.2f));
    for (const char* name : {"x.aiff", "y.wav"}) REQUIRE(audio::writeWav(f.dir / name, tone));
    std::vector<std::string> said;
    f.notices.onSay = f.notices.onError = [&](const auto& text) { said.push_back(text); };
    gui::AudioEdit edits(*f.commands);
    const model::Id track = f.view->trackLayout().rows()[0].track;
    const auto items = f.app->head().items.size(), tracks = f.app->head().tracks.size();
    const auto steps = f.steps();
    edits.import({f.dir / "x.aiff", f.dir / "y.wav"}, track, 2);
    CHECK(edits.underway().starts_with("Importing 2 files…"));
    f.finish(edits);
    CHECK(said == std::vector<std::string>{"Imported 2 files"});
    CHECK(f.app->head().items.size() == items + 2);
    CHECK(f.app->head().tracks.size() == tracks + 1);
    CHECK(f.steps() == steps + 1);

    // Two microphones hear one sound.
    said.clear();
    std::minstd_rand random(1);
    for (const char* name : {"near.wav", "far.wav"}) {
        tone.channels.assign(1, std::vector<float>(96000));
        random.seed(1);
        const float level = name[0] == 'n' ? .5f : .1f;
        for (float& v : tone.channels[0]) v = level * float(random() % 1000) / 1000;
        REQUIRE(audio::writeWav(f.dir / name, tone));
    }
    edits.import({f.dir / "near.wav", f.dir / "far.wav"}, {}, 2);
    f.finish(edits);
    CHECK(said == std::vector<std::string>{"Imported 2 files. 2 files linked as one recording"});

    // A file's tempo changes how long the project's audio lasts in beats.
    said.clear();
    midi::Sequence tune;
    tune.ppq = 960;
    tune.length = 960;
    tune.notes = {{0, 960, 0, 60, 100, 0}};
    REQUIRE(writeFileAtomic(f.dir / "slow.mid", requireValue(midi::writeSmf(tune, {}, {{0, 90}}))));
    edits.import({f.dir / "slow.mid"}, {}, 0, {}, {.parts = false, .tempo = true});
    f.finish(edits);
    REQUIRE(said.size() == 1);
    INFO(said[0]);
    CHECK(said[0].find(". Audio plays at the speed it had") != std::string::npos);

    said.clear();
    edits.import({f.dir / "gone.wav"}, {}, 0);
    f.finish(edits);
    REQUIRE(said.size() == 1);
    CHECK(said[0].starts_with("Import: "));

    // One who waits for the answer says it, not the status line.
    said.clear();
    std::vector<std::string> heard;
    const auto hear = [&](const Status& s) { heard.push_back(s ? "ok" : s.error().code); };
    edits.import({f.dir / "y.wav"}, {}, 0, hear);
    f.finish(edits);
    edits.import({f.dir / "gone.wav"}, {}, 0, hear);
    f.finish(edits);
    edits.import({f.dir / "y.wav"}, model::Id{model::Kind::Track, 999}, 0, hear);
    edits.import({f.dir / "y.wav"}, {}, 0, hear);
    edits.cancel();
    f.finish(edits);
    CHECK(heard == std::vector<std::string>{"ok", "audio.open", "track.unknown", "job.cancelled"});
    CHECK(said.empty());
}

TEST_CASE("item jobs run side by side, say how far they are and are cancelled together") {
    Fixture f;
    if (!f.ok) return;
    const model::Id audio = f.itemOnRow(0), midi = f.itemOnRow(1, true);
    std::vector<std::string> said;
    f.notices.onSay = f.notices.onError = [&](const auto& text) { said.push_back(text); };
    gui::AudioEdit edits(*f.commands);
    CHECK(edits.underway().empty());
    edits.exportItem(audio, f.dir / "sound");
    edits.exportItem(midi, f.dir / "notes");
    edits.renderFx({audio}, {}, "take", false);
    CHECK(said == std::vector<std::string>{"Exporting…", "Exporting…", "Rendering with FX…"});
    said.clear();
    f.finish(edits);
    std::sort(said.begin(), said.end());
    REQUIRE(said.size() == 3);
    CHECK(said[0] == "Exported notes.mid");
    CHECK(said[1] == "Exported sound.wav");
    CHECK(said[2].starts_with("Rendered with FX"));
    CHECK(std::filesystem::exists(f.dir / "sound.wav"));
    CHECK(f.item(audio).takes.size() == 2);
    // A job that fails or is cancelled says so and leaves the song alone.
    said.clear();
    edits.renderFx({audio}, {}, "replace", false);
    const auto job = f.dispatcher->jobs().list()["jobs"].asArray().back()["job"].asString();
    REQUIRE(f.dispatcher->jobs().progress(job, 0.42, "Rendering items"));
    CHECK(edits.underway().starts_with("Rendering with FX… "));
    CHECK(edits.underway().ends_with("%"));
    edits.cancel();
    f.finish(edits);
    CHECK(said.back() == "Render cancelled");
    CHECK(f.item(audio).takes.size() == 2);
    said.clear();
    edits.exportItem(audio, f.dir / "sound.mid");
    CHECK(edits.underway().empty());
    REQUIRE(said.size() == 1);
    CHECK(said[0].starts_with("Export: "));
}
