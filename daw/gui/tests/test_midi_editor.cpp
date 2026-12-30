// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The MIDI editor driven like a user: the roll, its strip, the velocity and
// controller lanes and the notation pane, by pointer and keys through the
// root; the session read back through commands.
#include <doctest/doctest.h>
#include "midi_fixture.h"

#include <SDL3/SDL.h>

#include <chrono>
#include <cmath>
#include <iterator>
#include <optional>
#include <set>

#include "midi/midi_editor.h"
#include "midi/midi_event_list.h"
#include "supple/gui/png.h"
#include "supple/ui/popup.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/text_area.h"
#include "supple/ui/widgets.h"
#include "supple/views/chord_field.h"
#include "supple/views/lanes.h"
#include "supple/views/mouse_map.h"

using namespace supple;
using Fixture = gui::test::MidiFixture;
using gui::test::eventCell;
using gui::test::followTake;
using gui::test::near;
using gui::test::showEventList;

TEST_CASE("MIDI editor: notes take their item's colour; the title names the item") {
    Fixture f;
    if (!f.ok) return;
    const ui::Theme theme = ui::Theme::dark();
    auto same = [](ui::Color a, ui::Color b) { return a.r == b.r && a.g == b.g && a.b == b.b; };
    REQUIRE(f.editor->open(f.item));
    f.frame();
    REQUIRE(f.editor->state().color);
    const model::Session& s = f.app->head();
    const model::Item* item = s.items.find(*model::Id::parse(f.item));
    REQUIRE(item);
    const std::string track = item->track.str();
    const std::string given = s.tracks.find(item->track)->color;
    REQUIRE(theme.trackColor(given));  // a new track comes with a colour
    // The track's colour, as the item has in the arrangement: not the accent.
    CHECK(same(f.editor->state().color(theme), *theme.trackColor(given)));
    CHECK_FALSE(same(f.editor->state().color(theme), theme.color("accent")));
    // It follows the track, and the item's own colour wins over it.
    const char* other = given == "blue" ? "green" : "blue";
    REQUIRE(theme.trackColor(other));
    f.exec("track.set", R"({"track":")" + track + R"(","color":")" + other + R"("})");
    CHECK(same(f.editor->state().color(theme), *theme.trackColor(other)));
    f.exec("item.set", R"({"item":")" + f.item + R"(","color":")" + given + R"("})");
    CHECK(same(f.editor->state().color(theme), *theme.trackColor(given)));
    // Without a colour anywhere: the strip type's, as the arrangement draws it.
    f.exec("item.set", R"({"item":")" + f.item + R"(","color":""})");
    f.exec("track.set", R"({"track":")" + track + R"(","color":""})");
    const model::Item* now = f.app->head().items.find(*model::Id::parse(f.item));
    CHECK(same(f.editor->state().color(theme),
               views::Lanes::itemColor(theme, *now, f.app->head().tracks.find(now->track),
                                       model::StripType::Channel)));
    // The title names the item as the arrangement does; while it has no
    // name, by its track and bar (views::objectName), never its id.
    auto title = [&] { return f.root->find("midi.title")->valueText(); };
    f.editor->sync(f.now);
    f.frame();
    CHECK(title().find("Keys") != std::string::npos);
    CHECK(title().find("item at bar") != std::string::npos);
    CHECK(title().find(f.item) == std::string::npos);
    f.exec("item.set", R"({"item":")" + f.item + R"(","name":"Chords"})");
    f.editor->sync(f.now);
    f.frame();
    CHECK(title().find("Chords") != std::string::npos);
    CHECK(title().find(f.item) == std::string::npos);
}

TEST_CASE("MIDI editor: the strip over the roll numbers the project's bars, sparser zoomed out") {
    Fixture f;
    if (!f.ok) return;
    f.exec("timesig.set", R"({"bar":3,"meter":"3/4"})");
    REQUIRE(f.editor->open(f.item));  // the item starts at beat 4: bar 2
    f.frame();
    REQUIRE(f.root->find("midi.bars"));
    const ui::Rect strip = f.root->find("midi.bars")->bounds();
    const ui::Rect roll = f.editor->roll()->bounds();
    CHECK(strip.bottom() <= roll.y);  // above the roll, as wide as the keys and the roll
    CHECK(strip.h == doctest::Approx(24));
    // At 80 units a beat from the item's start: its own bar and the next two
    // (one of 3/4), by their project numbers.
    f.editor->state().pixelsPerBeat = 80;
    f.editor->state().scrollBeat = -0.25;
    f.root->damageAll();
    f.frame();
    CHECK(f.editor->barLabels() == std::vector<int>{2, 3, 4});
    // Zoomed all the way out from the song's start: 3/4 bars of 24 units
    // leave no room for every number, so every 2nd from bar 1 has one.
    f.editor->state().pixelsPerBeat = 8;
    f.editor->state().scrollBeat = -4;
    f.root->damageAll();
    f.frame();
    const std::vector<int>& bars = f.editor->barLabels();
    REQUIRE(bars.size() >= 4);
    CHECK(bars.front() == 1);
    for (std::size_t i = 1; i < bars.size(); ++i) CHECK(bars[i] == bars[i - 1] + 2);
    f.snapshot("midi-bar-strip.png");
}

TEST_CASE("MIDI editor: a double-click on the strip's chords edits them with the chord field") {
    Fixture f;
    if (!f.ok) return;
    REQUIRE(f.editor->open(f.item));  // the item starts at beat 4
    f.editor->state().pixelsPerBeat = 80;
    f.editor->state().scrollBeat = -0.25;
    f.exec("chord.set", R"({"at":4,"symbol":"Cmaj7"})");
    f.frame();
    const ui::Rect strip = f.root->find("midi.bars")->bounds();
    const float row = strip.y + 24 + 9;  // the chord row, under the bar numbers
    auto x = [&](double projectBeat) { return f.at(projectBeat - 4, 60).x; };
    auto chord = [&](double beat) { return views::chordSymbolAt(f.app->head(), beat); };
    auto type = [&](const char* text, int key) {
        f.root->frame(false);
        f.root->text(text);
        f.root->key(key);
        f.frame();
    };
    // On a chord's name: the ruler's chord field, holding it.
    f.click({x(4.1), row}, {.clicks = 2});
    REQUIRE(f.root->find("chord-field"));
    CHECK(f.root->find("chord-field")->valueText() == "Cmaj7");
    type("Dmin7", SDLK_RETURN);
    CHECK_FALSE(f.root->popupOpen());
    CHECK(chord(4) == "Dm7");
    // Away from a name: a chord at the grid beat there; Tab writes it and
    // moves on to the next bar.
    const double grid = f.editor->state().grid;
    REQUIRE(grid > 0);
    const double at = std::round(6.6 / grid) * grid;
    f.click({x(6.6), row}, {.clicks = 2});
    REQUIRE(f.root->find("chord-field"));
    CHECK(f.root->find("chord-field")->valueText().empty());
    type("G7", SDLK_TAB);
    CHECK(chord(at) == "G7");
    REQUIRE(f.root->find("chord-field"));
    type("C", SDLK_RETURN);
    CHECK(chord(8) == "C");  // bar 3
    CHECK(f.editor->chordLabels() == std::vector<std::string>{"Dm7", "G7", "C"});
}

TEST_CASE("MIDI editor: a chord name too long for its cell in the strip ends in an ellipsis") {
    Fixture f;
    if (!f.ok) return;
    REQUIRE(f.editor->open(f.item));  // the item starts at beat 4
    f.editor->state().pixelsPerBeat = 80;
    f.editor->state().scrollBeat = -0.25;
    f.exec("chord.set", R"({"at":4,"symbol":"Dm7"})");
    f.exec("chord.set", R"({"at":5,"symbol":"C#m7b5"})");
    f.exec("chord.set", R"({"at":5.375,"symbol":"F"})");  // a cell 30 units wide
    f.frame();
    const std::vector<std::string>& labels = f.editor->chordLabels();
    REQUIRE(labels.size() == 3);
    CHECK(labels[0] == "Dm7");
    CHECK(labels[1] != "C#m7b5");  // no glyph is cut
    CHECK(labels[1].rfind("C", 0) == 0);
    CHECK(labels[1].ends_with("\u2026"));
    CHECK(labels[2] == "F");
}

TEST_CASE("MIDI editor: the strip names the chords; rows outside the key's scale are shaded") {
    Fixture f;
    if (!f.ok) return;
    REQUIRE(f.editor->open(f.item));  // the item starts at beat 4
    f.editor->state().pixelsPerBeat = 80;
    f.editor->state().scrollBeat = -0.25;
    f.editor->state().topPitch = 76;
    f.frame();
    CHECK(f.root->find("midi.bars")->bounds().h == doctest::Approx(24));  // no chords yet
    // Whether a row is drawn on the dark ground at an item beat (between
    // grid lines, where no note is).
    auto dark = [&](double itemBeat, int pitch) {
        f.root->damageAll();
        f.frame();
        const gui::Image image = f.root->readBack();
        const float ratio = static_cast<float>(image.width) / f.window->width();
        const ui::Point p = f.at(itemBeat, pitch);
        const std::size_t i =
            (static_cast<std::size_t>(p.y * ratio) * static_cast<std::size_t>(image.width) +
             static_cast<std::size_t>(p.x * ratio)) *
            4;
        auto distance = [&](ui::Color c) {
            return std::abs(image.rgba[i] - c.r * 255) + std::abs(image.rgba[i + 1] - c.g * 255) +
                   std::abs(image.rgba[i + 2] - c.b * 255);
        };
        const ui::Theme theme = ui::Theme::dark();
        return distance(theme.color("ground")) < distance(theme.color("panel"));
    };
    // No key: the black keys' rows, as always.
    CHECK(dark(0.6, 70));        // A#4
    CHECK_FALSE(dark(0.6, 71));  // B4
    CHECK_FALSE(dark(0.6, 64));  // E4
    // Eb major from the song's start, A major from beat 6 (the item's beat 2).
    f.exec("key.set", R"({"at":0,"tonic":"Eb","scale":"major"})");
    f.exec("key.set", R"({"at":6,"tonic":"A","scale":"major"})");
    f.exec("chord.set", R"({"at":0,"symbol":"Ebmaj7"})");
    f.exec("chord.set", R"({"at":6,"symbol":"E7"})");
    f.exec("chord.set", R"({"at":7,"symbol":""})");
    f.frame();
    CHECK(f.root->find("midi.bars")->bounds().h == doctest::Approx(42));  // the chord row
    CHECK(f.root->find("midi.bars")->bounds().bottom() <= f.editor->roll()->bounds().y);
    CHECK(f.editor->chordLabels() == std::vector<std::string>{"Ebmaj7", "E7"});
    CHECK_FALSE(dark(0.6, 70));  // Bb is in Eb major
    CHECK(dark(0.6, 71));        // B is not
    CHECK(dark(0.6, 64));        // nor E
    CHECK_FALSE(dark(0.6, 63));  // Eb is
    CHECK_FALSE(dark(2.6, 64));  // in A major, E is
    CHECK(dark(2.6, 63));        // and D# is not
    CHECK_FALSE(dark(2.6, 68));  // G#
    // With the context gone the strip and the rows are as they were.
    for (const char* cmd : {R"({"at":0})", R"({"at":6})", R"({"at":7})"})
        f.exec("chord.remove", cmd);
    for (const char* cmd : {R"({"at":0})", R"({"at":6})"}) f.exec("key.remove", cmd);
    f.frame();
    CHECK(f.root->find("midi.bars")->bounds().h == doctest::Approx(24));
    CHECK(dark(0.6, 70));
    CHECK_FALSE(dark(0.6, 71));
}

TEST_CASE("MIDI editor: the key button makes drags and arrows move by scale degree") {
    Fixture f;
    if (!f.ok) return;
    REQUIRE(f.editor->open(f.item));  // at beat 4: C4 E4 G4 C5, a beat each
    auto& s = f.editor->state();
    s.pixelsPerBeat = 80;
    s.scrollBeat = -0.25;
    s.topPitch = 76;
    f.frame();
    ui::Toggle* key = f.editor->keyButton();
    REQUIRE(key);
    CHECK(f.root->find("midi.key") == key);
    // No key holds: the button says so and cannot be turned on.
    CHECK_FALSE(key->enabled);
    CHECK(key->valueText() == "off");
    f.exec("key.set", R"({"at":0,"tonic":"C","scale":"major"})");
    f.exec("key.set", R"({"at":6,"tonic":"A","scale":"major"})");  // the item's beat 2
    f.frame();
    CHECK(key->enabled);
    const ui::Rect box = key->bounds();
    f.click({box.x + box.w / 2, box.y + box.h / 2});
    REQUIRE(key->on());
    CHECK(s.degrees);
    f.snapshot("midi-key-button.png");
    auto pitch = [&](int i) { return static_cast<int>(f.notes().at(i).find("pitch")->asInt()); };
    auto n = f.steps();
    // Up: E4 to F4, one degree of C major, in one step; Down back.
    f.click(f.at(1.5, 64));
    REQUIRE(s.selected == std::set<std::size_t>{1});
    f.root->key(SDLK_UP, 0);
    f.frame();
    CHECK(pitch(1) == 65);
    CHECK(f.steps() == ++n);
    f.root->key(SDLK_DOWN, 0);
    f.frame();
    CHECK(pitch(1) == 64);
    CHECK(f.steps() == ++n);
    // A drag three rows up from C4 (to Eb4's row): the nearest scale pitch,
    // D4, as the preview showed it, one step.
    f.pointer(ui::PointerEvent::Type::Down, f.at(0.5, 60));
    f.pointer(ui::PointerEvent::Type::Move, f.at(0.5, 62));
    f.pointer(ui::PointerEvent::Type::Move, f.at(0.5, 63));
    CHECK(s.dDegrees == 1);
    f.pointer(ui::PointerEvent::Type::Up, f.at(0.5, 63));
    CHECK(pitch(0) == 62);
    CHECK(f.steps() == ++n);
    // G4 at the item's beat 2 is in A major's span, where G is not a scale
    // pitch: one degree up from it is G#4, in the preview and in the commit.
    f.pointer(ui::PointerEvent::Type::Down, f.at(2.5, 67));
    f.pointer(ui::PointerEvent::Type::Move, f.at(2.5, 68));
    CHECK(s.dDegrees == 1);
    f.pointer(ui::PointerEvent::Type::Up, f.at(2.5, 68));
    CHECK(pitch(2) == 68);
    CHECK(f.steps() == ++n);
    // Moved in time and up together: the degree counts in the key where the
    // note lands (D4 dragged into A major's span and to E4's row: one degree).
    // Halfway between two scale pitches, the note stays where it is.
    f.pointer(ui::PointerEvent::Type::Down, f.at(0.5, 62));
    f.pointer(ui::PointerEvent::Type::Move, f.at(1.5, 63));
    f.pointer(ui::PointerEvent::Type::Move, f.at(2.5, 63));
    CHECK(s.dDegrees == 0);  // D#: as near D as E
    f.pointer(ui::PointerEvent::Type::Move, f.at(2.5, 64));
    CHECK(s.dDegrees == 1);
    f.pointer(ui::PointerEvent::Type::Up, f.at(2.5, 64));
    // The notes come back in time order: find them by start and pitch.
    auto index = [&](double start, int p) -> std::optional<std::size_t> {
        for (std::size_t i = 0; i < s.notes.size(); ++i)
            if (std::abs(s.notes[i].start - start) < 1e-9 && s.notes[i].pitch == p) return i;
        return std::nullopt;
    };
    CHECK(index(2, 64));  // the dragged note
    CHECK(index(2, 68));
    CHECK(index(1, 64));
    CHECK(f.steps() == ++n);
    // The degree actions are there to bind; off, the arrows are semitones.
    REQUIRE(index(1, 64));
    s.selected = {*index(1, 64)};
    REQUIRE(f.actions->run("ui.midi.notes.degree_up"));
    f.frame();
    REQUIRE(index(1, 65));
    f.click({box.x + box.w / 2, box.y + box.h / 2});
    CHECK_FALSE(s.degrees);
    s.selected = {*index(1, 65)};
    f.root->focus(f.editor->roll());
    f.root->key(SDLK_UP, 0);
    f.frame();
    CHECK(index(1, 66));
    // Without a key the button goes dark and off.
    f.exec("key.remove", R"({"at":0})");
    f.exec("key.remove", R"({"at":6})");
    f.frame();
    CHECK_FALSE(key->enabled);
    CHECK_FALSE(s.degrees);
}

TEST_CASE("MIDI editor: Alt+E shows and hides it on the item it had last") {
    Fixture f;
    if (!f.ok) return;
    REQUIRE(f.actions->run("ui.midi.toggle"));  // never opened: the first MIDI item
    CHECK(f.editor->isOpen());
    CHECK(f.editor->state().item == f.item);
    REQUIRE(f.actions->run("ui.midi.toggle"));
    CHECK_FALSE(f.editor->isOpen());
    CHECK(f.actions->keysFor("ui.midi.toggle") == "Alt+E");
    CHECK(f.actions->key(SDLK_E, ui::kAlt, false));
    CHECK(f.editor->isOpen());
    // With no MIDI item left, it is refused and opens nothing.
    f.editor->close();
    f.exec("item.remove", R"({"item":")" + f.item + R"("})");
    CHECK_FALSE(f.actions->run("ui.midi.toggle"));
    CHECK_FALSE(f.editor->isOpen());
}

TEST_CASE("MIDI editor: hidden notation and dock controls release focus") {
    Fixture f;
    if (!f.ok) return;
    REQUIRE(f.editor->open(f.item));
    f.frame();
    auto* text = f.editor->notation();
    REQUIRE(text);
    REQUIRE(text->visibleInTree());
    f.root->focus(text);
    // Invoke the button without a pointer press moving focus away first.
    auto* toggle = dynamic_cast<ui::Button*>(f.root->find("midi.notation.toggle"));
    REQUIRE(toggle);
    toggle->onClick();
    CHECK(f.root->focused() == nullptr);
    const auto before = text->text();
    f.root->text("hidden");
    CHECK(text->text() == before);
    f.root->focus(f.root->find("midi.close"));
    f.editor->close();
    CHECK(f.root->focused() == nullptr);
}

TEST_CASE("MIDI CC lane edits only its displayed channel in one undo step") {
    Fixture f;
    if (!f.ok) return;
    f.exec("midi.edit", R"({"item":")" + f.item + R"(","ops":[
      {"op":"cc.set","number":1,"channel":1,"points":[{"beat":0,"value":10}]},
      {"op":"cc.set","number":1,"channel":2,"points":[{"beat":0,"value":20}]}]})");
    REQUIRE(f.editor->open(f.item));
    f.frame();
    const auto before = f.exec("midi.notes", R"({"item":")" + f.item + R"("})")["cc"];
    const auto steps = f.app->versions().history(1000).size();
    const auto bounds = f.root->find("midi.cc")->bounds();
    const ui::Point p{f.at(0.05, 60).x, bounds.y + bounds.h / 2};
    f.click(p);
    const auto after = f.exec("midi.notes", R"({"item":")" + f.item + R"("})")["cc"];
    REQUIRE(after.size() == 2);
    bool preserved = false;
    for (const auto& cc : after.asArray())
        if (const auto* channel = cc.find("channel"); channel && channel->asInt() == 2) {
            CHECK(cc.find("value")->asInt() == 20);
            preserved = true;
        }
    CHECK(preserved);
    CHECK(f.app->versions().history(1000).size() == steps + 1);
    f.exec("history.undo", "{}");
    CHECK(f.exec("midi.notes", R"({"item":")" + f.item + R"("})")["cc"] == before);
    f.frame();
    f.root->pointer({ui::PointerEvent::Type::Down, p, 3});
    f.root->pointer({ui::PointerEvent::Type::Up, p, 3});
    f.frame();
    const auto erased = f.exec("midi.notes", R"({"item":")" + f.item + R"("})")["cc"];
    REQUIRE(erased.size() == 1);
    CHECK(erased.asArray().front().find("channel")->asInt() == 2);
    CHECK(erased.asArray().front().find("value")->asInt() == 20);
    CHECK(f.app->versions().history(1000).size() == steps + 1);
    f.exec("history.undo", "{}");
    CHECK(f.exec("midi.notes", R"({"item":")" + f.item + R"("})")["cc"] == before);
}

TEST_CASE("MIDI editor: dragging the top border resizes the panel; double-click resets") {
    // Give the default height room to grow before the maximum is reached.
    Fixture f({}, 1100, 700);
    if (!f.ok) return;
    REQUIRE(f.editor->open(f.item));
    f.frame();
    ui::Node* panel = f.root->find("midi.editor");
    REQUIRE(panel);
    CHECK(panel->bounds().h == near(gui::MidiEditor::kDefaultHeight));

    // Up makes it taller, down shorter; one drag is one resize, no model edit.
    const auto version = f.app->head().version;
    ui::Point p = f.grip();
    f.drag(p, {p.x, p.y - 20});
    CHECK(panel->bounds().h == near(gui::MidiEditor::kDefaultHeight + 20));
    p = f.grip();
    f.drag(p, {p.x, p.y + 150});
    CHECK(panel->bounds().h == near(gui::MidiEditor::kDefaultHeight - 130));
    CHECK(f.editor->height() == near(gui::MidiEditor::kDefaultHeight - 130));
    CHECK(f.app->head().version == version);

    // Clamped: to the minimum, and to what leaves the window's top a strip.
    p = f.grip();
    f.drag(p, {p.x, p.y + 2000});
    CHECK(panel->bounds().h == near(gui::MidiEditor::kMinHeight));
    p = f.grip();
    f.drag(p, {p.x, -500});
    const float window = f.root->find("window")->bounds().h;
    CHECK(panel->bounds().h > window * 0.7f);
    CHECK(panel->bounds().h < window);
    CHECK(f.root->find("arrange")->bounds().h >= 100);
    CHECK(f.editor->height() == near(panel->bounds().h));

    // Double-click: the default again.
    f.pointer(ui::PointerEvent::Type::Down, f.grip(), {.clicks = 2});
    f.pointer(ui::PointerEvent::Type::Up, f.grip());
    CHECK(panel->bounds().h == near(gui::MidiEditor::kDefaultHeight));
    CHECK(f.editor->roll()->bounds().h > 100);
}

TEST_CASE("MIDI editor: the panel height persists, and a too-large one is shown clamped") {
    Fixture f;
    if (!f.ok) return;
    REQUIRE(f.editor->open(f.item));
    f.frame();
    f.editor->setHeight(300);
    json::Value saved = f.editor->saveLayout();
    CHECK(saved.find("height")->asDouble() == near(300));
    f.editor->setHeight(200);
    f.editor->loadLayout(saved);
    f.frame();
    CHECK(f.root->find("midi.editor")->bounds().h == near(300));
    // Junk is ignored; an oversized height (a smaller window than the one it
    // was saved in) is clamped to what fits.
    f.editor->loadLayout(json::parse(R"({"height":"tall"})").value());
    CHECK(f.editor->height() == near(300));
    f.editor->loadLayout(json::parse(R"({"height":99999})").value());
    f.frame();
    const float window = f.root->find("window")->bounds().h;
    CHECK(f.root->find("midi.editor")->bounds().h < window);
    CHECK(f.root->find("arrange")->bounds().h >= 100);
    CHECK(f.editor->height() > window);  // the preference stays for a larger window
}

TEST_CASE("MIDI editor: at minimum height lanes scroll while the ruler and roll stay in place") {
    Fixture f({}, 580, 420);
    if (!f.ok) return;
    REQUIRE(f.editor->open(f.item));
    f.editor->setHeight(gui::MidiEditor::kMinHeight);
    f.frame();
    auto* view = dynamic_cast<ui::ScrollView*>(f.root->find("midi.lanes.view"));
    REQUIRE(view);
    const auto grid = f.editor->roll()->bounds();
    const auto lanes = view->bounds();
    CHECK(grid.h > 30);
    CHECK(lanes.h > 30);
    CHECK(lanes.y >= grid.bottom());
    CHECK(lanes.bottom() <= f.root->find("midi.editor")->bounds().bottom());
    REQUIRE(view->contentHeight() > lanes.h);
    f.wheel({lanes.x + 10, lanes.y + 5}, -3, 0);
    CHECK(view->scroll() > 0);
    CHECK(f.editor->roll()->bounds().y == grid.y);
    CHECK(f.editor->roll()->bounds().h == grid.h);
    f.editor->setHeight(300);
    f.frame();
    CHECK(view->scroll() == 0);
    CHECK(view->content().bounds().w == view->bounds().w);
}

TEST_CASE("MIDI editor: Alt+wheel zooms the rows around the pointer's pitch") {
    Fixture f;
    if (!f.ok) return;
    REQUIRE(f.editor->open(f.item));
    f.frame();
    auto& s = f.editor->state();
    const unsigned alt = ui::kAlt;
    const double beat = s.scrollBeat, ppb = s.pixelsPerBeat;
    const ui::Rect b = f.editor->roll()->bounds();
    const ui::Point at{b.x + 200, b.y + 90};
    auto pitchAt = [&](float y) {
        return s.topPitch - static_cast<double>((y - b.y) / s.rowHeight);
    };
    const double pitch = pitchAt(at.y);
    const float before = s.rowHeight;

    f.wheel(at, 3, alt);
    CHECK(s.rowHeight > before);
    CHECK(pitchAt(at.y) == near(pitch));  // the pointer's pitch stays under it
    CHECK(s.scrollBeat == near(beat));    // rows only: the time axis is untouched
    CHECK(s.pixelsPerBeat == near(ppb));
    f.wheel(at, -3, alt);
    CHECK(s.rowHeight == near(before));
    CHECK(pitchAt(at.y) == near(pitch));

    // Clamped both ways.
    f.wheel(at, 100, alt);
    CHECK(s.rowHeight == near(gui::MidiEditor::kMaxRowHeight));
    f.wheel(at, -200, alt);
    CHECK(s.rowHeight == near(gui::MidiEditor::kMinRowHeight));
    f.wheel(at, 100, alt);

    // Over the keys and the velocity lane too (anywhere in the editor); on the
    // roll the plain wheel zooms time instead, and Ctrl scrolls pitch.
    s.rowHeight = 12;
    const ui::Rect keys = f.root->find("midi.keys")->bounds();
    f.wheel({keys.x + 10, keys.y + 40}, 2, alt);
    CHECK(s.rowHeight > 12);
    s.rowHeight = 12;
    const ui::Rect vel = f.root->find("midi.velocity")->bounds();
    f.wheel({vel.x + 200, vel.y + 20}, 2, alt);
    CHECK(s.rowHeight > 12);
    s.rowHeight = 12;
    f.wheel(at, 2, 0);
    CHECK(s.rowHeight == near(12));
    CHECK(s.pixelsPerBeat > ppb);
    const double top = s.topPitch;
    f.wheel(at, 1, ui::kCtrl);
    CHECK(s.rowHeight == near(12));
    CHECK(s.topPitch == near(top + 3));
    f.snapshot("midi-editor-row-zoom.png");
}

TEST_CASE("MIDI editor: the wheel follows the mouse map") {
    Fixture f;
    if (!f.ok) return;
    REQUIRE(f.editor->open(f.item));
    f.root->frame(false);
    gui::RollState& s = f.editor->state();
    views::MouseMap map;
    REQUIRE(map.set("midi.wheel", 0, "zoom_rows"));
    REQUIRE(map.set("midi.wheel", ui::kShift, "zoom"));
    f.editor->setMouseMap(&map);
    s.rowHeight = 12;
    const ui::Rect b = f.editor->roll()->bounds();
    const double ppb = s.pixelsPerBeat;
    f.wheel({b.x + 200, b.y + 90}, 2, 0);  // plain zooms the rows now, not time
    CHECK(s.rowHeight > 12);
    s.rowHeight = 12;
    const ui::Rect keys = f.root->find("midi.keys")->bounds();
    f.wheel({keys.x + 10, keys.y + 40}, 2, 0);  // over the keys too
    CHECK(s.rowHeight > 12);
    f.wheel({b.x + 200, b.y + 90}, 2, ui::kShift);
    CHECK(s.pixelsPerBeat > ppb);
    f.editor->setMouseMap(nullptr);
    s.rowHeight = 12;
    const double zoomed = s.pixelsPerBeat;
    f.wheel({b.x + 200, b.y + 90}, 1, 0);  // the defaults again: plain zooms time
    CHECK(s.pixelsPerBeat > zoomed);
    CHECK(s.rowHeight == near(12));
}

TEST_CASE("MIDI editor: the plain wheel scrolls pitch over the keys and zooms time over the roll") {
    Fixture f;
    if (!f.ok) return;
    REQUIRE(f.editor->open(f.item));
    f.frame();
    auto& s = f.editor->state();
    const ui::Rect b = f.editor->roll()->bounds();
    const ui::Rect keys = f.root->find("midi.keys")->bounds();
    const ui::Point overKeys{keys.x + 10, keys.y + 40};
    const ui::Point overRoll{b.x + 200, b.y + 90};
    s.topPitch = 84;
    const double beat = s.scrollBeat, ppb = s.pixelsPerBeat;
    const float rows = s.rowHeight;

    // Over the keyboard on the left: plain wheel scrolls pitch (three keys a
    // notch, up showing higher notes; fractional trackpad deltas in proportion).
    // Time, zoom and row height stay put.
    f.wheel(overKeys, 1, 0);
    CHECK(s.topPitch == near(87));
    f.wheel(overKeys, -2, 0);
    CHECK(s.topPitch == near(81));
    f.wheel(overKeys, 0.5f, 0);
    CHECK(s.topPitch == near(82.5));
    CHECK(s.scrollBeat == near(beat));
    CHECK(s.pixelsPerBeat == near(ppb));
    CHECK(s.rowHeight == near(rows));

    // Clamped to the roll's pitch range both ways.
    f.wheel(overKeys, 100, 0);
    CHECK(s.topPitch == near(127));
    f.wheel(overKeys, -100, 0);
    CHECK(s.topPitch == near(12));
    s.topPitch = 60;

    // Ctrl+wheel over the keys also scrolls pitch; Alt+wheel zooms rows.
    f.wheel(overKeys, 1, ui::kCtrl);
    CHECK(s.topPitch == near(63));
    f.wheel(overKeys, -1, ui::kCtrl);
    CHECK(s.topPitch == near(60));
    f.wheel(overKeys, 2, ui::kAlt);
    CHECK(s.rowHeight > rows);
    s.rowHeight = rows;
    s.topPitch = 60;

    // Over the piano roll grid: plain wheel keeps zooming in time around the
    // pointer, sideways wheel scrolls time, Shift scrolls time, Ctrl scrolls pitch.
    const double under = beat + static_cast<double>(overRoll.x - b.x) / ppb;
    f.wheel(overRoll, 2, 0);
    CHECK(s.pixelsPerBeat > ppb);
    CHECK(s.scrollBeat + static_cast<double>(overRoll.x - b.x) / s.pixelsPerBeat == near(under));
    CHECK(s.topPitch == near(60));
    s.pixelsPerBeat = ppb;
    s.scrollBeat = beat;

    f.wheel(overRoll, 0, 0, -1);
    CHECK(s.scrollBeat > beat);
    CHECK(s.topPitch == near(60));
    s.scrollBeat = beat;

    f.wheel(overRoll, -1, ui::kShift);
    CHECK(s.scrollBeat > beat);
    CHECK(s.topPitch == near(60));
    s.scrollBeat = beat;

    f.wheel(overRoll, 1, ui::kCtrl);
    CHECK(s.topPitch == near(63));
    s.topPitch = 60;

    // Not over the velocity lane, which has no pitches.
    const ui::Rect vel = f.root->find("midi.velocity")->bounds();
    f.wheel({vel.x + 200, vel.y + 20}, 1, 0);
    CHECK(s.topPitch == near(60));
    CHECK(s.pixelsPerBeat == near(ppb));
}

TEST_CASE("MIDI editor: an empty roll can marquee without a note anchor") {
    Fixture f;
    if (!f.ok) return;
    f.exec("midi.edit",
           R"({"item":")" + f.item + R"(","ops":[{"op":"remove","notes":[0,1,2,3]}]})");
    REQUIRE(f.editor->open(f.item));
    f.frame();
    const auto version = f.app->head().version;
    f.drag(f.at(0.5, 60), f.at(2, 64));
    CHECK(f.editor->state().notes.empty());
    CHECK(f.editor->state().selected.empty());
    CHECK(f.app->head().version == version);
}

TEST_CASE("MIDI editor: the wheel under a note drag leaves the note under the pointer") {
    Fixture f;
    if (!f.ok) return;
    using T = ui::PointerEvent::Type;
    f.exec("midi.edit",
           R"({"item":")" + f.item + R"(","ops":[{"op":"remove","notes":[0,1,2,3]}]})");
    f.exec("midi.edit",
           R"({"item":")" + f.item + R"(","ops":[{"op":"add","pitch":60,"start":1,"length":1}]})");
    REQUIRE(f.editor->open(f.item));
    f.frame();
    auto& state = f.editor->state();
    const ui::Rect roll = f.editor->roll()->bounds();
    const ui::Point body = f.at(1.5, 60), to{body.x + 40, body.y};
    const auto beatAt = [&](float x) {
        return state.scrollBeat + static_cast<double>(x - roll.x) / state.pixelsPerBeat;
    };
    const auto pinned = [&] { return std::abs(1.5 + state.dBeats - beatAt(to.x)); };
    f.pointer(T::Down, body);
    f.pointer(T::Move, to);
    REQUIRE(pinned() <= state.grid / 2);
    const double beats = state.dBeats, scroll = state.scrollBeat;
    f.wheel(to, 0, 0, -4);  // in time
    REQUIRE(state.scrollBeat > scroll);
    CHECK(state.dBeats > beats);
    CHECK(pinned() <= state.grid / 2);
    const double top = state.topPitch;
    f.wheel(to, -3, ui::kCtrl);  // over the pitches
    REQUIRE(state.topPitch != top);
    const auto rows = std::lround(state.topPitch - top);
    CHECK(state.dPitch == rows);
    f.wheel(to, 2, 0);  // a zoom
    CHECK(pinned() <= state.grid / 2);
    const double moved = state.dBeats;
    f.pointer(T::Up, to);
    REQUIRE(state.notes.size() == 1);
    CHECK(state.notes[0].start == doctest::Approx(1 + moved));
    CHECK(state.notes[0].pitch == 60 + rows);
}

TEST_CASE("MIDI editor: a note held at the roll's edge scrolls the roll and goes with it") {
    Fixture f;
    if (!f.ok) return;
    using T = ui::PointerEvent::Type;
    f.exec("midi.edit",
           R"({"item":")" + f.item + R"(","ops":[{"op":"remove","notes":[0,1,2,3]}]})");
    f.exec("midi.edit",
           R"({"item":")" + f.item + R"(","ops":[{"op":"add","pitch":60,"start":1,"length":1}]})");
    REQUIRE(f.editor->open(f.item));
    f.frame();
    auto& state = f.editor->state();
    REQUIRE(state.notes.size() == 1);
    const ui::Rect roll = f.editor->roll()->bounds();
    const ui::Point body = f.at(1.5, 60);
    REQUIRE(roll.contains(body));
    // In the middle of the roll a drag scrolls nothing.
    f.pointer(T::Down, body);
    f.pointer(T::Move, {body.x + 30, body.y});
    CHECK_FALSE(f.editor->autoScrolling());
    CHECK_FALSE(f.editor->autoScroll(1.0));
    // Held at the right edge the roll scrolls on and the note, still under
    // the pointer, is later each time; further out is faster.
    const double scroll = state.scrollBeat, pitches = state.topPitch;
    f.pointer(T::Move, {roll.right() - 4, body.y});
    REQUIRE(f.editor->autoScrolling());
    const double before = state.dBeats;
    CHECK(f.editor->autoScroll(0.5));
    const double once = state.scrollBeat;
    CHECK(once > scroll);
    CHECK(state.dBeats > before);
    f.pointer(T::Move, {roll.right() + 60, body.y});
    CHECK(f.editor->autoScroll(0.5));
    CHECK(state.scrollBeat - once > once - scroll);
    CHECK(state.topPitch == pitches);  // the pitches stayed
    // The loop's pass steps it by the time since the pass before, and by no
    // more than the cap: a frame that stalled for two seconds is a short
    // step, not a jump. The first pass of a scroll only starts the clock,
    // however long ago the pass before it was.
    {
        using namespace std::chrono;
        const ui::Point edge{roll.right() + 60, body.y};
        f.pointer(T::Move, {roll.x + roll.w / 2, body.y});  // inside: the scroll ends
        REQUIRE_FALSE(f.editor->autoScrolling());
        f.now += seconds(10);
        const double s0 = state.scrollBeat;
        f.pointer(T::Move, edge);  // at the edge again, and the new scroll's first pass
        REQUIRE(f.editor->autoScrolling());
        CHECK(state.scrollBeat == s0);
        f.editor->sync(f.now += milliseconds(25));
        const double step = state.scrollBeat - s0;
        CHECK(step > 0);
        f.editor->sync(f.now += seconds(2));
        CHECK(state.scrollBeat - s0 == doctest::Approx(3 * step));
    }
    // Back inside it stops, and the note lands where the pointer is.
    const ui::Point inside{roll.x + roll.w / 2, body.y};
    f.pointer(T::Move, inside);
    CHECK_FALSE(f.editor->autoScrolling());
    const double held = state.scrollBeat, moved = state.dBeats;
    CHECK_FALSE(f.editor->autoScroll(1.0));
    CHECK(state.scrollBeat == held);
    CHECK(moved > 1.0);
    f.pointer(T::Up, inside);
    f.frame();
    REQUIRE(state.notes.size() == 1);
    CHECK(state.notes[0].start == doctest::Approx(1 + moved));
    CHECK(state.notes[0].pitch == 60);
    CHECK_FALSE(f.editor->autoScrolling());

    // Rows: a move held at the bottom scrolls down the keys; changing a
    // note's length there does not.
    const double top = state.topPitch;
    const ui::Point again = f.at(state.notes[0].start + 0.5, 60);
    REQUIRE(roll.contains(again));
    f.pointer(T::Down, again);
    f.pointer(T::Move, {again.x, roll.bottom() - 3});
    REQUIRE(f.editor->autoScrolling());
    CHECK(f.editor->autoScroll(0.25));
    CHECK(state.topPitch < top);
    f.pointer(T::Cancel, {again.x, roll.bottom() - 3});
    f.root->capture(nullptr);
    CHECK_FALSE(f.editor->autoScrolling());  // a drag given up scrolls no more
    state.topPitch = top;
    state.scrollBeat = state.notes[0].start - 1;
    f.frame();
    const ui::Point end{f.at(state.notes[0].start + 1, 60).x - 2, f.at(0, 60).y};
    REQUIRE(roll.contains(end));
    f.pointer(T::Down, end);
    f.pointer(T::Move, {end.x - 20, roll.bottom() - 3});
    CHECK(state.drag == gui::RollState::Drag::ResizeEnd);
    CHECK_FALSE(f.editor->autoScrolling());
    f.pointer(T::Cancel, {end.x - 20, roll.bottom() - 3});
    f.root->capture(nullptr);

    // Leftwards the roll stops half a beat before the item's start (a
    // marquee from empty space, held at the left edge).
    state.scrollBeat = 1.0;
    f.frame();
    const ui::Point empty{roll.x + roll.w / 2, roll.y + roll.h / 2};
    f.pointer(T::Down, empty);
    f.pointer(T::Move, {roll.x + 3, empty.y - 20});
    REQUIRE(state.drag == gui::RollState::Drag::Marquee);
    REQUIRE(f.editor->autoScrolling());
    CHECK(f.editor->autoScroll(10.0));
    CHECK(state.scrollBeat == -0.5);
    CHECK_FALSE(f.editor->autoScroll(1.0));  // nothing more to scroll
    CHECK(state.scrollBeat == -0.5);
    f.pointer(T::Cancel, {roll.x + 3, empty.y - 20});
    f.root->capture(nullptr);
}

TEST_CASE("MIDI editor: selected notes painted on top win overlapping hit tests") {
    Fixture f;
    if (!f.ok) return;
    f.exec("midi.edit",
           R"({"item":")" + f.item +
               R"(","ops":[{"op":"add","pitch":60,"start":0,"length":1,"velocity":40}]})");
    REQUIRE(f.editor->open(f.item));
    f.frame();
    auto& state = f.editor->state();
    REQUIRE(state.notes.size() == 5);
    state.selected = {0};
    f.frame();
    f.pointer(ui::PointerEvent::Type::Down, f.at(0.4, 60));
    CHECK(state.selected == std::set<std::size_t>{0});
    f.pointer(ui::PointerEvent::Type::Up, f.at(0.4, 60));
    CHECK(state.selected == std::set<std::size_t>{0});
    // A note's ends set its length and say so; its body keeps the arrow.
    f.pointer(ui::PointerEvent::Type::Move, f.at(0.4, 60));
    CHECK(f.root->cursor() == ui::Cursor::Arrow);
    f.pointer(ui::PointerEvent::Type::Move, {f.at(1, 60).x - 2, f.at(1, 60).y});
    CHECK(f.root->cursor() == ui::Cursor::ResizeHorizontal);
    f.pointer(ui::PointerEvent::Type::Move, {f.at(0, 60).x + 2, f.at(0, 60).y});
    CHECK(f.root->cursor() == ui::Cursor::ResizeHorizontal);
}

TEST_CASE("MIDI editor: external note removal cancels a captured drag") {
    Fixture f;
    if (!f.ok) return;
    REQUIRE(f.editor->open(f.item));
    f.frame();
    const ui::Point start = f.at(3.5, 72);
    f.pointer(ui::PointerEvent::Type::Down, start);
    REQUIRE(f.editor->state().drag == gui::RollState::Drag::Move);
    f.exec("midi.edit", R"({"item":")" + f.item + R"(","ops":[{"op":"remove","notes":[3]}]})");
    f.frame();
    CHECK(f.editor->state().drag == gui::RollState::Drag::None);
    const auto version = f.app->head().version;
    f.pointer(ui::PointerEvent::Type::Move, {start.x + 20, start.y - 12});
    f.pointer(ui::PointerEvent::Type::Up, {start.x + 20, start.y - 12});
    CHECK(f.app->head().version == version);
    CHECK(f.notes().size() == 3);
}

TEST_CASE("MIDI editor: closing cancels velocity and CC previews before reopening") {
    Fixture f;
    if (!f.ok) return;
    REQUIRE(f.editor->open(f.item));
    f.frame();
    SUBCASE("velocity") {
        const ui::Rect lane = f.root->find("midi.velocity")->bounds();
        f.pointer(ui::PointerEvent::Type::Down, {f.at(0, 60).x, lane.y + 10});
        REQUIRE(f.editor->state().drag == gui::RollState::Drag::Velocity);
    }
    SUBCASE("CC") {
        const ui::Rect lane = f.root->find("midi.cc")->bounds();
        f.pointer(ui::PointerEvent::Type::Down, {f.at(1, 60).x, lane.y + 10});
        REQUIRE(f.editor->state().ccStroke);
    }
    f.editor->close();
    REQUIRE(f.editor->open(f.item));
    f.frame();
    CHECK(f.editor->state().drag == gui::RollState::Drag::None);
    CHECK_FALSE(f.editor->state().velocityNote);
    CHECK_FALSE(f.editor->state().ccStroke);
    const auto version = f.app->head().version;
    f.pointer(ui::PointerEvent::Type::Move, f.at(2, 60));
    f.pointer(ui::PointerEvent::Type::Up, f.at(2, 60));
    CHECK(f.app->head().version == version);
}

TEST_CASE("MIDI editor: the grid's menu copies, pastes there, cuts and duplicates notes") {
    Fixture f;
    if (!f.ok) return;
    REQUIRE(f.editor->open(f.item));
    f.frame();
    auto& s = f.editor->state();
    REQUIRE(s.notes.size() == 4);  // C4 E4 G4 C5, a beat each
    auto pick = [&](int row) {     // Delete, Copy, Cut, Paste, Duplicate
        auto* menu = dynamic_cast<ui::List*>(f.root->find("midi.menu"));
        REQUIRE(menu);
        auto activate = menu->onActivate;  // closes (destroys) the menu
        activate(static_cast<std::size_t>(row));
        f.frame();
    };
    s.selected = {0, 1};
    f.rightClick(f.at(0.5, 60));  // on a selected note: the selection stays
    CHECK(s.selected == std::set<std::size_t>{0, 1});
    pick(1);                      // Copy
    f.rightClick(f.at(4.1, 72));  // empty grid, at beat 4: the copy lands there
    pick(3);                      // Paste
    REQUIRE(s.notes.size() == 6);
    REQUIRE(s.selected.size() == 2);  // the pasted notes
    std::vector<double> starts;
    for (std::size_t i : s.selected) starts.push_back(s.notes[i].start);
    CHECK(starts == std::vector<double>{4, 5});
    f.rightClick(f.at(4.5, 60));
    pick(4);  // Duplicate: right after themselves
    CHECK(s.notes.size() == 8);
    f.rightClick(f.at(6.5, 60));  // on the duplicated (selected) pair
    pick(2);                      // Cut
    CHECK(s.notes.size() == 6);
    f.rightClick(f.at(0.5, 60));
    pick(3);  // Paste the cut pair back, at beat 0
    CHECK(s.notes.size() == 8);
}

TEST_CASE("keys act where the pointer is: Alt+C deletes notes over the editor, items elsewhere") {
    Fixture f;
    if (!f.ok) return;
    REQUIRE(f.editor->open(f.item));
    f.frame();
    auto& s = f.editor->state();
    s.selected = {0};
    f.selection.selectItems(gui::test::ids({f.item}));
    f.pointer(ui::PointerEvent::Type::Move, f.at(8, 40));  // over the editor
    f.root->key(SDLK_C, ui::kAlt);
    f.frame();
    CHECK(f.notes().size() == 3);
    CHECK(f.app->head().items.size() == 1);
    // Over the arrange view (the focus still in the editor): the selected item goes.
    const ui::Rect arrange = f.root->find("arrange")->bounds();
    f.pointer(ui::PointerEvent::Type::Move, {arrange.x + 40, arrange.y + 20});
    f.root->key(SDLK_C, ui::kAlt);
    f.frame();
    CHECK(f.app->head().items.empty());
}

TEST_CASE("MIDI editor: open, draw, select, move, resize, transpose, delete, velocity") {
    Fixture f;
    if (!f.ok) return;
    REQUIRE(f.editor->open(f.item));
    f.frame();
    auto& s = f.editor->state();
    REQUIRE(s.notes.size() == 4);
    CHECK(s.itemPosition == doctest::Approx(4.0));
    CHECK(f.editor->roll()->bounds().w > 300);
    f.snapshot("midi-editor-open.png");

    // Double-click empty space: a note of the grid length, snapped.
    s.grid = 0.5;
    s.lastLength = 0.5;
    const auto v0 = f.app->head().version;
    f.pointer(ui::PointerEvent::Type::Down, f.at(2.6, 65), {.clicks = 2});
    f.pointer(ui::PointerEvent::Type::Up, f.at(2.6, 65));
    auto n = f.notes();
    REQUIRE(n.size() == 5);
    CHECK(f.app->head().version == v0 + 1);
    bool found = false;
    for (const auto& x : n.asArray())
        if (x.find("pitch")->asInt() == 65) {
            found = true;
            CHECK(x.find("start")->asDouble() == doctest::Approx(2.5));
            CHECK(x.find("length")->asDouble() == doctest::Approx(0.5));
        }
    CHECK(found);
    REQUIRE(s.selected.size() == 1);  // the new note is selected

    // Drag E4 (beat 1) one beat later and up a tone: snapped, one version.
    const auto v1 = f.app->head().version;
    f.drag(f.at(1.3, 64), {f.at(2.3, 64).x, f.at(2.3, 66).y});
    n = f.notes();
    CHECK(f.app->head().version == v1 + 1);
    found = false;
    for (const auto& x : n.asArray())
        if (x.find("pitch")->asInt() == 66) {
            found = true;
            CHECK(x.find("start")->asDouble() == doctest::Approx(2.0));
        }
    CHECK(found);

    // Resize the end of C4 (beat 0, length 1) by half a beat.
    const ui::Point end = f.at(0.98, 60);
    f.drag(end, {end.x + static_cast<float>(0.5 * s.pixelsPerBeat), end.y});
    CHECK(f.notes().at(0).find("length")->asDouble() == doctest::Approx(1.5));

    // Keys: Up transposes the selection, Delete removes it.
    f.click(f.at(0.5, 60));
    REQUIRE(s.selected.size() == 1);
    f.root->key(SDLK_UP, 0);
    f.frame();
    CHECK(f.notes().at(0).find("pitch")->asInt() == 61);
    f.root->key(SDLK_UP, ui::kShift);
    f.frame();
    CHECK(f.notes().at(0).find("pitch")->asInt() == 73);
    const std::size_t before = f.notes().size();
    f.root->key(SDLK_DELETE, 0);
    f.frame();
    CHECK(f.notes().size() == before - 1);

    // Velocity: drag a stem in the lane to the top.
    f.root->key(SDLK_A, ui::kCtrl);
    f.frame();
    f.pointer(ui::PointerEvent::Type::Down, f.at(0.0, 60));  // deselect by clicking empty space
    f.pointer(ui::PointerEvent::Type::Up, f.at(0.0, 60));
    const ui::Rect lane = f.root->find("midi.velocity")->bounds();
    const auto first = f.notes().at(0);
    const float stemX = f.at(first.find("start")->asDouble(), 60).x + 1;
    f.drag({stemX, lane.bottom() - 10}, {stemX, lane.y + 2});
    CHECK(f.notes().at(0).find("velocity")->asInt() >= 120);

    // Quantize everything to the beat after nudging a note off the grid.
    f.exec("midi.edit",
           R"({"item":")" + f.item + R"(","ops":[{"op":"move","notes":[0],"beats":0.1}]})");
    f.frame();
    s.grid = 1;
    f.editor->quantize();
    const json::Value quantized = f.notes();
    for (const auto& x : quantized.asArray()) {
        const double start = x.find("start")->asDouble() + 4;  // project beats
        CHECK(std::abs(start - std::round(start * 2) / 2) < 1e-6);
    }
    f.snapshot("midi-editor-edited.png");
}

TEST_CASE("MIDI editor: the CC lane draws a ramp in one step, erases, and switches controllers") {
    Fixture f;
    if (!f.ok) return;
    REQUIRE(f.editor->open(f.item));
    f.frame();
    auto& s = f.editor->state();
    s.grid = 0.5;
    auto cc = [&](int number) {
        std::vector<std::pair<double, int>> out;
        const json::Value all = f.exec("midi.notes", R"({"item":")" + f.item + R"("})")["cc"];
        for (const auto& c : all.asArray())
            if (c.find("number")->asInt() == number)
                out.emplace_back(c.find("beat")->asDouble(),
                                 static_cast<int>(c.find("value")->asInt()));
        return out;
    };
    const ui::Rect lane = f.root->find("midi.cc")->bounds();
    REQUIRE(lane.h > 20);
    const auto xAt = [&](double beat) { return f.at(beat, 60).x + 1; };
    const auto s0 = f.steps();
    // Draw from beat 0 (low) to beat 2 (high).
    f.pointer(ui::PointerEvent::Type::Down, {xAt(0.0), lane.bottom() - 8});
    f.pointer(ui::PointerEvent::Type::Move, {xAt(1.0), lane.y + lane.h / 2});
    f.pointer(ui::PointerEvent::Type::Move, {xAt(2.0), lane.y + 6});
    f.pointer(ui::PointerEvent::Type::Up, {xAt(2.0), lane.y + 6});
    auto drawn = cc(1);
    // One per grid step the pointer passed, the skipped ones on the line.
    REQUIRE(drawn.size() == 5);
    CHECK(drawn.front().first == doctest::Approx(0.0));
    CHECK(drawn[1].first == doctest::Approx(0.5));
    CHECK(drawn[1].second ==
          doctest::Approx((drawn[0].second + drawn[2].second) / 2.0).epsilon(0.03));
    CHECK(drawn.back().first == doctest::Approx(2.0));
    CHECK(drawn.front().second < 30);
    CHECK(drawn.back().second > 100);
    CHECK(f.steps() == s0 + 1);
    // Out to beat 2 and back to 1: the whole stretch gone over is redrawn,
    // so nothing of the ramp shows through where the pointer came back.
    f.pointer(ui::PointerEvent::Type::Down, {xAt(0.5), lane.bottom() - 8});
    f.pointer(ui::PointerEvent::Type::Move, {xAt(2.0), lane.bottom() - 8});
    f.pointer(ui::PointerEvent::Type::Move, {xAt(1.0), lane.bottom() - 8});
    f.pointer(ui::PointerEvent::Type::Up, {xAt(1.0), lane.bottom() - 8});
    drawn = cc(1);
    REQUIRE(drawn.size() == 5);
    for (const auto& [beat, value] : drawn) CHECK(value < 30);
    // Right-drag erases the span.
    ui::PointerEvent down{ui::PointerEvent::Type::Down, {xAt(0.9), lane.y + 10}, 3};
    f.root->pointer(down);
    f.pointer(ui::PointerEvent::Type::Move, {xAt(2.2), lane.y + 10});
    ui::PointerEvent up{ui::PointerEvent::Type::Up, {xAt(2.2), lane.y + 10}, 3};
    f.root->pointer(up);
    f.frame();
    CHECK(cc(1).size() == 1);  // the point at 0 stays
    // Another controller (7, volume), picked in the Lanes menu, has its own lane.
    CHECK(f.lanesMenu() == std::vector<std::string>{"[x] Velocity", "[x] CC 1 mod", "CC 7 volume",
                                                    "CC 10 pan", "CC 11 expression",
                                                    "CC 64 sustain", "Finger pressure"});
    f.pickLane("CC 7 volume");
    CHECK(s.ccNumber == 7);
    CHECK(s.cc.empty());
    f.click({xAt(1.0), lane.y + 10});
    CHECK(cc(7).size() == 1);
    CHECK(cc(1).size() == 1);
    f.snapshot("midi-editor-cc.png");
}

TEST_CASE("MIDI editor: the Lanes menu shows and hides the velocity and CC lanes") {
    Fixture f;
    if (!f.ok) return;
    REQUIRE(f.editor->open(f.item));
    f.frame();
    ui::Node* vel = f.root->find("midi.velocity");
    ui::Node* cc = f.root->find("midi.cc");
    REQUIRE(vel);
    REQUIRE(cc);
    CHECK(vel->visible);
    CHECK(cc->visible);
    const float rollH = f.root->find("midi.roll")->bounds().h;
    // Picking the shown controller hides the CC lane; velocity goes the same way.
    f.pickLane("CC 1 mod");
    f.pickLane("Velocity");
    CHECK_FALSE(vel->visible);
    CHECK_FALSE(cc->visible);
    CHECK(f.root->find("midi.roll")->bounds().h > rollH);  // the roll takes the room
    CHECK(f.lanesMenu() == std::vector<std::string>{"Velocity", "CC 1 mod", "CC 7 volume",
                                                    "CC 10 pan", "CC 11 expression",
                                                    "CC 64 sustain", "Finger pressure"});
    // The sidecar keeps the choice; a new editor reads it back.
    json::Value saved = f.editor->saveLayout();
    CHECK(saved["velocity"].asBool() == false);
    CHECK(saved["cc"].asInt() == 0);
    f.pickLane("CC 11 expression");
    CHECK(cc->visible);
    CHECK(f.editor->state().ccNumber == 11);
    auto layout = json::Value::object({{"velocity", true}, {"cc", 64}});
    f.editor->loadLayout(layout);
    f.frame();
    CHECK(vel->visible);
    CHECK(f.editor->state().ccNumber == 64);
    layout["cc"] = 3;  // not offered: ignored
    f.editor->loadLayout(layout);
    CHECK(f.editor->state().ccNumber == 64);
}

TEST_CASE("MIDI editor: the notation panel compiles live, writes back, and follows the roll") {
    Fixture f;
    if (!f.ok) return;
    REQUIRE(f.editor->open(f.item));
    f.frame();
    ui::TextArea* text = f.editor->notation();
    REQUIRE(text);
    CHECK(text->text().find("C4") != std::string::npos);

    CHECK_FALSE(f.editor->nextDeadline());
    // Type a new phrase: after the pause it compiles and is written.
    f.root->focus(text);
    f.root->key(SDLK_A, ui::kCtrl);
    f.root->text("voice v; 1: D4:h F4:h");
    // The pause is counted in the passes' time, from the first pass after
    // the last keystroke: until that pass has run, one is due at once.
    using std::chrono::milliseconds;
    const auto typed = f.app->head().version;
    REQUIRE(f.editor->nextDeadline());
    CHECK(*f.editor->nextDeadline() <= f.now);
    f.frame();
    REQUIRE(f.editor->nextDeadline());
    CHECK(*f.editor->nextDeadline() == f.now + milliseconds(300));
    // Just short of it nothing is written, however many passes run.
    f.now += milliseconds(299);
    f.frame();
    f.frame();
    CHECK(f.app->head().version == typed);
    // A keystroke starts the pause again, from the pass after it.
    f.root->text(" ");
    f.now += milliseconds(200);
    f.frame();
    REQUIRE(f.editor->nextDeadline());
    CHECK(*f.editor->nextDeadline() == f.now + milliseconds(300));
    f.now += milliseconds(299);
    f.frame();
    CHECK(f.app->head().version == typed);
    f.now += milliseconds(1);
    f.frame();
    CHECK(f.app->head().version > typed);
    CHECK_FALSE(f.editor->nextDeadline());
    auto n = f.notes();
    REQUIRE(n.size() == 2);
    CHECK(n.at(0).find("pitch")->asInt() == 62);
    CHECK(f.editor->state().notes.size() == 2);  // the roll followed

    // A mistake: located diagnostics, nothing written.
    const auto v = f.app->head().version;
    f.root->key(SDLK_END, ui::kCtrl);
    f.root->text(" Q9:zz");
    f.frame();
    f.now += milliseconds(300);
    f.frame();
    CHECK(f.app->head().version == v);
    REQUIRE_FALSE(text->marks().empty());
    CHECK(text->marks().front().line == 1);
    f.snapshot("midi-editor-diagnostic.png");

    // Fix it; the typing session is one undo step.
    f.root->key(SDLK_A, ui::kCtrl);
    f.root->text("voice v; 1: A3:w");
    f.frame();
    f.now += milliseconds(300);
    f.frame();
    CHECK(text->marks().empty());
    CHECK(f.notes().size() == 1);

    // An edit from elsewhere (an agent) reaches both views when the text is not being typed in.
    f.root->focus(f.editor->roll());
    f.exec("midi.edit",
           R"({"item":")" + f.item + R"(","ops":[{"op":"add","pitch":72,"start":1,"length":1}]})");
    f.frame();
    CHECK(f.editor->state().notes.size() == 2);
    CHECK(text->text().find("C5") != std::string::npos);

    // The item goes away: the editor closes.
    f.exec("item.remove", R"({"item":")" + f.item + R"("})");
    f.frame();
    CHECK_FALSE(f.editor->isOpen());
}

TEST_CASE("MIDI editor: another edit leaves the selected notes while the notes are the same") {
    Fixture f;
    REQUIRE(f.ok);
    REQUIRE(f.editor->open(f.item));
    showEventList(f);
    auto& selected = f.editor->state().selected;
    const model::Id track = f.app->head().items.find(*model::Id::parse(f.item))->track;
    const auto mix = [&](const char* change) {
        f.exec("track.set", R"({"track":")" + track.str() + R"(",)" + change + "}");
        f.frame();
    };
    selected = {1, 2};
    mix(R"("volume_db":-3)");
    CHECK(selected == std::set<std::size_t>{1, 2});
    f.exec("midi.edit",
           R"({"item":")" + f.item +
               R"(","ops":[{"op":"cc.set","number":1,"points":[{"beat":0,"value":9}]}]})");
    f.frame();
    CHECK(selected == std::set<std::size_t>{1, 2});
    // A cell being typed in stays open too, and still writes its note.
    f.click(eventCell(f, 0, gui::MidiEventList::Column::Value), {.clicks = 2});
    f.root->text("120");
    mix(R"("volume_db":-6)");
    CHECK(f.root->find("midi.list.edit")->visible);
    f.root->key(SDLK_RETURN);
    CHECK(f.notes().asArray()[0]["velocity"].asInt() == 120);
    // Other notes: the indices may name others now.
    selected = {1, 2};
    f.exec("midi.edit", R"({"item":")" + f.item + R"(","ops":[{"op":"remove","notes":[0]}]})");
    f.frame();
    CHECK(selected.empty());
}

TEST_CASE("MIDI notation follows project meters at the item's placement") {
    Fixture f;
    REQUIRE(f.ok);
    f.exec("timesig.set", R"({"bar":2,"meter":"3/4"})");
    f.exec("timesig.set", R"({"bar":3,"meter":"5/8"})");
    REQUIRE(f.editor->open(f.item));
    f.frame();
    CHECK(f.editor->notation()->text().find("meter 4/4") == std::string::npos);
    // Header disagreement is caught by live compile before midi.write.
    auto* text = f.editor->notation();
    f.root->focus(text);
    f.root->key(SDLK_A, ui::kCtrl);
    f.root->text("meter 4/4; voice v; 1: C4:w");
    const auto version = f.app->head().version;
    text->onSubmit(text->text());
    CHECK(f.app->head().version == version);
    CHECK_FALSE(text->marks().empty());
    f.root->key(SDLK_A, ui::kCtrl);
    f.root->text("meter 3/4; meter 5/8 at 2; voice v; 1: C4:h. | 2: D4:q E4:q F4:e");
    text->onSubmit(text->text());
    CHECK(text->marks().empty());
    CHECK(f.notes().size() == 4);
}

TEST_CASE("MIDI editor: in 7/8 notes are drawn, dragged, quantized and copied by the bar lines") {
    Fixture f;
    REQUIRE(f.ok);
    f.exec("timesig.set", R"({"bar":1,"meter":"7/8"})");
    // Bar 3 starts at beat 7, bar 4 at 10.5: the item is bars 3 and 4.
    f.exec("item.set", R"({"item":")" + f.item + R"(","position":7,"length":7})");
    f.exec("midi.edit", R"({"item":")" + f.item + R"(","ops":[{"op":"remove","notes":[1,2,3]}]})");
    REQUIRE(f.editor->open(f.item));
    f.frame();
    auto& s = f.editor->state();
    s.grid = 1;
    s.lastLength = 0.5;
    const auto starts = [&] {
        std::vector<double> out;
        const json::Value notes = f.notes();
        for (const auto& n : notes.asArray()) out.push_back(n.find("start")->asDouble());
        return out;
    };
    using Starts = std::vector<double>;
    REQUIRE(starts() == Starts{0});
    f.click(f.at(3.9, 65), {.clicks = 2});
    CHECK(starts() == Starts{0, 3.5});
    f.drag(f.at(3.75, 65), f.at(4.6, 65));
    CHECK(starts() == Starts{0, 4.5});
    f.drag(f.at(4.75, 65), f.at(3.8, 65));
    CHECK(starts() == Starts{0, 3.5});
    // Quantizing keeps the downbeat of bar 4.
    s.selected.clear();
    f.editor->quantize();
    CHECK(starts() == Starts{0, 3.5});
    // A bar of notes is copied to the next bar.
    f.exec("midi.edit", R"({"item":")" + f.item +
                            R"(","ops":[{"op":"remove","notes":[1]},{"op":"add","pitch":64,)" +
                            R"("start":3,"length":0.5}]})");
    f.frame();
    f.editor->selectAll();
    f.editor->duplicate();
    CHECK(starts() == Starts{0, 3, 3.5, 6.5});
    // A controller stroke has a point on every line it goes over.
    const ui::Rect lane = f.root->find("midi.cc")->bounds();
    f.drag({f.at(2.1, 60).x, lane.y + 10}, {f.at(4.6, 60).x, lane.y + 10});
    Starts points;
    const json::Value cc = f.exec("midi.notes", R"({"item":")" + f.item + R"("})")["cc"];
    for (const auto& c : cc.asArray()) points.push_back(c.find("beat")->asDouble());
    CHECK(points == Starts{2, 3, 3.5, 4.5});
}

TEST_CASE("MIDI editor: a snapped drag on a fast take reaches its exact source tick") {
    Fixture f;
    REQUIRE(f.ok);
    auto id = *model::Id::parse(f.item);
    auto take = *f.app->head().items.find(id)->activeTake;
    f.exec("take.set", R"({"take":")" + take.str() + R"(","playrate":16})");
    f.exec("midi.edit",
           R"({"item":")" + f.item +
               R"(","ops":[{"op":"move","notes":[0],"beats":0.00006510416666666667}]})");
    REQUIRE(f.editor->open(f.item));
    f.frame();
    f.editor->state().pixelsPerBeat = 1200;
    f.frame();
    auto start = f.at(f.editor->state().notes[0].start + .03, 60);
    f.drag(start, {start.x + 300, start.y});
    auto source = *f.app->head().takes.find(take)->source;
    const auto& seq = f.app->head().midi.find(source)->sequence;
    for (const auto& n : seq.notes)
        if (n.pitch == 60) CHECK(n.start == 3840);  // exact quarter-beat grid is 3840 ticks
}

TEST_CASE("a notation draft does not overwrite MIDI edited elsewhere unless Ctrl+Enter asks to") {
    Fixture f;
    REQUIRE(f.ok);
    REQUIRE(f.editor->open(f.item));
    f.frame();
    f.root->focus(f.editor->notation());
    f.root->key(SDLK_A, ui::kCtrl);
    f.root->text("voice v; 1: D4:q E4:q G4:q C5:q");
    // Another client edits the item while the draft is open.
    f.exec("midi.edit",
           R"({"item":")" + f.item + R"(","ops":[{"op":"velocity","notes":[0],"velocity":37}]})");
    f.frame();
    f.editor->close();  // closing does not push the stale draft over that edit
    CHECK(f.notes().asArray()[0]["velocity"].asInt() == 37);
    // With Ctrl+Enter, the draft is applied deliberately.
    REQUIRE(f.editor->open(f.item));
    f.frame();
    f.root->focus(f.editor->notation());
    f.root->key(SDLK_A, ui::kCtrl);
    f.root->text("voice v; 1: D4:q E4:q G4:q C5:q");
    f.exec("midi.edit",
           R"({"item":")" + f.item + R"(","ops":[{"op":"velocity","notes":[0],"velocity":38}]})");
    f.frame();
    f.root->key(SDLK_RETURN, ui::kCtrl);
    CHECK(f.notes().asArray()[0]["pitch"].asInt() == 62);  // D4: the draft won, as asked
}

TEST_CASE("MIDI editor: a looped item's roll wraps start_offset: a split loop and a slipped loop") {
    // A looped item plays its
    // content from start_offset wrapped into one loop length, and the roll
    // draws it so. The fixture's one-bar item (C4 E4 G4 C5 on the beats of
    // bar 2) looped over three bars and split after its first: the right
    // part's take starts one loop (4 beats) in, and its notes play in its
    // first bar. midi.notes and midi.edit count item beats without the wrap.
    Fixture f;
    if (!f.ok) return;
    f.exec("item.set", R"({"item":")" + f.item + R"(","length":12,"loop":true})");
    f.item = f.exec("item.split", R"({"item":")" + f.item + R"(","at":8})")["right"].asString();
    const auto id = *model::Id::parse(f.item);
    const std::string take = f.app->head().items.find(id)->activeTake->str();
    REQUIRE(f.app->head().takes.find(*model::Id::parse(take))->startOffset == 4);
    REQUIRE(f.editor->open(f.item));
    f.frame();
    auto& s = f.editor->state();
    REQUIRE(s.notes.size() == 4);
    CHECK(s.frameShift == doctest::Approx(4));
    for (std::size_t i = 0; i < 4; ++i) {
        CHECK(s.notes[i].start == doctest::Approx(static_cast<double>(i)));
        CHECK_FALSE(s.outsideItem(i, s.notes[i]));
    }
    CHECK(f.notes().asArray()[0]["start"].asDouble() == doctest::Approx(-4));
    // A double-click at beat 0.5 writes D5 where it plays: source beat 0.5.
    f.click(f.at(0.5, 74), {.clicks = 2});
    auto engineStart = [&](int pitch) -> std::optional<double> {
        const json::Value notes = f.notes();
        for (const json::Value& n : notes.asArray())
            if (n.find("pitch")->asInt() == pitch) return n.find("start")->asDouble();
        return std::nullopt;
    };
    REQUIRE(engineStart(74));
    CHECK(*engineStart(74) == doctest::Approx(-3.5));
    REQUIRE(s.notes.size() == 5);
    // Duplicate C4 (beat 0, a beat long): after it, at beat 1, in the bar.
    s.selected.clear();
    for (std::size_t i = 0; i < s.notes.size(); ++i)
        if (s.notes[i].pitch == 60) s.selected.insert(i);
    f.editor->duplicate();
    f.frame();
    int c4 = 0;
    for (std::size_t i = 0; i < s.notes.size(); ++i)
        if (s.notes[i].pitch == 60) {
            ++c4;
            CHECK_FALSE(s.outsideItem(i, s.notes[i]));
        }
    CHECK(c4 == 2);
    // A controller point midi.edit sets at item beat -3 (source beat 1) is
    // drawn at beat 1.
    f.exec("midi.edit",
           R"({"item":")" + f.item +
               R"(","ops":[{"op":"cc.set","number":1,"points":[{"beat":-3,"value":90}]}]})");
    f.frame();
    REQUIRE(s.cc.size() == 1);
    CHECK(s.cc[0].beat == doctest::Approx(1));
    f.exec("midi.write",
           R"({"item":")" + f.item + R"(","notation":"voice v; 1: C4:q E4:q G4:q C5:q"})");
    f.frame();
    // A slipped loop: one beat in, and one loop and a beat in, draw alike.
    for (const double offset : {1.0, 5.0}) {
        f.exec("take.set",
               R"({"take":")" + take + R"(","start_offset":)" + json::formatDouble(offset) + "}");
        f.frame();
        INFO("start_offset " << offset);
        REQUIRE(s.notes.size() == 4);
        CHECK(s.frameShift == doctest::Approx(offset - 1));
        for (std::size_t i = 0; i < 4; ++i)
            CHECK(s.notes[i].start == doctest::Approx(static_cast<double>(i) - 1));
        CHECK(s.outsideItem(0, s.notes[0]));  // before the start, as heard
        CHECK_FALSE(s.outsideItem(1, s.notes[1]));
    }
    // It no longer loops, and stays a beat into its notes.
    f.exec("item.set", R"({"item":")" + f.item + R"(","loop":false})");
    f.frame();
    CHECK(s.frameShift == 0);
    CHECK(s.notes[3].start == doctest::Approx(2));
    // Not looped, nothing wraps: one loop and a beat in is past every note.
    f.exec("take.set", R"({"take":")" + take + R"(","start_offset":5})");
    f.frame();
    CHECK(s.frameShift == 0);
    CHECK(s.notes[3].start == doctest::Approx(-2));
    CHECK(s.outsideItem(3, s.notes[3]));
    // Following the key, the split part's sounding view: its notes sound
    // where they are drawn, each as midi.get sounding has it.
    f.exec("item.set", R"({"item":")" + f.item + R"(","loop":true})");
    f.exec("take.set", R"({"take":")" + take + R"(","start_offset":4})");
    f.exec("key.set", R"({"at":0,"tonic":"E","scale":"minor"})");
    followTake(f, R"([{"beat":0,"type":"key","tonic":"C","scale":"major"}])", "key");
    REQUIRE(f.editor->open(f.item));
    f.frame();
    auto& t = f.editor->state();
    REQUIRE(t.following);
    REQUIRE(t.notes.size() == 4);
    const int heard[] = {64, 67, 71, 76};  // C major's degrees onto E minor
    for (std::size_t i = 0; i < 4; ++i) {
        CHECK(t.notes[i].start == doctest::Approx(static_cast<double>(i)));
        CHECK_FALSE(t.outsideItem(i, t.notes[i]));
        CHECK(t.drawnPitch(i, t.notes[i]) == heard[i]);
    }
}

TEST_CASE("MIDI editor: a looped item's roll wraps start_offset at playrate 2: CC lane and paste") {
    // At playrate 2 the fixture's one-bar loop
    // lasts two song beats, so a split two beats into the loop starts its take
    // one loop (4 source beats) in, and the frame shift is that loop over the
    // playrate: 2 beats, not 4. The CC lane's writes and a paste land where
    // the roll draws them.
    Fixture f;
    if (!f.ok) return;
    const auto take = f.app->head().items.find(*model::Id::parse(f.item))->activeTake->str();
    f.exec("take.set", R"({"take":")" + take + R"(","playrate":2})");
    f.exec("item.set", R"({"item":")" + f.item + R"(","length":6,"loop":true})");
    f.item = f.exec("item.split", R"({"item":")" + f.item + R"(","at":6})")["right"].asString();
    const model::Id rightTake = *f.app->head().items.find(*model::Id::parse(f.item))->activeTake;
    REQUIRE(f.app->head().takes.find(rightTake)->startOffset == 4);
    REQUIRE(f.app->head().takes.find(rightTake)->playrate == 2);
    auto loopLength = [&] {
        const auto owner = gui::midiOwner(f.app->head(), f.item);
        REQUIRE(owner);
        return owner->source->sequence.length;
    };
    const auto length = loopLength();
    REQUIRE(f.editor->open(f.item));
    f.frame();
    auto& s = f.editor->state();
    REQUIRE(s.notes.size() == 4);
    CHECK(s.frameShift == doctest::Approx(2));
    for (std::size_t i = 0; i < 4; ++i)
        CHECK(s.notes[i].start == doctest::Approx(0.5 * static_cast<double>(i)));
    CHECK(f.notes().asArray()[0]["start"].asDouble() == doctest::Approx(-2));
    auto ccBeats = [&] {
        std::vector<double> out;
        const json::Value all = f.exec("midi.notes", R"({"item":")" + f.item + R"("})")["cc"];
        for (const auto& c : all.asArray()) out.push_back(c.find("beat")->asDouble());
        return out;
    };
    // A click in the CC lane at roll beat 1 writes item beat -1 (source beat
    // 2), which plays and draws at beat 1.
    const ui::Rect lane = f.root->find("midi.cc")->bounds();
    REQUIRE(lane.h > 20);
    const auto xAt = [&](double beat) { return f.at(beat, 60).x + 1; };
    f.click({xAt(1.0), lane.y + 10});
    f.frame();
    REQUIRE(ccBeats().size() == 1);
    CHECK(ccBeats()[0] == doctest::Approx(-1));
    REQUIRE(s.cc.size() == 1);
    CHECK(s.cc[0].beat == doctest::Approx(1));
    // A right-drag over beats 0.9 to 1.2 erases it.
    f.root->pointer({ui::PointerEvent::Type::Down, {xAt(0.9), lane.y + 10}, 3});
    f.pointer(ui::PointerEvent::Type::Move, {xAt(1.2), lane.y + 10});
    f.root->pointer({ui::PointerEvent::Type::Up, {xAt(1.2), lane.y + 10}, 3});
    f.frame();
    CHECK(ccBeats().empty());
    CHECK(s.cc.empty());
    // Copy C4 and paste it at roll beat 1: item beat -1, source beat 2.
    s.selected = {0};
    f.editor->copySelected();
    f.editor->paste(1.0);
    f.frame();
    REQUIRE(s.notes.size() == 5);
    std::vector<double> c4;
    const json::Value pasted = f.notes();
    for (const json::Value& n : pasted.asArray())
        if (n.find("pitch")->asInt() == 60) c4.push_back(n.find("start")->asDouble());
    REQUIRE(c4.size() == 2);
    CHECK(c4[0] == doctest::Approx(-2));
    CHECK(c4[1] == doctest::Approx(-1));
    int drawn = 0;
    for (std::size_t i = 0; i < s.notes.size(); ++i)
        if (s.notes[i].pitch == 60 && s.notes[i].start == doctest::Approx(1)) {
            ++drawn;
            CHECK_FALSE(s.outsideItem(i, s.notes[i]));
        }
    CHECK(drawn == 1);
    CHECK(loopLength() == length);  // nothing landed past the loop
}
