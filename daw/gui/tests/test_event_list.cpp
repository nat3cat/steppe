// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The MIDI editor's event list: its rows, its inline edits and what it shares
// with the roll.
#include <doctest/doctest.h>
#include "midi_fixture.h"

#include <SDL3/SDL.h>

#include <iterator>
#include <set>

#include "midi/midi_editor.h"
#include "midi/midi_event_list.h"

using namespace supple;
using Fixture = gui::test::MidiFixture;
using gui::test::editEventCell;
using gui::test::eventCell;
using gui::test::showEventList;

namespace {

json::Value eventCcs(Fixture& f) {
    return f.exec("midi.notes", R"({"item":")" + f.item + R"("})")["cc"];
}

}  // namespace

TEST_CASE("MIDI event list: toggle, ordered rows, formatting and shared selection") {
    Fixture f;
    if (!f.ok) return;
    f.exec("midi.edit", R"({"item":")" + f.item + R"(","ops":[
      {"op":"cc.set","number":64,"channel":2,"points":[{"beat":0,"value":127}]},
      {"op":"cc.set","number":1,"points":[{"beat":0.5,"value":32}]}]})");
    showEventList(f);
    auto* events = f.editor->eventList();
    REQUIRE(events->list()->count() == 6);
    using Text = gui::MidiEventList::RowText;
    CHECK(events->rowText(0) == Text{"2.1.0", "Note", "1.0", "C4", "96", "1"});
    CHECK(events->rowText(1) == Text{"2.1.0", "CC 64", "", "64", "127", "2"});
    CHECK(events->rowText(2) == Text{"2.1.480", "CC 1", "", "1", "32", "1"});
    CHECK(events->rowText(3)[0] == "2.2.0");
    CHECK(events->rowText(3)[3] == "E4");
    CHECK_FALSE(f.root->find("midi.left")->visible);
    CHECK(f.root->find("midi.notation")->visible);
    f.click(eventCell(f, 3, gui::MidiEventList::Column::Pitch));
    CHECK(f.editor->state().selected == std::set<std::size_t>{1});
    REQUIRE(f.root->click("midi.list.toggle"));
    f.frame();
    CHECK_FALSE(f.root->find("midi.list")->visible);
    CHECK(f.root->find("midi.left")->visible);
    CHECK(f.editor->roll()->visible);
    CHECK(f.root->find("midi.notation")->visible);
    CHECK(f.editor->state().selected == std::set<std::size_t>{1});
    f.editor->state().selected = {2, 3};
    REQUIRE(f.root->click("midi.list.toggle"));
    f.frame();
    CHECK(events->list()->selected() == 4);
    f.snapshot("midi-event-list.png");
}

TEST_CASE(
    "MIDI event list: text edits each commit one version, invalid input and Escape commit none") {
    Fixture f;
    if (!f.ok) return;
    showEventList(f);
    using Col = gui::MidiEventList::Column;
    const auto initial = f.steps();
    editEventCell(f, 0, Col::Value, "110");
    CHECK(f.notes().asArray()[0]["velocity"].asInt() == 110);
    CHECK(f.steps() == initial + 1);
    editEventCell(f, 0, Col::Position, "2.1.480");
    CHECK(f.notes().asArray()[0]["start"].asDouble() == doctest::Approx(0.5));
    CHECK(f.steps() == initial + 2);
    editEventCell(f, 0, Col::Pitch, "C#4");
    CHECK(f.notes().asArray()[0]["pitch"].asInt() == 61);
    CHECK(f.steps() == initial + 3);
    editEventCell(f, 0, Col::Pitch, "62");
    CHECK(f.notes().asArray()[0]["pitch"].asInt() == 62);
    CHECK(f.steps() == initial + 4);
    editEventCell(f, 0, Col::Length, "1.240");
    CHECK(f.notes().asArray()[0]["length"].asDouble() == doctest::Approx(1.25));
    CHECK(f.steps() == initial + 5);
    for (const auto& bad : {std::pair{Col::Value, "128"},
                            {Col::Value, "-1"},
                            {Col::Position, "2.5.0"},
                            {Col::Position, "2.1.960"},
                            {Col::Position, "garbage"},
                            {Col::Length, "0.0"},
                            {Col::Pitch, "C#"},
                            {Col::Pitch, "9999999999999999"}}) {
        editEventCell(f, 0, bad.first, bad.second);
        CHECK(f.steps() == initial + 5);
        CHECK_FALSE(f.root->find("midi.list.status")->valueText().empty());
        f.root->key(SDLK_ESCAPE);
        f.frame();
    }
    editEventCell(f, 0, Col::Value, "64", false);
    CHECK(f.notes().asArray()[0]["velocity"].asInt() == 110);
    CHECK(f.steps() == initial + 5);
    CHECK_FALSE(f.root->find("midi.list.edit")->visible);
    f.exec("history.undo", "{}");
    f.frame();
    CHECK(f.editor->eventList()->rowText(0)[2] == "1.0");
}

TEST_CASE("MIDI event list: multi-row Delete and quarter-note addition") {
    Fixture f;
    if (!f.ok) return;
    f.exec("midi.edit", R"({"item":")" + f.item + R"(","ops":[
      {"op":"cc.set","number":1,"channel":2,"points":[{"beat":0.5,"value":32},{"beat":0.5010416667,"value":48}]},
      {"op":"cc.set","number":1,"points":[{"beat":0.5,"value":64}]}]})");
    showEventList(f);
    const auto initial = f.steps();
    using Col = gui::MidiEventList::Column;
    auto p = eventCell(f, 0, Col::Position);
    f.click(p);
    p = eventCell(f, 2, Col::Position);  // channel 2 CC
    f.click(p, {.mods = ui::kCtrl});
    f.root->key(SDLK_DELETE);
    f.frame();
    CHECK(f.notes().size() == 3);
    REQUIRE(eventCcs(f).size() == 2);
    CHECK(eventCcs(f).asArray()[0]["value"].asInt() == 64);
    CHECK(eventCcs(f).asArray()[1]["value"].asInt() == 48);  // adjacent tick survived
    CHECK(f.steps() == initial + 1);
    REQUIRE(f.root->click("midi.list.add"));
    f.frame();
    CHECK(f.notes().size() == 4);
    CHECK(f.notes().asArray()[0]["start"].asDouble() == 0);
    CHECK(f.notes().asArray()[0]["pitch"].asInt() == 60);
    CHECK(f.notes().asArray()[0]["velocity"].asInt() == 96);
    CHECK(f.notes().asArray()[0]["length"].asDouble() == 1);
    CHECK(f.editor->state().selected == std::set<std::size_t>{0});
    CHECK(f.steps() == initial + 2);
    // Add at a selected row, then delete all rows with a Shift selection.
    p = eventCell(f, 4, Col::Position);
    f.click(p);
    REQUIRE(f.root->click("midi.list.add"));
    f.frame();
    CHECK(f.notes().size() == 5);
    CHECK(f.notes().asArray()[2]["pitch"].asInt() == 60);
    CHECK(f.notes().asArray()[2]["start"].asDouble() == 2);
    CHECK(f.steps() == initial + 3);
    f.root->key(SDLK_HOME);
    f.root->key(SDLK_END, ui::kShift);
    f.root->key(SDLK_DELETE);
    f.frame();
    CHECK(f.notes().size() == 0);
    CHECK(eventCcs(f).size() == 0);
    CHECK(f.steps() == initial + 4);
}

TEST_CASE("MIDI event list: CC text edits preserve controller channels and neighbors") {
    Fixture f;
    if (!f.ok) return;
    f.exec("midi.edit", R"({"item":")" + f.item + R"(","ops":[
      {"op":"cc.set","number":11,"channel":3,"points":[{"beat":0.5,"value":32},{"beat":0.5010416667,"value":48}]}]})");
    showEventList(f);
    using Col = gui::MidiEventList::Column;
    const auto initial = f.steps();
    editEventCell(f, 1, Col::Value, "0");
    CHECK(eventCcs(f).asArray()[0]["value"].asInt() == 0);
    CHECK(eventCcs(f).asArray()[0]["channel"].asInt() == 3);
    CHECK(eventCcs(f).asArray()[1]["value"].asInt() == 48);
    CHECK(f.steps() == initial + 1);
    editEventCell(f, 1, Col::Position, "2.2.480");
    CHECK(eventCcs(f).asArray()[1]["beat"].asDouble() == doctest::Approx(1.5));
    CHECK(eventCcs(f).asArray()[0]["value"].asInt() == 48);
    CHECK(f.steps() == initial + 2);
    editEventCell(f, 3, Col::Pitch, "7");
    CHECK(eventCcs(f).asArray()[1]["number"].asInt() == 7);
    CHECK(eventCcs(f).asArray()[1]["channel"].asInt() == 3);
    CHECK(f.steps() == initial + 3);
}

TEST_CASE("MIDI event list: project meter, source offset and playrate, virtualization") {
    Fixture f;
    if (!f.ok) return;
    f.exec("timesig.set", R"({"bar":2,"meter":"3/8"})");
    auto take = f.app->head().items.find(*model::Id::parse(f.item))->activeTake;
    REQUIRE(take);
    f.exec("take.set", R"({"take":")" + take->str() + R"(","start_offset":0.5,"playrate":2})");
    showEventList(f);
    CHECK(f.editor->eventList()->rowText(1)[0] == "2.1.480");
    CHECK(f.editor->eventList()->rowText(1)[2] == "0.480");
    editEventCell(f, 1, gui::MidiEventList::Column::Position, "3.1.240");
    CHECK(f.notes().asArray()[3]["start"].asDouble() == doctest::Approx(1.625));
    CHECK(f.editor->state().selected == std::set<std::size_t>{3});
    auto ops = json::Value::array();
    for (int i = 0; i < 2000; ++i) {
        ops.push_back(json::Value::object(
            {{"op", "add"}, {"pitch", i % 128}, {"start", 2.0 + i / 8.0}, {"length", 0.25}}));
    }
    REQUIRE(f.editor->edit(std::move(ops)));
    f.frame();
    const auto* list = f.editor->eventList()->list();
    CHECK(list->count() == 2004);
    CHECK(list->rowsPainted() < 20);
    f.root->key(SDLK_END);
    f.frame();
    CHECK(list->selected() == 2003);
    CHECK(list->scroll() > 1000);
    CHECK(list->rowsPainted() < 20);
}

TEST_CASE("MIDI event list: stale inline edits and closing cannot target hidden rows") {
    Fixture f;
    if (!f.ok) return;
    showEventList(f);
    const auto p = eventCell(f, 0, gui::MidiEventList::Column::Value);
    f.click(p, {.clicks = 2});
    f.root->text("120");
    const auto initial = f.steps();
    f.exec("midi.edit",
           R"({"item":")" + f.item + R"(","ops":[{"op":"move","notes":[0],"beats":3.5}]})");
    // Another client edited before the next UI sync: refuse the stale index.
    f.root->key(SDLK_RETURN);
    CHECK(f.steps() == initial + 1);
    CHECK(f.notes().asArray()[3]["velocity"].asInt() == 96);
    CHECK_FALSE(f.root->find("midi.list.edit")->visible);
    CHECK_FALSE(f.root->find("midi.list.status")->valueText().empty());
    f.frame();
    f.root->focus(f.editor->eventList()->list());
    f.root->key(SDLK_HOME);
    f.editor->close();
    CHECK(f.root->focused() == nullptr);
    CHECK(f.editor->eventList()->list()->count() == 0);
    f.root->key(SDLK_DELETE);
    CHECK(f.steps() == initial + 1);
    REQUIRE(f.editor->open(f.item));
    f.frame();
    CHECK(f.editor->eventList()->list()->count() == 4);
    CHECK(f.editor->state().selected.empty());
}

TEST_CASE("MIDI external edits clear identity and reject a gesture before the next sync") {
    Fixture f;
    REQUIRE(f.ok);
    REQUIRE(f.editor->open(f.item));
    f.frame();
    f.editor->state().selected = {0};
    const auto version = f.editor->beginGesture();
    f.exec("midi.edit",
           R"({"item":")" + f.item + R"(","ops":[{"op":"add","pitch":58,"start":0,"length":1}]})");
    const auto external = f.app->head().version;
    json::Value ops = json::parse(R"([{"op":"remove","notes":[0]}])").value();
    auto result = f.editor->edit(std::move(ops), version);
    CHECK_FALSE(result);
    CHECK(f.app->head().version == external);
    CHECK(f.editor->state().selected.empty());
    CHECK(f.notes().size() == 5);
    f.editor->state().selected = {1};
    f.exec("midi.edit",
           R"({"item":")" + f.item + R"(","ops":[{"op":"velocity","notes":[1],"velocity":50}]})");
    f.frame();
    CHECK(f.editor->state().selected.empty());
}

TEST_CASE("event list: a double-click on empty space never edits the old selection") {
    Fixture f;
    REQUIRE(f.ok);
    showEventList(f);
    auto* list = f.root->find("midi.list.rows");
    REQUIRE(list);
    const auto b = list->bounds();
    f.click({b.x + 30, b.y + 8});
    const auto count = f.editor->eventList()->list()->count();
    const auto y = b.y + static_cast<float>(count) * 24 + 10;
    REQUIRE(y < b.bottom());
    f.pointer(ui::PointerEvent::Type::Down, {b.x + 30, y}, {.clicks = 2});
    CHECK_FALSE(f.root->find("midi.list.edit")->visible);
    CHECK(f.root->focused() != f.root->find("midi.list.edit"));
    f.pointer(ui::PointerEvent::Type::Up, {b.x + 30, y});
    f.pointer(ui::PointerEvent::Type::Down, {b.x + 30, b.y + 26 + 8}, {.clicks = 2});
    CHECK(f.root->find("midi.list.edit")->visible);
    CHECK(f.root->find("midi.list.edit")->valueText() == f.editor->eventList()->rowText(1)[0]);
}

TEST_CASE("MIDI editor: the roll and the event list refresh across equal-version projects") {
    Fixture f;
    REQUIRE(f.ok);
    auto old = f.dir / "old.json", next = f.dir / "next.json";
    REQUIRE(f.app->save(old));
    REQUIRE(f.app->newProject({}));
    auto t = f.exec("track.add", R"({"name":"New keys"})");
    auto it =
        f.exec("item.add", R"({"track":")" + t["track"].asString() +
                               R"(","position":4,"notation":"voice v; 1: D4:q F4:q A4:q D5:q"})");
    REQUIRE(it["item"].asString() == f.item);
    REQUIRE(f.app->save(next));
    REQUIRE(f.app->open(old));
    showEventList(f);
    auto version = f.app->head().version;
    REQUIRE(f.editor->state().notes[0].pitch == 60);
    REQUIRE(f.app->open(next));
    REQUIRE(f.app->head().version == version);
    f.frame();
    CHECK(f.editor->state().notes[0].pitch == 62);
    CHECK(f.editor->eventList()->rowText(0)[3] == "D4");
    auto gesture = f.editor->beginGesture();
    REQUIRE(f.app->open(old));
    auto ops = json::parse(R"([{"op":"velocity","notes":[0],"velocity":37}])").value();
    CHECK_FALSE(f.editor->edit(ops, gesture));
    CHECK(f.notes().asArray()[0]["velocity"].asInt() != 37);
}

TEST_CASE("MIDI editor: the event list of a split loop shows and edits the roll's positions") {
    // The List's Position column is a song position on the roll's axis. The
    // fixture's one-bar item (bar 2) looped over three bars and split at bar
    // 3: the right part plays C4 E4 G4 C5 on the beats of bar 3, and a
    // position typed there moves the note within the loop.
    Fixture f;
    if (!f.ok) return;
    f.exec("item.set", R"({"item":")" + f.item + R"(","length":12,"loop":true})");
    f.item = f.exec("item.split", R"({"item":")" + f.item + R"(","at":8})")["right"].asString();
    // A CC point on beat 2 of bar 3: item beat -3, source beat 1.
    f.exec("midi.edit",
           R"({"item":")" + f.item +
               R"(","ops":[{"op":"cc.set","number":1,"points":[{"beat":-3,"value":90}]}]})");
    auto loopLength = [&] {
        const auto owner = gui::midiOwner(f.app->head(), f.item);
        REQUIRE(owner);
        return owner->source->sequence.length;
    };
    const auto length = loopLength();
    showEventList(f);
    auto* events = f.editor->eventList();
    using Col = gui::MidiEventList::Column;
    // Rows: C4, E4, the CC, G4, C5.
    CHECK(events->rowText(0)[0] == "3.1.0");
    CHECK(events->rowText(1)[0] == "3.2.0");
    CHECK(events->rowText(2)[1] == "CC 1");
    CHECK(events->rowText(2)[0] == "3.2.0");
    CHECK(events->rowText(4)[0] == "3.4.0");
    auto engineStarts = [&](int pitch) {
        std::vector<double> out;
        const json::Value notes = f.notes();
        for (const json::Value& n : notes.asArray())
            if (n.find("pitch")->asInt() == pitch) out.push_back(n.find("start")->asDouble());
        return out;
    };
    // C4 typed one beat later moves one beat: source beat 1, drawn at 1.
    editEventCell(f, 0, Col::Position, "3.2.0");
    CHECK(engineStarts(60) == std::vector<double>{-3});
    const auto& s = f.editor->state();
    for (std::size_t i = 0; i < s.notes.size(); ++i)
        if (s.notes[i].pitch == 60) CHECK(s.notes[i].start == doctest::Approx(1));
    CHECK(events->rowText(0)[0] == "3.2.0");
    CHECK(loopLength() == length);
    // Rows: C4, E4, the CC (all on beat 2), G4, C5. The CC moves a beat.
    REQUIRE(events->rowText(2)[1] == "CC 1");
    editEventCell(f, 2, Col::Position, "3.3.0");
    REQUIRE(eventCcs(f).size() == 1);
    CHECK(eventCcs(f).asArray()[0]["beat"].asDouble() == doctest::Approx(-2));
    CHECK(eventCcs(f).asArray()[0]["value"].asInt() == 90);
    // Rows: C4, E4, G4 and the CC (beat 3), C5. Delete removes the CC.
    REQUIRE(events->rowText(3)[1] == "CC 1");
    auto p = eventCell(f, 3, Col::Position);
    f.click(p);
    f.root->key(SDLK_DELETE);
    f.frame();
    CHECK(eventCcs(f).size() == 0);
    CHECK(f.notes().size() == 4);
    // + Note at the selected C5 row (beat 4 of bar 3) adds C4 there: item
    // beat -1, source beat 3.
    p = eventCell(f, 3, Col::Position);
    f.click(p);
    REQUIRE(events->rowText(3)[3] == "C5");
    REQUIRE(f.root->click("midi.list.add"));
    f.frame();
    CHECK(engineStarts(60) == std::vector<double>{-3, -1});
    CHECK(loopLength() == length);
}
