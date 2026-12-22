// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The MIDI editor on a take that follows the song's key and chords: what
// sounds against what is written, and how the notes are named.
#include <doctest/doctest.h>
#include <supple/test/result.h>
#include "midi_fixture.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <iterator>
#include <numeric>
#include <regex>
#include <set>

#include "midi_editor.h"
#include "midi_event_list.h"
#include "supple/ui/popup.h"
#include "supple/ui/text_area.h"
#include "supple/ui/widgets.h"
#include "supple/views/follow_words.h"
#include "supple/views/lanes.h"

using namespace supple;
using Fixture = gui::test::MidiFixture;
using gui::test::editEventCell;
using gui::test::followTake;
using gui::test::kTest;
using gui::test::showEventList;

namespace {

std::string labelText(Fixture& f, const char* id) {
    auto* label = dynamic_cast<ui::Label*>(f.root->find(id));
    REQUIRE(label);
    return label->text();
}

}  // namespace

// gui.md §4.7 "A following take" (ADR-0098 amended, X4e).
TEST_CASE(
    "a following take's roll: where its notes sound, the written outlined, Written, two rows") {
    Fixture f;
    if (!f.ok) return;
    // The song in E minor, Em from the item's start (beat 4); the take written
    // in C major over C then F, following the key: C4 E4 G4 C5 sound as E4 G4
    // B4 E5 (harmony.md §5 step 4, C major degrees onto E minor's).
    f.exec("key.set", R"({"at":0,"tonic":"E","scale":"minor"})");
    f.exec("chord.set", R"({"at":4,"symbol":"Em"})");
    followTake(f,
               R"([{"beat":0,"type":"key","tonic":"C","scale":"major"},
                   {"beat":0,"type":"chord","symbol":"C"},
                   {"beat":2,"type":"chord","symbol":"F"}])",
               "key");
    auto& s = f.editor->state();
    REQUIRE(s.following);
    REQUIRE(s.notes.size() == 4);
    auto pitches = [&] {
        std::vector<int> drawn, outlined;
        for (std::size_t i = 0; i < s.notes.size(); ++i) {
            drawn.push_back(s.drawnPitch(i, s.notes[i]));
            outlined.push_back(s.outlinePitch(i, s.notes[i]).value_or(-1));
        }
        return std::pair{drawn, outlined};
    };
    // The sounding view by default: the notes where they sound, the written
    // pitches outlined.
    CHECK(s.soundingView());
    CHECK(pitches().first == std::vector<int>{64, 67, 71, 76});
    CHECK(pitches().second == std::vector<int>{60, 64, 67, 72});
    REQUIRE(f.editor->writtenButton());
    CHECK(f.editor->writtenButton()->visible);
    CHECK_FALSE(f.editor->passButton()->visible);  // one pass
    CHECK(f.editor->keyText() == "E minor");
    CHECK(f.editor->keyButton()->enabled);  // degrees count in the take's key (X4d)
    CHECK(labelText(f, "midi.title")
              .find("follows C major " + std::string(views::kFollowMark) + " E minor") !=
          std::string::npos);
    // The notation is the take's text: written, and says so.
    CHECK(labelText(f, "midi.notation.title") == "Notation \u00b7 written");
    // The strip: the song's chords, then the take's, dim.
    CHECK(f.editor->chordLabels() == std::vector<std::string>{"Em"});
    CHECK(f.editor->otherChordLabels() == std::vector<std::string>{"C", "F"});
    f.golden("midi-following-sounding.png");
    // A click hits a note where it is drawn, not its outline.
    f.click(f.at(0.5, 64));
    CHECK(s.selected == std::set<std::size_t>{0});
    f.click(f.at(0.5, 60));
    CHECK(s.selected.empty());

    // Written: the written pitches, the sounding ones outlined, the take's
    // key and chords first, the song's second; remembered with the layout.
    REQUIRE(f.root->click("midi.written"));
    f.frame();
    CHECK(s.written);
    CHECK_FALSE(s.soundingView());
    CHECK(pitches().first == std::vector<int>{60, 64, 67, 72});
    CHECK(pitches().second == std::vector<int>{64, 67, 71, 76});
    CHECK(f.editor->keyText() == "C major");
    CHECK(labelText(f, "midi.title").find("written in C major") != std::string::npos);
    CHECK(f.editor->chordLabels() == std::vector<std::string>{"C", "F"});
    CHECK(f.editor->otherChordLabels() == std::vector<std::string>{"Em"});
    const json::Value layout = f.editor->saveLayout();
    REQUIRE(layout.find("written"));
    CHECK(layout.find("written")->asBool());
    REQUIRE(f.root->click("midi.written"));
    f.frame();
    CHECK(s.soundingView());
}

TEST_CASE("a following take's roll: a note outside the item is dim, where it would sound") {
    // gui.md §4.7: past the item's edges the same place rule gives the pitch,
    // so trimming the edge out over a note shows it heard where it was drawn.
    Fixture f;
    if (!f.ok) return;
    f.exec("key.set", R"({"at":0,"tonic":"E","scale":"minor"})");
    followTake(f,
               R"([{"beat":0,"type":"key","tonic":"C","scale":"major"},
                   {"beat":0,"type":"chord","symbol":"C"}])",
               "key");
    auto& s = f.editor->state();
    REQUIRE(s.following);
    REQUIRE(s.notes.size() == 4);
    const auto id = *model::Id::parse(f.item);
    const model::Item& item = *f.app->head().items.find(id);
    const std::string take = item.activeTake->str();
    const double start = model::itemSpan(f.app->head(), item).startBeat;
    const double length = model::itemLengthBeats(f.app->head(), item);
    auto trim = [&](double by) {  // as the left-edge drag sends it
        f.exec("item.set", R"({"item":")" + f.item + R"(","position":)" +
                               json::formatDouble(start + by) + R"(,"length":)" +
                               json::formatDouble(length - by) + "}");
        f.exec("take.set",
               R"({"take":")" + take + R"(","start_offset":)" + json::formatDouble(by) + "}");
        f.frame();
    };
    // A beat trimmed away: C4 lies before the start, not heard; drawn dim at
    // E4, what it would sound as there, with no outline; the rest heard.
    trim(1);
    REQUIRE(s.notes.size() == 4);
    CHECK(s.notes[0].start < 0);
    CHECK(s.outsideItem(0, s.notes[0]));
    CHECK(s.drawnPitch(0, s.notes[0]) == 64);
    CHECK_FALSE(s.outlinePitch(0, s.notes[0]));
    CHECK_FALSE(s.outsideItem(1, s.notes[1]));
    CHECK(s.drawnPitch(1, s.notes[1]) == 67);
    // Written: the written pitch, still dim.
    REQUIRE(f.root->click("midi.written"));
    f.frame();
    CHECK(s.drawnPitch(0, s.notes[0]) == 60);
    CHECK(s.outsideItem(0, s.notes[0]));
    REQUIRE(f.root->click("midi.written"));
    f.frame();
    // The edge trimmed back out: heard where it was drawn, at E4.
    trim(0);
    CHECK_FALSE(s.outsideItem(0, s.notes[0]));
    CHECK(s.drawnPitch(0, s.notes[0]) == 64);
    CHECK(s.outlinePitch(0, s.notes[0]) == 60);
    // At the song's start, a note trimmed away lies before beat 0, where the
    // song has no key: its context at beat 0 is read, not the written pitch.
    f.exec("item.set", R"({"item":")" + f.item + R"(","position":0,"length":)" +
                           json::formatDouble(length - 1) + "}");
    f.exec("take.set", R"({"take":")" + take + R"(","start_offset":1})");
    f.frame();
    CHECK(s.outsideItem(0, s.notes[0]));
    CHECK(s.drawnPitch(0, s.notes[0]) == 64);
}

TEST_CASE("a following take's strip: its take row names each change of the take's key") {
    // gui.md §4.7: a bake across the song's key changes leaves them in the
    // take's context; the row names each where it starts.
    Fixture f;
    if (!f.ok) return;
    f.exec("key.set", R"({"at":0,"tonic":"E","scale":"minor"})");
    followTake(f,
               R"([{"beat":0,"type":"key","tonic":"C","scale":"major"},
                   {"beat":0,"type":"chord","symbol":"C"},
                   {"beat":2,"type":"key","tonic":"A","scale":"minor"},
                   {"beat":2,"type":"chord","symbol":"Am"},
                   {"beat":3,"type":"key","tonic":"G","scale":"major"}])",
               "key");
    // On a chord's cell at the same beat, or a cell of its own over the
    // chord holding there, which takes no gestures.
    std::vector<std::string> texts;
    std::vector<bool> keyOnly;
    for (const auto& m : f.editor->state().otherChords) {
        texts.push_back(m.text);
        keyOnly.push_back(m.keyOnly);
    }
    CHECK(texts == std::vector<std::string>{"C", "A minor: Am", "G major: Am"});
    CHECK(keyOnly == std::vector<bool>{false, false, true});
    CHECK(f.editor->otherChordLabels().front() == "C");
    // A drag of a chord whose cell names a key shows the chord alone: only
    // the chord moves. The key's own cell holds no chord.
    const auto& s = f.editor->state();
    CHECK(s.heldTakeChord(s.otherChords.front().beat) == "C");  // carried in at the left
    CHECK(s.heldTakeChord(6.0) == "Am");
    CHECK(s.heldTakeChord(7.0) == "r");
}

TEST_CASE("a following take's roll: a looped pass's unheard notes read its place") {
    // gui.md §4.7: a note not heard in the pass shown is drawn where it would
    // sound in that pass, at its unwrapped source beat at the take's playrate,
    // so lengthening the item over it sounds it as drawn. The source is one
    // bar (C4 E4 G4 C5 on its beats), slipped 2 beats and played at twice the
    // speed: each pass lasts 2 beats, the first only 1. In a 4-beat item the
    // third pass (item beats 3-5) is cut short after C4 and E4, which lie
    // before the take's offset; G4 and C5 would sound at song beats 8 and
    // 8.5, where the song turns to G major.
    Fixture f;
    if (!f.ok) return;
    f.exec("key.set", R"({"at":0,"tonic":"E","scale":"minor"})");
    f.exec("key.set", R"({"at":6,"tonic":"A","scale":"minor"})");
    f.exec("key.set", R"({"at":8,"tonic":"G","scale":"major"})");
    followTake(f, R"([{"beat":0,"type":"key","tonic":"C","scale":"major"}])", "key");
    const auto id = *model::Id::parse(f.item);
    const std::string take = f.app->head().items.find(id)->activeTake->str();
    f.exec("take.set", R"({"take":")" + take + R"(","start_offset":2,"playrate":2})");
    auto length = [&](double beats) {
        f.exec("item.set", R"({"item":")" + f.item + R"(","position":4,"length":)" +
                               json::formatDouble(beats) + R"(,"loop":true})");
        f.frame();
    };
    auto pickPass = [&](std::size_t k) {
        REQUIRE(f.root->click("midi.pass"));
        f.frame();
        ui::Node* menu = f.root->find("midi.pass.menu");
        REQUIRE(menu);
        const auto items = ui::menuItems(*menu);
        REQUIRE(items.size() > k);
        const auto run = items[k].run;
        f.root->closePopup();
        run();
        f.frame();
    };
    length(4);
    auto& s = f.editor->state();
    REQUIRE(s.following);
    REQUIRE(s.notes.size() == 4);
    REQUIRE(s.passes == 3);
    // The first pass: G4 heard at song beat 4, in E minor.
    CHECK_FALSE(s.outsideItem(2, s.notes[2]));
    const int firstPass = s.drawnPitch(2, s.notes[2]);
    pickPass(2);
    REQUIRE(s.pass == 2);
    CHECK_FALSE(s.outsideItem(0, s.notes[0]));
    CHECK_FALSE(s.outsideItem(1, s.notes[1]));
    REQUIRE(s.outsideItem(2, s.notes[2]));
    REQUIRE(s.outsideItem(3, s.notes[3]));
    const int g4 = s.drawnPitch(2, s.notes[2]), c5 = s.drawnPitch(3, s.notes[3]);
    CHECK(g4 != firstPass);  // not the first pass's place
    // Lengthened over them: heard in that pass where they were drawn.
    length(6);
    REQUIRE(s.pass == 2);
    CHECK_FALSE(s.outsideItem(2, s.notes[2]));
    CHECK_FALSE(s.outsideItem(3, s.notes[3]));
    CHECK(s.drawnPitch(2, s.notes[2]) == g4);
    CHECK(s.drawnPitch(3, s.notes[3]) == c5);
    // The second pass's G4 sounds at song beat 6, in A minor: another pitch,
    // so each pass's place is told apart.
    pickPass(1);
    CHECK(s.drawnPitch(2, s.notes[2]) != g4);
    CHECK(s.drawnPitch(2, s.notes[2]) != firstPass);
}

TEST_CASE("a following take's roll: the pencil writes what sounds as the row, or says it cannot") {
    Fixture f;
    if (!f.ok) return;
    f.exec("key.set", R"({"at":0,"tonic":"E","scale":"minor"})");
    followTake(f, R"([{"beat":0,"type":"key","tonic":"C","scale":"major"}])", "key");
    std::vector<std::string> errors;
    f.actions->onError = [&](const std::string& e) { errors.push_back(e); };
    // D5 sounds from B4 (C major's seventh degree onto E minor's).
    f.click(f.at(0.6, 74), {.clicks = 2});
    bool written = false;
    const json::Value notes = f.notes();
    for (const json::Value& n : notes.asArray())
        if (n.find("pitch")->asInt() == 71 && std::abs(n.find("start")->asDouble() - 0.5) < 1e-9)
            written = true;
    CHECK(written);
    CHECK(errors.empty());
    // No written pitch sounds as G#4 here (C major's E and F go to G and A):
    // nothing is written, and the status line says so.
    const auto before = f.notes().asArray().size();
    f.click(f.at(2.6, 68), {.clicks = 2});
    CHECK(f.notes().asArray().size() == before);
    REQUIRE(errors.size() == 1);
    CHECK(errors[0] == "MIDI: nothing written sounds as G#4 here: draw it in Written");
    // Under the song's Ab chord the same row is named as its root (ADR-0100);
    // a key follow ignores the chord, so still nothing sounds as it.
    f.exec("chord.set", R"({"at":4,"symbol":"Ab"})");
    f.frame();
    f.click(f.at(2.6, 68), {.clicks = 2});
    CHECK(f.notes().asArray().size() == before);
    REQUIRE(errors.size() == 2);
    CHECK(errors[1] == "MIDI: nothing written sounds as Ab4 here: draw it in Written");
}

TEST_CASE("a following take's roll: a degree drag steps the written pitch as it sounds") {
    Fixture f;
    if (!f.ok) return;
    // The take in C major under E minor: C4 E4 G4 C5 sound as E4 G4 B4 E5.
    f.exec("key.set", R"({"at":0,"tonic":"E","scale":"minor"})");
    followTake(f, R"([{"beat":0,"type":"key","tonic":"C","scale":"major"}])", "key");
    auto& s = f.editor->state();
    REQUIRE(s.following);
    std::vector<std::string> notices;
    f.actions->onNotice = [&](const std::string& n) { notices.push_back(n); };
    // Degrees count in the take's own key, as midi.edit does.
    REQUIRE(f.editor->keyButton()->enabled);
    REQUIRE(f.root->click("midi.key"));
    f.frame();
    REQUIRE(s.degrees);
    // C4, sounding E4, dragged up to G4's row: two degrees of C major (E4),
    // which sound as G4; the preview is the step that sounds nearest.
    f.pointer(ui::PointerEvent::Type::Down, f.at(0.5, 64));
    f.pointer(ui::PointerEvent::Type::Move, f.at(0.5, 66));
    f.pointer(ui::PointerEvent::Type::Move, f.at(0.5, 67));
    CHECK(s.dDegrees == 2);
    f.pointer(ui::PointerEvent::Type::Up, f.at(0.5, 67));
    CHECK(f.notes().asArray()[0].find("pitch")->asInt() == 64);  // written E4
    CHECK(s.drawnPitch(0, s.notes[0]) == 67);                    // sounding G4
    CHECK(notices.empty());
    // Semitones (degrees off): E4, sounding G4, dragged a row down is written
    // Eb4 (C major spells it so), which sounds as G4 too (harmony counts it as
    // D raised, so E minor's F# raised): the status line says the two merge.
    REQUIRE(f.root->click("midi.key"));
    f.frame();
    REQUIRE_FALSE(s.degrees);
    f.drag(f.at(1.5, 67), f.at(1.5, 66));
    CHECK(f.notes().asArray()[1].find("pitch")->asInt() == 63);
    CHECK(s.drawnPitch(1, s.notes[1]) == 67);
    REQUIRE(notices.size() == 1);
    CHECK(notices[0] == "Eb4 and E4 both sound as G4 here");
}

TEST_CASE("a following take's roll: a merge names the written pitches by the take's chord") {
    Fixture f;
    if (!f.ok) return;
    // The take in C major over a B chord, under E minor: E4 sounds as G4.
    f.exec("key.set", R"({"at":0,"tonic":"E","scale":"minor"})");
    followTake(f, R"([{"beat":0,"type":"key","tonic":"C","scale":"major"},
                      {"beat":0,"type":"chord","symbol":"B"}])",
               "key");
    auto& s = f.editor->state();
    REQUIRE(s.following);
    REQUIRE_FALSE(s.degrees);
    std::vector<std::string> notices;
    f.actions->onNotice = [&](const std::string& n) { notices.push_back(n); };
    // E4 a row down is written 63, which sounds as G4 too: the take's place
    // names it as B's third, D#4, where the key alone said Eb4.
    f.drag(f.at(1.5, 67), f.at(1.5, 66));
    CHECK(f.notes().asArray()[1].find("pitch")->asInt() == 63);
    REQUIRE(notices.size() == 1);
    CHECK(notices[0] == "D#4 and E4 both sound as G4 here");
}

namespace {
// The roll's note labels in start order (pitch order within a start), each
// spelled as the roll draws it: its drawn pitch by the place it is named by.
std::vector<std::string> rollNames(Fixture& f) {
    const auto& s = f.editor->state();
    std::vector<std::size_t> order(s.notes.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        if (s.notes[a].start != s.notes[b].start) return s.notes[a].start < s.notes[b].start;
        return s.notes[a].pitch < s.notes[b].pitch;
    });
    std::vector<std::string> out;
    for (const std::size_t i : order)
        out.push_back(harmony::spell(s.drawnPitch(i, s.notes[i]), s.namePlace(i, s.notes[i])));
    return out;
}
// midi.get's note names, in the text's order (one voice, so start order).
std::vector<std::string> getNames(Fixture& f, const std::string& id, bool sounding = false) {
    const std::string text = f.exec("midi.get", R"({"item":")" + id + R"(","sounding":)" +
                                                    (sounding ? "true" : "false") + "}")["text"]
                                 .asString();
    INFO(text);
    std::vector<std::string> out;
    const std::regex name("([A-G](?:##|bb|#|b|x)?-?[0-9]+):");
    for (auto it = std::sregex_iterator(text.begin(), text.end(), name);
         it != std::sregex_iterator(); ++it)
        out.push_back((*it)[1].str());
    return out;
}
// Chords E | Ab | E over C major, and an item "E4 Ab4 B4 | Ab4 C5" at bar 1:
// G# under E, Ab under Ab (the engine's midi.get cases).
struct Chorded {
    Fixture& f;
    std::string item, take;
    explicit Chorded(Fixture& fixture) : f(fixture) {
        f.exec("key.set", R"({"at":0,"tonic":"C","scale":"major"})");
        f.exec("chord.set", R"({"at":0,"symbol":"E"})");
        f.exec("chord.set", R"({"at":4,"symbol":"Ab"})");
        f.exec("chord.set", R"({"at":8,"symbol":"E"})");
        const std::string track = f.exec("track.add", R"({"name":"Chorded"})")["track"].asString();
        auto r = f.exec(
            "item.add",
            R"({"track":")" + track +
                R"(","bar":1,"notation":"voice a; 1: E4:q Ab4:q B4:q r:*; 2: Ab4:q C5:q r:*"})");
        item = r["item"].asString();
        take = r["take"].asString();
    }
    void open() {
        REQUIRE(f.editor->open(item));
        f.frame();
    }
};
}  // namespace

// ADR-0100: the roll's labels spell each note by the key and chord where it
// starts, by the place midi.get names it at (model::writtenNamePlace), so the
// two agree however the take is moved against the song.
TEST_CASE("the roll names each note by its chord, as midi.get does") {
    Fixture f;
    if (!f.ok) return;
    Chorded c(f);
    const std::vector<std::string> underE{"E4", "G#4", "B4", "G#4", "C5"};
    SUBCASE("in place: G# under E, Ab under Ab") {
        c.open();
        CHECK(rollNames(f) == std::vector<std::string>{"E4", "G#4", "B4", "Ab4", "C5"});
        CHECK(rollNames(f) == getNames(f, c.item));
    }
    SUBCASE("trimmed: the notes before the song's start read beat 0's chord") {
        f.exec("take.set", R"({"take":")" + c.take + R"(","start_offset":4})");
        c.open();
        CHECK(rollNames(f) == underE);
        CHECK(rollNames(f) == getNames(f, c.item));
    }
    SUBCASE("at twice the rate, source beat 4 sounds at beat 2, under E") {
        f.exec("take.set", R"({"take":")" + c.take + R"(","playrate":2})");
        c.open();
        CHECK(rollNames(f) == underE);
        CHECK(rollNames(f) == getNames(f, c.item));
    }
    SUBCASE("looped and slipped past one period: the roll's frame differs from the source's") {
        // Offset 9 in a source of 8 beats: the roll draws source beat b at
        // b - 9 + 8 (frameShift 8), and names it at the song beat 10 + b - 9,
        // as midi.get does: Ab4 at source beat 4 sounds at song beat 5, under Ab.
        f.exec("item.set", R"({"item":")" + c.item + R"(","position":10,"loop":true})");
        auto tx = requireValue(f.app->beginTransaction(kTest, "slip past a period"));
        f.app->txn().modify<model::Take>(*model::Id::parse(c.take),
                                         [](model::Take& t) { t.startOffset = 9.0; });
        REQUIRE(f.app->commitTransaction(tx));
        c.open();
        REQUIRE(f.editor->state().frameShift == doctest::Approx(8.0));
        CHECK(rollNames(f) == std::vector<std::string>{"E4", "G#4", "B4", "Ab4", "C5"});
        CHECK(rollNames(f) == getNames(f, c.item));
    }
    SUBCASE("a following take: written by its own context, phase and period") {
        f.exec("take.set", R"({"take":")" + c.take +
                               R"(","context":"1: key C major {E}:w\n2: {Ab}:w","follow":"key"})");
        // Phase 4 and period 8 swap the context's halves: the first source
        // bar reads Ab (Ab its root), the second E (Ab its third).
        auto tx = requireValue(f.app->beginTransaction(kTest, "period and phase"));
        f.app->txn().modify<model::Take>(*model::Id::parse(c.take), [](model::Take& t) {
            t.contextPeriod = 8.0;
            t.contextPhase = 4.0;
        });
        REQUIRE(f.app->commitTransaction(tx));
        c.open();
        auto& s = f.editor->state();
        REQUIRE(s.following);
        s.written = true;
        CHECK(rollNames(f) == std::vector<std::string>{"E4", "Ab4", "B4", "G#4", "C5"});
        CHECK(rollNames(f) == getNames(f, c.item));
        // As it sounds, each note by the song's chord where it sounds.
        s.written = false;
        CHECK(rollNames(f) == getNames(f, c.item, true));
    }
}

TEST_CASE("the notation pane names notes as the roll does, and a chord edit blocks no draft") {
    Fixture f;
    if (!f.ok) return;
    Chorded c(f);
    f.item = c.item;
    c.open();
    ui::TextArea* text = f.editor->notation();
    REQUIRE(text);
    CHECK(text->text().find("1: E4:q G#4:q B4:q") != std::string::npos);
    CHECK(text->text().find("2: Ab4:q C5:q") != std::string::npos);
    // The draft replaces the MIDI only if it did not change elsewhere, judged
    // on the default table's text: the spelled one shown differs from it
    // (G#4), and a chord edit while typing changes no MIDI. The draft is
    // written after the pause, not held as a conflict.
    using std::chrono::milliseconds;
    f.root->focus(text);
    f.root->key(SDLK_A, ui::kCtrl);
    f.root->text("voice a; 1: G#4:w");
    f.frame();
    f.exec("chord.set", R"({"at":0,"symbol":"Ab"})");
    f.frame();
    f.now += milliseconds(300);
    f.frame();
    REQUIRE(f.notes().size() == 1);
    CHECK(f.notes().asArray()[0]["pitch"].asInt() == 68);
    CHECK(text->marks().empty());
    // A chord edit while the pane is not typed in re-spells it.
    f.root->focus(f.editor->roll());
    f.exec("chord.set", R"({"at":0,"symbol":"E"})");
    f.frame();
    CHECK(text->text().find("1: G#4:w") != std::string::npos);
    f.exec("chord.set", R"({"at":0,"symbol":"Ab"})");
    f.frame();
    CHECK(text->text().find("1: Ab4:w") != std::string::npos);
}

TEST_CASE("the event list names notes as the roll does, and its pitch cell takes doubles") {
    Fixture f;
    if (!f.ok) return;
    Chorded c(f);
    f.item = c.item;
    showEventList(f);
    auto* events = f.editor->eventList();
    REQUIRE(events->list()->count() == 5);
    CHECK(events->rowText(1)[3] == "G#4");  // under E
    CHECK(events->rowText(3)[3] == "Ab4");  // under Ab
    using Col = gui::MidiEventList::Column;
    // A name with two accidentals, as a chord tone's spelling shows them.
    editEventCell(f, 0, Col::Pitch, "Fbb4");
    CHECK(f.notes().asArray()[0]["pitch"].asInt() == 63);
    editEventCell(f, 0, Col::Pitch, "D##4");
    CHECK(f.notes().asArray()[0]["pitch"].asInt() == 64);
    // Three, or a sharp after a flat, are not a name.
    for (const char* bad : {"E###4", "Eb#4"}) {
        editEventCell(f, 0, Col::Pitch, bad);
        CHECK(f.notes().asArray()[0]["pitch"].asInt() == 64);
        f.root->key(SDLK_ESCAPE);
        f.frame();
    }
}

TEST_CASE("the roll names a clip's notes by the clip beat they sound at, as midi.get does") {
    Fixture f;
    if (!f.ok) return;
    f.exec("scene.add", R"({"name":"Verse"})");
    const std::string track = f.app->head().items.find(*model::Id::parse(f.item))->track.str();
    const std::string clip =
        f.exec(
             "clip.add",
             R"({"track":")" + track +
                 R"(","scene":"sc_1","notation":"voice a; 1: E4:q Ab4:q B4:q r:*; 2: Ab4:q C5:q r:*"})")
            .find("clip")
            ->asString();
    f.exec("clip.set", R"({"clip":")" + clip + R"(","context":"1: key C major {E}:w\n2: {Ab}:w"})");
    // The project's chord is not read by a clip.
    f.exec("chord.set", R"({"at":0,"symbol":"Dm"})");
    const std::vector<std::string> underE{"E4", "G#4", "B4", "G#4", "C5"};
    SUBCASE("a loop from beat 4: the second bar sounds first, under E") {
        f.exec("clip.set", R"({"clip":")" + clip + R"(","loop":{"on":true,"start":4,"length":4}})");
        REQUIRE(f.editor->open(clip));
        f.frame();
        CHECK(rollNames(f) == underE);
        CHECK(rollNames(f) == getNames(f, clip));
    }
    SUBCASE("an offset puts the first bar before the clip: it reads beat 0's chord") {
        const model::Id take = *f.app->head().clips.find(*model::Id::parse(clip))->activeTake;
        f.exec("take.set", R"({"take":")" + take.str() + R"(","start_offset":4})");
        REQUIRE(f.editor->open(clip));
        f.frame();
        CHECK(rollNames(f) == underE);
        CHECK(rollNames(f) == getNames(f, clip));
    }
}

TEST_CASE("a following take's strip: its own row takes edits, each one take.set {context}") {
    Fixture f;
    if (!f.ok) return;
    f.exec("key.set", R"({"at":0,"tonic":"E","scale":"minor"})");
    f.exec("chord.set", R"({"at":4,"symbol":"Em"})");
    followTake(f,
               R"([{"beat":0,"type":"key","tonic":"C","scale":"major"},
                   {"beat":0,"type":"chord","symbol":"C"},
                   {"beat":2,"type":"chord","symbol":"F"}])",
               "key");
    auto& s = f.editor->state();
    s.pixelsPerBeat = 80;
    s.scrollBeat = -0.25;
    f.frame();
    const auto takeId = *f.app->head().items.find(*model::Id::parse(f.item))->activeTake;
    auto context = [&] {
        std::string out;
        for (const model::ContextPoint& p : f.app->head().takes.find(takeId)->context)
            out +=
                (out.empty() ? "" : " ") +
                (p.type == model::ContextType::Key ? "key " + p.tonic + " " + p.scale : p.symbol) +
                "@" + json::formatDouble(p.beat);
        return out;
    };
    // The sounding view: bar numbers, the song's chords, then the take's.
    const ui::Rect strip = f.root->find("midi.bars")->bounds();
    const float takeRow = strip.y + 24 + 18 + 9;
    auto x = [&](double projectBeat) { return f.at(projectBeat - 4, 60).x; };
    // A drag of the take's F a beat on: it moves in the take's context beats.
    f.drag({x(6.05), takeRow}, {x(7.05), takeRow});
    CHECK(context() == "key C major@0.0 C@0.0 F@3.0");
    CHECK(f.editor->otherChordLabels() == std::vector<std::string>{"C", "F"});
    // A double-click on the take's row: the chord field, holding the take's
    // chord there; Enter writes it in its place.
    f.click({x(4.02), takeRow}, {.clicks = 2});
    REQUIRE(f.root->find("chord-field"));
    CHECK(f.root->find("chord-field")->valueText() == "C");
    f.root->frame(false);
    f.root->key(SDLK_A, ui::kCtrl);
    f.root->text("Am");
    f.root->key(SDLK_RETURN);
    f.frame();
    CHECK(context() == "key C major@0.0 Am@0.0 F@3.0");
    // A double-click on the song's row still edits the song.
    // A right-click on the take's row: its menu; the song's key and chords
    // under the item replace the take's.
    ui::PointerEvent e;
    e.type = ui::PointerEvent::Type::Down;
    e.pos = {x(5.5), takeRow};
    e.button = 3;
    f.root->pointer(e);
    e.type = ui::PointerEvent::Type::Up;
    f.root->pointer(e);
    f.frame();
    ui::Node* menu = f.root->find("midi.context.menu");
    REQUIRE(menu);
    std::vector<std::string> labels;
    std::function<void()> fromSong;
    for (const auto& m : ui::menuItems(*menu)) {
        if (m.separator) continue;
        labels.push_back(m.label);
        if (m.label == "From the song's key and chords") fromSong = m.run;
    }
    CHECK(labels == std::vector<std::string>{"Key…", "Chord…", "Remove key C major",
                                             "From the song's key and chords",
                                             "Clear the take's context"});
    REQUIRE(fromSong);
    f.root->closePopup();
    fromSong();
    f.frame();
    CHECK(context() == "key E minor@0.0 Em@0.0");
    // Nothing moves now: the take is in the song's key and chords.
    for (std::size_t i = 0; i < s.notes.size(); ++i)
        CHECK(s.drawnPitch(i, s.notes[i]) == s.notes[i].pitch);
}

TEST_CASE("a context edit says which following items it moved; a bake says what it wrote") {
    // gui.md §4.15 (ADR-0098 amended): the status line after a key or chord
    // edit made in the GUI, and after a bake.
    Fixture f;
    if (!f.ok) return;
    f.exec("key.set", R"({"at":0,"tonic":"E","scale":"minor"})");
    followTake(f, R"([{"beat":0,"type":"key","tonic":"C","scale":"major"}])", "key");
    const std::string name = views::Lanes::itemLabel(
        f.app->head(), *f.app->head().items.find(*model::Id::parse(f.item)));
    auto after = [&](const std::string& command, const std::string& args) {
        const model::Session before = f.app->head();
        f.exec(command, args);
        return views::contextFollowNotice(before, f.app->head(), command);
    };
    // The item lies over beats 4 to 8: a key from beat 8 moves nothing.
    CHECK_FALSE(after("key.set", R"({"at":8,"tonic":"G","scale":"major"})"));
    // From beat 6 (bar 2, beat 3) its last two notes sound in G major.
    CHECK(after("key.set", R"({"at":6,"tonic":"G","scale":"major"})") ==
          name + " follows the new key at bar 2: G major");
    // A key follow reads no chords.
    CHECK_FALSE(after("chord.set", R"({"at":5,"symbol":"Am"})"));
    // The song's first key gone: its first two notes have no key to read.
    CHECK(after("key.remove", R"({"at":0})") ==
          name + " sounds as written from bar 2: no key there");
    CHECK(views::bakeNotice("Riff", 6, 1, false) == "Riff baked: 6 notes written as they sound");
    CHECK(views::bakeNotice("Riff", 1, 1, false) == "Riff baked: 1 note written as it sounds");
    CHECK(views::bakeNotice("Riff", 6, 4, true) ==
          "Riff baked: its 4 passes written out, each as it sounds");
}

TEST_CASE("a take that does not follow opens its roll as written, with no Written cell") {
    Fixture f;
    if (!f.ok) return;
    REQUIRE(f.editor->open(f.item));
    f.frame();
    CHECK_FALSE(f.editor->state().following);
    CHECK_FALSE(f.editor->writtenButton()->visible);
    CHECK_FALSE(f.editor->passButton()->visible);
    CHECK(labelText(f, "midi.notation.title") == "Notation");
    CHECK(f.editor->otherChordLabels().empty());
}
