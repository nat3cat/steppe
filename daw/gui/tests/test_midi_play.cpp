// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The MIDI editor's music lanes: turns, words, finger pressure and hearing
// the selection.
#include <doctest/doctest.h>
#include "midi_fixture.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <set>

#include "midi/midi_editor.h"
#include "supple/json/write.h"
#include "supple/ui/popup.h"
#include "supple/ui/widgets.h"

using namespace supple;
using Fixture = gui::test::MidiFixture;
using gui::test::followTake;
using gui::test::near;

namespace {
const auto kTurnPlayer = std::filesystem::path(SUPPLE_CLAP_DIR) / "Script Player.clap";

struct TurnFixture : Fixture {
    using Type = ui::PointerEvent::Type;
    std::string effect;
    TurnFixture() : Fixture({kTurnPlayer}) {
        if (!ok) return;
        const auto program = R"lua(
local fall = knob("Scoop", -1, -5, 5)
local cutoff = knob("Tone", 900, 200, 4000)
local reed = instrument("Reed",lowpass(saw(pitch*2^(fall*decay(.08)/12)),cutoff)*adsr(.01,0,1,.1))
play(reed,0,"A3",1,{turn={Scoop=-2}})
play(reed,0,"A3",1,{turn={Scoop=2}})
play(reed,1,"C4",.5,{turn={Tone=1200}})
play(reed,1.5,"D4",1.2,{turn={Scoop=7}})
play(reed,3,"E4",1)
)lua";
        auto made = exec(
            "music.instrument",
            json::writeCompact(json::Value::object(
                {{"source", program}, {"copy_notes", true}, {"target", "track"}, {"length", 4}})));
        item = made["item"].asString();
        effect = made["fx"].asString();
        REQUIRE(editor->open(item));
        frame();
        REQUIRE(root->find("midi.turn")->visible);
    }
    ui::Point mark(std::size_t i) {
        const auto& s = editor->state();
        const auto b = root->find("midi.turn")->bounds();
        const auto& n = s.notes.at(i);
        const auto& knob = s.turn->knob;
        const auto value = amount(i, knob.key);
        return {
            at(n.start, n.pitch).x + static_cast<float>(n.chordIndex) * 8,
            b.y + 23 +
                (b.h - 28) * .5f * (1 - static_cast<float>(value / (knob.maximum - knob.minimum)))};
    }
    double amount(std::size_t i, std::string key = "scoop") {
        const auto& n = editor->state().notes.at(i);
        if (n.turns)
            for (const auto& t : *n.turns)
                if (t.knob->key == key) return t.amount;
        return 0;
    }
    void typeTurn(std::size_t i) {
        const auto p = mark(i);
        ui::PointerEvent e;
        e.pos = p;
        e.button = 3;
        e.type = Type::Down;
        root->pointer(e);
        e.type = Type::Up;
        root->pointer(e);
        frame();
        REQUIRE(root->find("midi.turn.value"));
    }
    void choose(const std::string& label) {
        auto* lane = root->find(root->find("midi.turn")->visible ? "midi.turn" : "midi.velocity");
        const auto b = lane->bounds();
        click({b.x + 12, b.y + 10});
        auto* menu = root->find("midi.turn.menu");
        REQUIRE(menu);
        std::function<void()> go;
        for (const auto& entry : ui::menuItems(*menu))
            if (entry.label == label && entry.enabled) go = entry.run;
        REQUIRE_MESSAGE(go, label);
        root->closePopup();
        go();
        frame();
    }
};
}  // namespace

TEST_CASE("MIDI turns: select either member of a unison, drag and undo") {
    if (!std::filesystem::exists(kTurnPlayer)) return;
    TurnFixture f;
    if (!f.ok) return;
    auto& s = f.editor->state();
    REQUIRE(s.turn);
    CHECK(s.turn->knob.name == "Scoop");
    CHECK(s.turn->base == -1);
    CHECK(s.turnedNotes == 4);
    CHECK(f.editor->notation()->readOnly);
    CHECK_FALSE(f.root->find("midi.velocity")->visible);
    f.click(f.mark(1));
    REQUIRE(s.selected == std::set<std::size_t>{1});
    f.click(f.mark(0));
    REQUIRE(s.selected == std::set<std::size_t>{0});
    const auto before = f.steps();
    const auto pt = f.mark(0);
    f.pointer(TurnFixture::Type::Down, pt);
    f.pointer(TurnFixture::Type::Move, {pt.x, pt.y - 2.4f});
    f.pointer(TurnFixture::Type::Move, {pt.x, pt.y - 7.2f}, {.mods = ui::kShift});
    CHECK(f.steps() == before);
    CHECK(f.amount(0) == -2);
    f.pointer(TurnFixture::Type::Up, {pt.x, pt.y - 7.2f});
    CHECK(f.steps() == before + 1);
    CHECK(f.amount(0) == doctest::Approx(-.8).epsilon(.001));
    CHECK(f.amount(1) == 2);
    f.exec("history.undo", "{}");
    f.frame();
    CHECK(f.amount(0) == -2);
    f.exec("history.redo", "{}");
    f.frame();
    CHECK(f.amount(0) == doctest::Approx(-.8).epsilon(.001));
    f.click(f.mark(3));
    CHECK(f.root->find("midi.turn")->hintAt(f.mark(3)).name.find("At limit") != std::string::npos);
    f.snapshot("turn-lane.png");
}

TEST_CASE("MIDI turns: setting a precise amount and clearing one knob on the selection") {
    if (!std::filesystem::exists(kTurnPlayer)) return;
    TurnFixture f;
    if (!f.ok) return;
    auto& s = f.editor->state();
    f.choose("Velocity");
    CHECK_FALSE(f.root->find("midi.turn")->visible);
    f.choose("Turn · Tone");
    REQUIRE(s.turn);
    CHECK(s.turn->knob.key == "tone");
    CHECK(f.root->find("midi.turn")->hintAt(f.mark(2)).name.find("900 + 1200 = 2100") !=
          std::string::npos);
    s.selected = {2, 3};
    f.typeTurn(3);
    f.root->key(SDLK_A, ui::kCtrl);
    f.root->text("+1450");
    f.root->key(SDLK_RETURN);
    f.frame();
    CHECK(f.amount(2, "tone") == 1450);
    CHECK(f.amount(3, "tone") == 1450);
    CHECK(f.amount(3) == 7);
    f.snapshot("turn-typed.png");
    f.click(f.mark(2));
    f.click(f.mark(2), {.clicks = 2});
    CHECK(f.amount(2, "tone") == 0);
    CHECK(f.amount(3, "tone") == 0);
    CHECK(f.amount(3) == 7);
    f.editor->selectAll();
    f.choose("Clear all turns on selection");
    CHECK(s.turnedNotes == 0);
    CHECK_FALSE(f.editor->notation()->readOnly);
    CHECK(s.notes.size() == 4);  // the identical A3s merged
    f.exec("history.undo", "{}");
    f.frame();
    CHECK(s.notes.size() == 5);
    CHECK(f.editor->notation()->readOnly);
}

TEST_CASE("MIDI turns: copy, paste, duplicate and restore the connection") {
    if (!std::filesystem::exists(kTurnPlayer)) return;
    TurnFixture f;
    if (!f.ok) return;
    auto& s = f.editor->state();
    s.selected = {0, 1};
    f.editor->copySelected();
    f.editor->paste(2.75);
    REQUIRE(s.notes.size() == 7);
    CHECK(f.amount(4) == -2);
    CHECK(f.amount(5) == 2);
    f.editor->duplicate();
    REQUIRE(s.notes.size() == 9);
    CHECK(f.amount(7) == -2);
    CHECK(f.amount(8) == 2);
    f.exec("fx.remove", R"({"fx":")" + f.effect + R"("})");
    f.frame();
    REQUIRE(s.turn);
    CHECK_FALSE(s.turn->base);
    CHECK(f.root->find("midi.turn")->hintAt(f.mark(0)).name.find("Inactive") != std::string::npos);
    f.snapshot("turn-inactive.png");
    f.exec("history.undo", "{}");
    f.frame();
    REQUIRE(s.turn);
    CHECK(s.turn->base == -1);
    CHECK(f.amount(7) == -2);
}

TEST_CASE("MIDI turns: a changed item cancels a drag and an exact entry") {
    if (!std::filesystem::exists(kTurnPlayer)) return;
    TurnFixture f;
    if (!f.ok) return;
    auto& s = f.editor->state();
    const auto pt = f.mark(0);
    f.pointer(TurnFixture::Type::Down, pt);
    f.pointer(TurnFixture::Type::Move, {pt.x, pt.y + 8});
    f.exec("track.add", "{}");
    f.pointer(TurnFixture::Type::Up, {pt.x, pt.y + 8});
    CHECK(s.drag == gui::RollState::Drag::None);
    CHECK(f.amount(0) == -2);
    f.typeTurn(0);
    f.exec("track.add", "{}");
    f.root->key(SDLK_A, ui::kCtrl);
    f.root->text("3");
    f.root->key(SDLK_RETURN);
    f.frame();
    CHECK(f.amount(0) == -2);
}

TEST_CASE("MIDI turns: start from a plain launcher part and let a player write the first turn") {
    if (!std::filesystem::exists(kTurnPlayer)) return;
    TurnFixture f;
    if (!f.ok) return;
    const auto track = f.app->head().items.find(*model::Id::parse(f.item))->track.str();
    f.exec("scene.add", R"({"name":"Verse"})");
    const auto clip =
        f.exec("clip.add",
               R"({"track":")" + track +
                   R"(","scene":"sc_1","notation":"voice v; 1: D4:q D4:q r:h"})")["clip"]
            .asString();
    REQUIRE(f.editor->open(clip));
    f.frame();
    auto& s = f.editor->state();
    REQUIRE(s.clip);
    CHECK_FALSE(s.turn);
    CHECK(f.root->find("midi.velocity")->visible);
    REQUIRE(s.knobs.size() == 2);
    f.pickLane("Turn a knob…");
    REQUIRE(f.root->find("midi.turn.menu"));
    f.root->closePopup();
    f.choose("Turn · Scoop");
    REQUIRE(s.turn);
    f.typeTurn(1);
    f.root->key(SDLK_A, ui::kCtrl);
    f.root->text("-1.5");
    f.root->key(SDLK_RETURN);
    f.frame();
    CHECK(f.amount(0) == 0);
    CHECK(f.amount(1) == -1.5);
    CHECK(f.editor->notation()->readOnly);
    f.pickLane("Hide turns");
    CHECK_FALSE(f.root->find("midi.turn")->visible);
    CHECK_FALSE(f.root->find("midi.velocity")->visible);
    f.pickLane("Velocity");
    CHECK(f.root->find("midi.velocity")->visible);
    f.exec("history.undo", "{}");
    f.frame();
    CHECK(s.turnedNotes == 0);
    f.exec("history.redo", "{}");
    f.frame();
    CHECK(f.root->find("midi.velocity")->visible);
    CHECK(f.amount(1) == -1.5);
    REQUIRE(f.editor->open(f.item));
    f.frame();
    CHECK_FALSE(s.clip);
    CHECK(f.root->find("midi.turn")->visible);
    CHECK(f.amount(0) == -2);
}

TEST_CASE("MIDI turns: an invalid offset keeps its field open and does not merge a unison") {
    if (!std::filesystem::exists(kTurnPlayer)) return;
    TurnFixture f;
    if (!f.ok) return;
    auto& s = f.editor->state();
    const auto before = f.steps();
    f.typeTurn(0);
    for (const auto* bad : {"11", "-10.01", "nan", "inf", "+-2", "2.0 dB"}) {
        CAPTURE(bad);
        f.root->key(SDLK_A, ui::kCtrl);
        f.root->text(bad);
        f.root->key(SDLK_RETURN);
        f.frame();
        REQUIRE(f.root->find("midi.turn.value"));
        CHECK(f.steps() == before);
        CHECK(f.amount(0) == -2);
    }
    f.root->key(SDLK_A, ui::kCtrl);
    f.root->text("2");
    f.root->key(SDLK_RETURN);
    f.frame();
    CHECK_FALSE(f.root->find("midi.turn.value"));
    CHECK(f.steps() == before + 1);
    REQUIRE(s.notes.size() == 4);
    CHECK(f.amount(0) == 2);
    CHECK(s.selected.size() == 1);
    CHECK(s.selected.contains(0));
    f.exec("history.undo", "{}");
    f.frame();
    REQUIRE(s.notes.size() == 5);
    CHECK(f.amount(0) == -2);
    CHECK(f.amount(1) == 2);
}

TEST_CASE("MIDI turns: crossing a neighbour leaves the same strike under the pointer") {
    if (!std::filesystem::exists(kTurnPlayer)) return;
    TurnFixture f;
    if (!f.ok) return;
    auto& s = f.editor->state();
    const auto first = f.mark(0), second = f.mark(1);
    // Window-system click counts can include the point next door.
    auto before = f.steps();
    f.click(first);
    f.click(second, {.clicks = 2});
    CHECK(f.steps() == before);
    REQUIRE(f.amount(1) == 2);
    const ui::Point raised{first.x, first.y - 13};
    f.drag(first, raised);
    REQUIRE(s.selected == std::set<std::size_t>{1});
    CHECK(f.mark(1).x == first.x);
    CHECK(f.mark(0).x == second.x);
    CHECK(f.root->find("midi.turn")->hintAt(raised).name.find("A3 · 1") != std::string::npos);
    const auto level = f.amount(1);
    CHECK(level > 3);
    f.pointer(TurnFixture::Type::Down, raised, {.clicks = 2});
    f.pointer(TurnFixture::Type::Move, {raised.x, raised.y - 2});
    f.pointer(TurnFixture::Type::Up, {raised.x, raised.y - 2});
    CHECK(f.amount(0) == 2);
    CHECK(f.amount(1) > level);
    CHECK(f.steps() == before + 2);
    f.exec("history.undo", "{}");
    f.frame();
    CHECK(f.mark(1).x == first.x);
    f.exec("history.undo", "{}");
    f.frame();
    CHECK(f.mark(0).x == first.x);
    CHECK(f.amount(0) == -2);
    before = f.steps();
    // A clean double-click on a zero point is a no-op.
    f.click(f.mark(2));
    f.click(f.mark(2), {.clicks = 2});
    CHECK(f.steps() == before);
}

TEST_CASE("MIDI turns: gesture owns the initial selection and another button cancels it") {
    if (!std::filesystem::exists(kTurnPlayer)) return;
    TurnFixture f;
    if (!f.ok) return;
    const auto p = f.mark(3);
    const auto before = f.steps();
    const auto to = ui::Point{p.x, p.y + 5};
    f.pointer(TurnFixture::Type::Down, p);
    f.pointer(TurnFixture::Type::Move, to);
    f.root->pointer({TurnFixture::Type::Down, to, 3});
    f.root->pointer({TurnFixture::Type::Up, to, 3});
    f.pointer(TurnFixture::Type::Up, to);
    CHECK_FALSE(f.root->find("midi.turn.value"));
    CHECK(f.steps() == before);
    f.pointer(TurnFixture::Type::Down, p);
    f.editor->selectAll();
    f.pointer(TurnFixture::Type::Move, to);
    f.pointer(TurnFixture::Type::Up, to);
    CHECK(f.steps() == before + 1);
    CHECK(f.amount(3) < 7);
    CHECK(f.amount(0) == -2);
    CHECK(f.amount(1) == 2);
    CHECK(f.amount(2) == 0);
    CHECK(f.amount(4) == 0);
}

TEST_CASE("MIDI turns: each point of a run of sixteenth-note triads can be picked") {
    if (!std::filesystem::exists(kTurnPlayer)) return;
    TurnFixture f;
    if (!f.ok) return;
    auto& s = f.editor->state();
    auto ops = json::Value::array();
    ops.push_back(json::Value::object({{"op", "remove"}, {"notes", json::Array{0, 1, 2, 3, 4}}}));
    for (int i = 0; i < 16; ++i)
        for (int key : {60, 64, 67})
            ops.push_back(json::Value::object(
                {{"op", "add"}, {"pitch", key}, {"start", i * .25}, {"length", .2}}));
    f.exec("midi.edit", json::writeCompact(json::Value::object({{"item", f.item}, {"ops", ops}})));
    f.frame();
    REQUIRE(s.turn);
    REQUIRE(s.notes.size() == 48);
    for (int zoom : {80, 64, 32, 21}) {
        CAPTURE(zoom);
        s.pixelsPerBeat = zoom;
        for (std::size_t i = 0; i < s.notes.size(); ++i) {
            CAPTURE(i);
            auto p = f.mark(i);
            p.x = f.at(s.notes[i].start, s.notes[i].pitch).x +
                  static_cast<float>(i % 3) *
                      std::min(8.f, i >= 45 ? 8.f : static_cast<float>(zoom) / 12);
            f.click(p);
            REQUIRE(s.selected == std::set<std::size_t>{i});
        }
    }
}

TEST_CASE("MIDI turns: skip a pasted older range when changing or clearing today's knob") {
    if (!std::filesystem::exists(kTurnPlayer)) return;
    TurnFixture f;
    if (!f.ok) return;
    f.exec(
        "midi.edit",
        R"({"item":")" + f.item +
            R"(","ops":[{"op":"add","pitch":70,"start":3.5,"length":0.25,"turns":[{"knob":{"key":"scoop","name":"Scoop","min":-3,"max":3},"amount":1}]}]})");
    f.frame();
    REQUIRE(f.editor->state().notes.size() == 6);
    std::string notice;
    f.notices.onSay = [&](const std::string& text) { notice = text; };
    f.editor->selectAll();
    auto p = f.mark(0);
    f.drag(p, {p.x, p.y - 1});
    CHECK(f.amount(0) > -2);
    CHECK(f.amount(5) == 1);
    CHECK(notice.find("skipped 1 note") != std::string::npos);
    notice.clear();
    f.editor->selectAll();
    f.choose("Clear Scoop on selection");
    CHECK(notice.find("skipped 1 note") != std::string::npos);
    // The two A3s coincide again.
    REQUIRE(f.editor->state().notes.size() == 5);
    CHECK(f.amount(0) == 0);
    CHECK(f.amount(1, "tone") == 1200);
    CHECK(f.amount(4) == 1);
    f.notices.onSay = {};
}

TEST_CASE("MIDI turns: shared parts announce their link in the roll and the launcher") {
    if (!std::filesystem::exists(kTurnPlayer)) return;
    TurnFixture f;
    if (!f.ok) return;
    const auto track = f.app->head().items.find(*model::Id::parse(f.item))->track.str();
    f.exec("scene.add", R"({"name":"Double"})");
    auto clip = f.exec("clip.add", R"({"track":")" + track + R"(","scene":"sc_1","item":")" +
                                       f.item + R"(","pooled":true})")["clip"]
                    .asString();
    f.frame();
    CHECK(f.root->find("midi.title")->valueText().find("Shared") != std::string::npos);
    REQUIRE(f.editor->open(clip));
    f.frame();
    CHECK(f.root->find("midi.title")->valueText().find("Shared") != std::string::npos);
    auto p = f.mark(3);
    f.drag(p, {p.x, p.y + 3});
    auto level = f.amount(3);
    REQUIRE(f.editor->open(f.item));
    f.frame();
    CHECK(f.amount(3) == level);
    CHECK(level < 7);
}

TEST_CASE("MIDI turns: a first turn from another client leaves the typed score to copy") {
    Fixture f;
    if (!f.ok) return;
    REQUIRE(f.editor->open(f.item));
    f.frame();
    auto* field = f.editor->notation();
    f.root->focus(field);
    f.root->key(SDLK_A, ui::kCtrl);
    const std::string draft = "voice v; 1: C4:q A4:";
    f.root->text(draft);
    f.exec(
        "midi.edit",
        R"({"item":")" + f.item +
            R"(","ops":[{"op":"turn","notes":[0],"knob":{"key":"scoop","name":"Scoop","min":-3,"max":3},"amount":1}]})");
    f.frame();
    REQUIRE(field->readOnly);
    CHECK(field->text() == draft);
    f.root->focus(f.root->find("midi.roll"));
    f.exec("track.add", R"({"name":"Another"})");
    f.frame();
    CHECK(field->text() == draft);
    f.root->focus(field);
    f.root->key(SDLK_ESCAPE);
    f.frame();
    CHECK(field->text() != draft);
    CHECK(field->readOnly);
    CHECK(f.editor->state().turnedNotes == 1);
}

TEST_CASE("MIDI turns: the point warns before a chord loses a strike at the limit") {
    if (!std::filesystem::exists(kTurnPlayer)) return;
    TurnFixture f;
    if (!f.ok) return;
    auto& s = f.editor->state();
    s.selected = {0, 1};
    const auto p = f.mark(0);
    f.pointer(TurnFixture::Type::Down, p);
    f.pointer(TurnFixture::Type::Move, {p.x, p.y - 32});
    auto* lane = f.root->find("midi.turn");
    const ui::Point atLimit{p.x, lane->bounds().y + 23};
    CHECK(lane->hintAt(atLimit).name.find("Combines notes") != std::string::npos);
    CHECK(s.notes.size() == 5);
    f.pointer(TurnFixture::Type::Up, atLimit);
    REQUIRE(s.notes.size() == 4);
    CHECK(f.amount(0) == 10);
    f.exec("history.undo", "{}");
    f.frame();
    REQUIRE(s.notes.size() == 5);
    CHECK(f.amount(0) == -2);
    CHECK(f.amount(1) == 2);
}

// The word popup: offline edits only; the audio device stays stopped.
namespace {
using Amounts = std::map<std::string, double>;
const std::string kWordKnobs = R"lua(
local sing, form = knob("Sing",.5,0,1), knob("Vowel",.35,0,1)
local seam, hand = knob("Seam",.6,0,3), knob("Hand",.3,0,1)
local stem = sine(pitch)*sing + sine(pitch*2)*form + seam*sine(200)*decay(.03)
local sound = (stem + hand*sine(1337))*adsr(.001,0,1,.1)
)lua";
// Sing, Vowel and Seam make the vocabulary; Hand is in no word.
const std::string kWordVoice = kWordKnobs + R"lua(local v = instrument("Carriage", sound,
 {gain=.2, words={da={Sing=-.2,Vowel=-.1,Seam=.25}, oo={Sing=.12,Vowel=-.15},
  ah={Sing=.28,Vowel=.35}, plain={}}})
)lua";
const std::string kWordSong = R"lua(
play(v,0,69,.5,{word="da",turn={Hand=.1}})
play(v,.5,69,.5,{word="oo",turn={Hand=.1}})
play(v,1,72,.5)
)lua";
const std::vector<std::string> kWordRows{"ah", "da", "oo", "plain"};  // sorted by name

struct WordFixture : Fixture {
    json::Value made;
    explicit WordFixture(const std::string& song = kWordSong, int width = 1100, int height = 560)
        : Fixture({kTurnPlayer}, width, height) {
        if (!ok) return;
        made = exec("music.instrument",
                    json::writeCompact(json::Value::object({{"source", kWordVoice + song},
                                                            {"copy_notes", true},
                                                            {"target", "track"},
                                                            {"length", 2}})));
        item = made["item"].asString();
        REQUIRE(editor->open(item));
        frame();
    }
    Amounts offsets(std::size_t i) {
        Amounts out;
        const auto read = notes();
        if (const auto* turns = read.at(i).find("turns"))
            for (const auto& t : turns->asArray())
                out.emplace(t.find("knob")->find("name")->asString(), t.find("amount")->asDouble());
        return out;
    }
    void openWords(std::set<std::size_t> chosen) {
        editor->state().selected = std::move(chosen);
        actions->invoke("ui.midi.words");
        frame();
        REQUIRE(root->find("midi.words"));
    }
    ui::List& list() {
        auto* l = dynamic_cast<ui::List*>(root->find("midi.words.list"));
        REQUIRE(l);
        return *l;
    }
    void choose(const std::string& word) {
        const auto row = std::find(kWordRows.begin(), kWordRows.end(), word) - kWordRows.begin();
        list().select(static_cast<std::size_t>(row), true);
        frame();
    }
    bool press(const char* id) {
        const bool clicked = root->click(id);
        frame();
        return clicked;
    }
    // Runs the open menu `id`'s enabled row containing `label`.
    void runRow(const char* id, const std::string& label) {
        ui::Node* menu = root->find(id);
        REQUIRE(menu);
        std::function<void()> go;
        for (const auto& m : ui::menuItems(*menu))
            if (m.enabled && m.label.find(label) != std::string::npos) go = m.run;
        REQUIRE_MESSAGE(go, label);
        root->closePopup();
        go();
        frame();
    }
    // `word` on the notes `chosen` changes nothing: no step, the same notes.
    void refused(std::set<std::size_t> chosen, const std::string& word) {
        const auto before = steps();
        const auto written = notes();
        openWords(std::move(chosen));
        choose(word);
        press("midi.words.apply");
        CHECK(steps() == before);
        CHECK(notes() == written);
        if (root->find("midi.words")) press("midi.words.close");
    }
};
}  // namespace

TEST_CASE("word popup: from the note menu, nothing chosen, Apply is one undoable step") {
    if (!std::filesystem::exists(kTurnPlayer)) return;
    WordFixture f;
    if (!f.ok) return;
    auto& s = f.editor->state();
    s.selected = {0};
    const auto& n = s.notes.at(0);
    ui::PointerEvent e;
    e.pos = f.at(n.start + .1, n.pitch);
    e.button = 3;
    e.type = ui::PointerEvent::Type::Down;
    f.root->pointer(e);
    e.type = ui::PointerEvent::Type::Up;
    f.root->pointer(e);
    f.frame();
    REQUIRE(s.selected == std::set<std::size_t>{0});
    f.runRow("midi.menu", "Try a word…");
    REQUIRE(f.root->find("midi.words"));
    CHECK(f.list().count() == kWordRows.size());
    CHECK_FALSE(f.list().selected());
    const auto first = f.notes();
    const auto before = f.steps();
    // Nothing chosen, nothing written; with the engine stopped nothing plays.
    f.press("midi.words.apply");
    CHECK_FALSE(f.press("midi.words.hear"));
    CHECK_FALSE(f.press("midi.words.current"));
    CHECK(f.steps() == before);
    CHECK(f.notes() == first);
    f.choose("oo");
    f.snapshot("midi-words-off.png");
    CHECK(f.steps() == before);  // choosing is not applying
    CHECK(f.press("midi.words.apply"));
    CHECK_FALSE(f.root->find("midi.words"));
    CHECK(f.steps() == before + 1);
    // Seam returns to its base; Hand is outside the vocabulary and stays.
    CHECK(f.offsets(0) == Amounts{{"Hand", .1}, {"Sing", .12}, {"Vowel", -.15}});
    CHECK(f.offsets(2).empty());
    const auto applied = f.notes();
    f.exec("history.undo", "{}");
    f.frame();
    CHECK(f.notes() == first);
    f.exec("history.redo", "{}");
    f.frame();
    CHECK(f.notes() == applied);
}

TEST_CASE("word popup: from the Lanes menu, Keep others holds the rest of the vocabulary") {
    if (!std::filesystem::exists(kTurnPlayer)) return;
    WordFixture f;
    if (!f.ok) return;
    f.editor->state().selected = {0};
    f.pickLane("Try a word…");
    REQUIRE(f.root->find("midi.words"));
    CHECK(f.press("midi.words.close"));
    CHECK_FALSE(f.root->find("midi.words"));
    f.openWords({0});
    CHECK(f.press("midi.words.keep"));
    f.choose("oo");
    CHECK(f.press("midi.words.apply"));
    CHECK(f.offsets(0) == Amounts{{"Hand", .1}, {"Sing", .12}, {"Vowel", -.15}, {"Seam", .25}});
    // Keep is off again in a new popup: plain clears the whole vocabulary,
    // on the three notes at once, as one step.
    const auto before = f.steps();
    f.openWords({0, 1, 2});
    f.choose("plain");
    CHECK(f.press("midi.words.apply"));
    CHECK(f.steps() == before + 1);
    CHECK(f.offsets(0) == Amounts{{"Hand", .1}});
    CHECK(f.offsets(1) == Amounts{{"Hand", .1}});
    CHECK(f.offsets(2).empty());
}

TEST_CASE("word popup: a unison never merges; a chord takes the word") {
    if (!std::filesystem::exists(kTurnPlayer)) return;
    WordFixture f(R"lua(
play(v,0,69,1,{word="oo"})
play(v,0,69,1,{word="ah"})
play(v,1,64,1)
play(v,1,67,1)
)lua");
    if (!f.ok) return;
    REQUIRE(f.notes().size() == 4);
    f.refused({0, 1}, "da");  // both the same: one strike
    f.refused({0, 1}, "plain");
    const auto before = f.steps();
    f.openWords({0});
    f.choose("da");  // neither unison says da
    CHECK(f.press("midi.words.apply"));
    CHECK(f.steps() == before + 1);
    CHECK(f.notes().size() == 4);
    f.openWords({2, 3});
    f.choose("ah");
    CHECK(f.press("midi.words.apply"));
    CHECK(f.notes().size() == 4);
    CHECK(f.offsets(2) == Amounts{{"Sing", .28}, {"Vowel", .35}});
    CHECK(f.offsets(3) == Amounts{{"Sing", .28}, {"Vowel", .35}});
}

TEST_CASE("word popup: a changed song or selection never takes the chosen word") {
    if (!std::filesystem::exists(kTurnPlayer)) return;
    WordFixture f;
    if (!f.ok) return;
    f.openWords({0});
    f.choose("oo");
    // Another client adds a note ahead of the selection: index 0 is new.
    f.exec("midi.edit", R"({"item":")" + f.item +
                            R"(","ops":[{"op":"add","pitch":60,"start":0,"length":0.25}]})");
    f.frame();
    auto before = f.steps();
    auto written = f.notes();
    if (f.root->find("midi.words")) f.press("midi.words.apply");
    CHECK(f.steps() == before);
    CHECK(f.notes() == written);
    if (f.root->find("midi.words")) f.press("midi.words.close");
    // The selection moves while a word is chosen.
    f.openWords({1});
    f.choose("ah");
    f.editor->state().selected = {3};
    f.frame();
    before = f.steps();
    if (f.root->find("midi.words")) f.press("midi.words.apply");
    CHECK(f.steps() == before);
    CHECK(f.notes() == written);
}

TEST_CASE("word popup: each layer's player gives the same word its own meaning") {
    if (!std::filesystem::exists(kTurnPlayer)) return;
    WordFixture f;
    if (!f.ok) return;
    // One player: no layer menu.
    f.openWords({0});
    f.press("midi.words.layer");
    CHECK_FALSE(f.root->find("midi.words.layers"));
    if (f.root->find("midi.words")) f.press("midi.words.close");
    auto glass =
        f.exec("music.instrument",
               json::writeCompact(json::Value::object(
                   {{"source", kWordKnobs + R"lua(local v = instrument("Glass", sound, {gain=.2,
 words={ah={Seam=1}, da={Vowel=.4}, oo={Sing=-.3,Seam=.5}, plain={}}})
play(v,0,60,1)
)lua"},
                    {"target", "track"},
                    {"length", 2}})));
    const auto layer =
        f.exec("fx.add",
               json::writeCompact(json::Value::object(
                   {{"track", f.made["track"]}, {"index", 1}, {"plugin", glass["plugin"]}})))["fx"]
            .asString();
    f.frame();
    f.openWords({0});
    REQUIRE(f.press("midi.words.layer"));
    ui::Node* menu = f.root->find("midi.words.layers");
    REQUIRE(menu);
    std::size_t rows = 0;
    for (const auto& m : ui::menuItems(*menu)) rows += m.separator ? 0 : 1;
    CHECK(rows == 2);
    f.runRow("midi.words.layers", "Glass");
    f.choose("oo");
    CHECK(f.press("midi.words.apply"));
    // Glass's oo, not Carriage's: Vowel is Glass's too, so it returns to base.
    CHECK(f.offsets(0) == Amounts{{"Hand", .1}, {"Sing", -.3}, {"Seam", .5}});
    const auto popup = f.notes();
    f.exec("history.undo", "{}");
    f.frame();
    f.exec("midi.edit", R"({"item":")" + f.item +
                            R"(","ops":[{"op":"word","notes":[0],"word":"oo","fx":")" + layer +
                            R"("}]})");
    CHECK(f.notes() == popup);
}

TEST_CASE("word popup: a pooled clip says it is shared and takes a word chosen by keys") {
    if (!std::filesystem::exists(kTurnPlayer)) return;
    WordFixture f;
    if (!f.ok) return;
    f.exec("scene.add", R"({"name":"Again"})");
    const auto clip = f.exec("clip.add", R"({"track":")" + f.made["track"].asString() +
                                             R"(","scene":"sc_1","item":")" + f.item +
                                             R"(","pooled":true})")["clip"]
                          .asString();
    REQUIRE(f.editor->open(clip));
    f.frame();
    f.openWords({1});
    if (auto* title = dynamic_cast<ui::Label*>(f.root->find("midi.words.title"))) {
        std::string text = title->text();
        for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        CHECK(text.find("shared") != std::string::npos);
    }
    f.root->focus(&f.list());
    f.root->key(SDLK_DOWN);  // ah
    f.root->key(SDLK_DOWN);  // da
    f.frame();
    REQUIRE(f.list().selected() == std::optional<std::size_t>{1});
    const auto before = f.steps();
    CHECK(f.press("midi.words.apply"));
    CHECK(f.steps() == before + 1);
    // The item the clip shares plays it too.
    CHECK(f.offsets(1) == Amounts{{"Hand", .1}, {"Sing", -.2}, {"Vowel", -.1}, {"Seam", .25}});
}

namespace {
struct Hearing : WordFixture {
    explicit Hearing(const std::string& program = kWordSong) : WordFixture(program) {
        if (!ok) return;
        manualBackend = std::make_unique<engine::DummyBackend>(engine::DummyBackend::Options{
            .mode = engine::DummyBackend::Mode::Manual, .captureFrames = 65536});
        REQUIRE(app->startEngine(*manualBackend, {.sampleRate = 48000, .blockSize = 256},
                                 {.anticipative = false}));
        frame();
    }
    void settleTrial() {
        auto job = editor->hearingJob();
        if (job.empty()) {
            job = hearingBeforeSync;
            REQUIRE_FALSE(job.empty());
        } else {
            CHECK(editor->nextDeadline().has_value());
            auto result = exec("job.wait", json::writeCompact(json::Value::object({{"job", job}})));
            INFO(json::writeCompact(result));
            REQUIRE(result["status"] == "done");
            frame();
        }
        hearingBeforeSync.clear();
        CHECK_FALSE(dispatcher->jobs().status(job));
        REQUIRE(app->audition().status().playing);
        CHECK(app->audition().status().path.starts_with("midi:"));
    }
    std::vector<float> sample() {
        settleTrial();
        manualBackend->run(12);
        app->tick();
        frame();
        const auto end = manualBackend->cycles() * 256;
        const auto& channel = manualBackend->capture().channels.front();
        REQUIRE(channel.size() >= end);
        return {channel.begin() + static_cast<std::ptrdiff_t>(end) - 1024,
                channel.begin() + static_cast<std::ptrdiff_t>(end)};
    }
};
}  // namespace

TEST_CASE("word popup: hear A and B, keep a hand turn, apply and hear it as the current note") {
    if (!std::filesystem::exists(kTurnPlayer)) return;
    Hearing f;
    if (!f.ok) return;
    // The device includes the live master's dither. Linear summing must
    // match sample for sample as well as the preview files do.
    bool console = true;
    SUBCASE("the default console") {}
    SUBCASE("linear sum") {
        console = false;
        f.exec("project.set", R"({"console9":false})");
        f.frame();
    }
    const auto error = [](const auto& a, const auto& b) {
        double peak = 0;
        REQUIRE(a.size() == b.size());
        for (std::size_t i = 0; i < a.size(); ++i)
            peak = std::max(peak, std::abs(double(a[i]) - double(b[i])));
        return peak;
    };
    const auto tolerance = console ? 1e-6 : 0.;
    const auto version = f.app->head().version;
    const auto notes = f.notes();
    f.openWords({0});
    REQUIRE(f.root->focused() == &f.list());
    f.root->key(SDLK_A);
    const auto asPlayed = f.sample();
    CHECK(*std::max_element(asPlayed.begin(), asPlayed.end()) > .01f);
    f.root->key(SDLK_DOWN);
    const auto bright = f.sample();
    CHECK(error(bright, asPlayed) > .01);
    f.snapshot("midi-words.png");
    f.root->key(SDLK_A);
    CHECK(error(f.sample(), asPlayed) <= tolerance);
    f.root->key(SDLK_B);
    CHECK(error(f.sample(), bright) <= tolerance);
    REQUIRE(f.press("midi.words.keep"));
    const auto kept = f.sample();
    CHECK(error(kept, bright) > .001);
    CHECK(error(kept, asPlayed) > .01);
    f.snapshot("midi-words-keep.png");
    CHECK(f.app->head().version == version);
    CHECK(f.notes() == notes);
    CHECK(f.press("midi.words.apply"));
    CHECK_FALSE(f.app->audition().status().playing);
    CHECK(f.editor->state().selected == std::set<std::size_t>{0});
    f.openWords({0});
    REQUIRE(f.press("midi.words.current"));
    CHECK(error(f.sample(), kept) <= tolerance);
    CHECK(f.press("midi.words.stop"));
    CHECK_FALSE(f.app->audition().status().playing);
    f.root->key(SDLK_ESCAPE);
    f.frame();
    f.exec("history.undo", "{}");
    CHECK(f.notes() == notes);
}

TEST_CASE(
    "word popup: changing the plug-in load mode invalidates a trial without losing the note") {
    if (!std::filesystem::exists(kTurnPlayer)) return;
    WordFixture f;
    if (!f.ok) return;
    auto loading = [&](const char* mode) {
        f.exec("plugin.override", json::writeCompact(json::Value::object(
                                      {{"plugin", f.made["plugin"]}, {"mode", mode}})));
    };
    f.openWords({0});
    f.choose("ah");
    const auto version = f.app->head().version;
    loading("disable");
    f.press("midi.words.apply");
    CHECK(f.app->head().version == version);
    CHECK(f.editor->state().selected == std::set<std::size_t>{0});
    CHECK(f.press("midi.words.close"));
    f.openWords({0});
    CHECK(f.list().count() == 0);
    CHECK(f.root->find("midi.words.message")->valueText().find("disabled") != std::string::npos);
    CHECK(f.press("midi.words.close"));
    loading("normal");
    f.frame();
    CHECK(f.editor->state().selected == std::set<std::size_t>{0});
    f.openWords({0});
    CHECK(f.list().count() == kWordRows.size());
    f.choose("ah");
    CHECK(f.press("midi.words.apply"));
    CHECK(f.offsets(0) == Amounts{{"Sing", .28}, {"Vowel", .35}, {"Hand", .1}});
}

TEST_CASE("word popup: a word already on the note can be heard without an empty edit") {
    if (!std::filesystem::exists(kTurnPlayer)) return;
    Hearing f;
    if (!f.ok) return;
    const auto version = f.app->head().version;
    f.openWords({0});
    f.choose("da");
    f.settleTrial();
    CHECK(f.root->find("midi.words.message")->valueText().find("already") != std::string::npos);
    CHECK_FALSE(f.press("midi.words.apply"));
    CHECK(f.app->head().version == version);
}

TEST_CASE("word popup: rapid stepping, Stop, Escape and a newer audition own their sounds") {
    if (!std::filesystem::exists(kTurnPlayer)) return;
    Hearing f;
    if (!f.ok) return;
    const auto before = f.app->head().version;
    f.openWords({0, 1});
    f.list().select(0, true);
    const auto old = f.editor->hearingJob();
    REQUIRE_FALSE(old.empty());
    f.list().select(2, true);
    const auto fresh = f.editor->hearingJob();
    REQUIRE_FALSE(fresh.empty());
    CHECK_FALSE(f.dispatcher->jobs().status(old));
    CHECK(old != fresh);
    f.settleTrial();
    CHECK(f.root->find("midi.words.message")->valueText().find("oo") != std::string::npos);
    f.snapshot("midi-words-pair.png");
    f.exec("music.preview", R"lua({"source":"emit(sine(330),0,1)","play":true})lua");
    const auto other = f.app->audition().status().path;
    REQUIRE(other.starts_with("music:"));
    f.root->key(SDLK_ESCAPE);
    f.frame();
    CHECK_FALSE(f.root->find("midi.words"));
    CHECK(f.app->audition().status().path == other);
    CHECK(f.app->audition().status().playing);
    f.exec("audition.stop", "{}");
    f.openWords({0});
    f.list().select(0, true);
    const auto trial = f.editor->hearingJob();
    REQUIRE_FALSE(trial.empty());
    f.root->key(SDLK_ESCAPE);
    CHECK_FALSE(f.dispatcher->jobs().status(trial));
    f.frame();
    CHECK_FALSE(f.app->audition().status().playing);
    f.openWords({0});
    f.list().select(0, true);
    const auto posted = f.editor->hearingJob();
    REQUIRE_FALSE(posted.empty());
    f.exec("job.wait", json::writeCompact(json::Value::object({{"job", posted}})));
    REQUIRE(f.app->audition().status().playing);
    // It finished between UI passes. The popup can still stop its own sound.
    f.editor->close();
    CHECK_FALSE(f.app->audition().status().playing);
    CHECK_FALSE(f.dispatcher->jobs().status(posted));
    CHECK_FALSE(f.root->find("midi.words"));
    CHECK(f.app->head().version == before);
}

TEST_CASE("word popup: a unison collision is explained before Apply") {
    if (!std::filesystem::exists(kTurnPlayer)) return;
    Hearing f("play(v,0,65,1,{word='da'}) play(v,0,65,1,{word='ah'})");
    if (!f.ok) return;
    const auto v = f.app->head().version;
    f.openWords({0, 1});
    f.choose("oo");
    CHECK(f.editor->hearingJob().empty());
    CHECK_FALSE(f.root->find("midi.words.apply")->enabled);
    CHECK(f.root->find("midi.words.message")->valueText().find("merge") != std::string::npos);
    f.snapshot("midi-words-unison.png");
    REQUIRE(f.press("midi.words.keep"));
    f.settleTrial();
    CHECK(f.root->find("midi.words.apply")->enabled);
    CHECK(f.app->head().version == v);
}

TEST_CASE("word popup: Apply and the knob columns fit a small window") {
    if (!std::filesystem::exists(kTurnPlayer)) return;
    int width = 480, height = 320;
    SUBCASE("short") {
        width = 800;
        height = 300;
    }
    SUBCASE("narrow") {}
    WordFixture f(kWordSong, width, height);
    if (!f.ok) return;
    f.openWords({0});
    f.choose("ah");
    const auto bounds = f.root->find("midi.words")->bounds();
    for (const auto id : {"current", "hear", "close", "apply", "stop", "list", "changes"}) {
        INFO(id);
        const auto b = f.root->find(std::string("midi.words.") + id)->bounds();
        CHECK(b.right() <= bounds.right());
        CHECK(b.bottom() <= bounds.bottom());
        CHECK(b.h >= 26);
    }
    CHECK(f.root->find("midi.words.knob")->bounds().w >= 58);
    f.snapshot(width == 480 ? "midi-words-narrow.png" : "midi-words-short.png");
    REQUIRE(f.press("midi.words.apply"));
    CHECK_FALSE(f.root->popupOpen());
    CHECK(f.offsets(0) == Amounts{{"Sing", .28}, {"Vowel", .35}, {"Hand", .1}});
}

TEST_CASE("word popup: the keyboard stays inside while reading the comparison") {
    if (!std::filesystem::exists(kTurnPlayer)) return;
    Hearing f;
    if (!f.ok) return;
    f.openWords({0});
    f.press("midi.words.title");
    f.root->key(SDLK_TAB, ui::kShift);
    REQUIRE(f.root->focused() == f.root->find("midi.words.close"));
    f.press("midi.words.message");
    f.root->key(SDLK_A);
    f.settleTrial();
    f.press("midi.words.explain");
    f.root->key(SDLK_SPACE);
    f.frame();
    CHECK_FALSE(f.app->audition().status().playing);
    f.press("midi.words.changes");
    f.root->key(SDLK_DOWN);
    f.settleTrial();
    CHECK(f.list().valueText() == "0");
    f.press("midi.words.knob");
    f.root->key(SDLK_B);
    f.settleTrial();
    f.root->key(SDLK_ESCAPE);
    f.frame();
    CHECK_FALSE(f.app->audition().status().playing);
}

TEST_CASE("word popup: an older knob with the same key is not an unchanged proposal") {
    if (!std::filesystem::exists(kTurnPlayer)) return;
    WordFixture f;
    if (!f.ok) return;
    auto notes = f.notes();
    json::Value sing;
    for (const auto& turn : notes.at(0).find("turns")->asArray()) {
        if (turn.find("knob")->find("name")->asString() == "Sing") sing = *turn.find("knob");
    }
    REQUIRE(sing.find("key"));
    sing["max"] = 2;
    f.exec("midi.edit", R"({"item":")" + f.item +
                            R"(","ops":[{"op":"set_turns","notes":[2],"settings":[{"knob":)" +
                            json::writeCompact(sing) + R"(,"amount":0.25}]}]})");
    f.frame();
    f.openWords({2});
    f.choose("plain");
    const auto status = [&] { return f.root->find("midi.words.message")->valueText(); };
    INFO(status());
    CHECK(status().find("different knob") != std::string::npos);
    CHECK_FALSE(f.root->find("midi.words.apply")->enabled);
    REQUIRE(f.press("midi.words.keep"));
    CHECK(status().find("already") != std::string::npos);
    f.choose("ah");
    CHECK(status().find("different knob") != std::string::npos);
    CHECK_FALSE(f.root->find("midi.words.apply")->enabled);
}

TEST_CASE("word popup: a voice in a rack is offered with the reason it has no words") {
    if (!std::filesystem::exists(kTurnPlayer)) return;
    Fixture f({kTurnPlayer});
    if (!f.ok) return;
    REQUIRE(f.editor->open(f.item));
    f.frame();
    const auto offered = [&] {
        const auto rows = f.lanesMenu();
        return std::find(rows.begin(), rows.end(), "Try a word…") != rows.end();
    };
    f.exec("rack.add", R"({"track":"tr_1"})");
    f.exec("module.add", R"({"rack":"rk_1","type":"notes"})");
    f.frame();
    CHECK_FALSE(offered());
    f.exec("music.instrument",
           json::writeCompact(json::Value::object({{"source", kWordVoice + kWordSong},
                                                   {"target", "rack"},
                                                   {"rack", "rk_1"},
                                                   {"instrument", "Carriage"}})));
    f.frame();
    REQUIRE(offered());
    std::string notice;
    f.notices.onError = [&](const std::string& text) { notice = text; };
    const auto version = f.app->head().version;
    f.editor->state().selected = {0};
    f.pickLane("Try a word…");
    f.frame();
    CHECK_FALSE(f.root->find("midi.words"));
    CHECK(notice.find("Carriage is in a rack") != std::string::npos);
    CHECK(f.app->head().version == version);
    f.notices.onError = {};
}

TEST_CASE("word popup: selection is required and the frozen track keeps its explanation") {
    if (!std::filesystem::exists(kTurnPlayer)) return;
    Hearing f;
    if (!f.ok) return;
    f.editor->state().selected.clear();
    REQUIRE(f.press("midi.lanes"));
    auto* menu = f.root->find("midi.lanes.menu");
    REQUIRE(menu);
    bool offered = false;
    for (const auto& row : ui::menuItems(*menu))
        if (row.label == "Try a word…") {
            offered = true;
            CHECK_FALSE(row.enabled);
        }
    CHECK(offered);
    f.root->closePopup();
    f.exec("track.freeze", json::writeCompact(json::Value::object({{"track", f.made["track"]}})));
    f.frame();
    f.openWords({0});
    const auto before = f.root->find("midi.words.message")->valueText();
    CHECK(before.find("Unfreeze") != std::string::npos);
    CHECK_FALSE(f.root->find("midi.words.current")->enabled);
    f.root->key(SDLK_A);
    f.frame();
    CHECK(f.editor->hearingJob().empty());
    CHECK(f.root->find("midi.words.message")->valueText() == before);
}

namespace {
struct FingerFixture : Fixture {
    using Fixture::Fixture;
    void openLane(std::size_t note = 0) {
        REQUIRE(editor->open(item));
        frame();
        select(note);
        pickLane("Finger pressure");
        frame();
        REQUIRE(root->find("midi.pressure")->visibleInTree());
        CHECK_FALSE(root->find("midi.cc")->visibleInTree());
    }

    void select(std::size_t note) {
        REQUIRE(note < editor->state().notes.size());
        editor->state().selected = {note};
        frame();
    }

    json::Value pressure(std::string id = {}) {
        if (id.empty()) id = item;
        return exec("midi.notes",
                    R"({"item":")" + id + R"(","poly_pressure":true})")["poly_pressure"];
    }

    ui::Point touch(double beat, int value) {
        const auto b = root->find("midi.pressure")->bounds();
        return {at(beat, 60).x, b.bottom() - 5 - (b.h - 27) * static_cast<float>(value) / 127.f};
    }
};
}  // namespace

TEST_CASE("finger pressure: a sweep is one exact curve inside one note with the others intact") {
    FingerFixture f;
    if (!f.ok) return;
    f.exec("midi.edit", R"({"item":")" + f.item + R"(","ops":[
      {"op":"poly_pressure.set","pitch":60,"points":[{"beat":0,"value":43},{"beat":0.43,"value":31},{"beat":1,"value":5}]},
      {"op":"poly_pressure.set","pitch":60,"channel":4,"points":[{"beat":0.25,"value":45}]},
      {"op":"poly_pressure.set","pitch":64,"points":[{"beat":0.25,"value":59}]},
      {"op":"cc.set","number":60,"points":[{"beat":0.34,"value":95}]}]})");
    const auto before = f.pressure();
    const auto notes = f.notes();
    f.openLane();
    const auto n = f.steps();
    using T = ui::PointerEvent::Type;
    f.pointer(T::Down, f.touch(0, 0));
    f.pointer(T::Move, f.touch(.5, 127));
    CHECK(f.pressure() == before);
    f.pointer(T::Up, f.touch(1.5, 12));
    REQUIRE(f.steps() == n + 1);
    CHECK(f.notes() == notes);
    CHECK(f.editor->state().selected == std::set<std::size_t>{0});
    auto after = f.pressure();
    auto outside = json::Value::array();
    std::vector<std::pair<int, int>> curve;
    for (const auto& p : after.asArray()) {
        const auto t = static_cast<int>(std::lround(p.find("beat")->asDouble() * 960));
        if (p.find("pitch")->asInt() == 60 && !p.find("channel") && t >= 0 && t < 960)
            curve.emplace_back(t, static_cast<int>(p.find("value")->asInt()));
        else
            outside.push_back(p);
    }
    f.snapshot("midi-finger-pressure.png");
    REQUIRE(curve.size() >= 48);
    CHECK(curve.front() == std::pair{0, 0});
    CHECK(curve.back() == std::pair{959, 12});
    for (auto [t, v] : curve) {
        const double expected = t < 480 ? t * 127. / 480. : 127. - (t - 480) * 115. / 479.;
        CHECK(std::abs(v - expected) <= .501);
    }
    CHECK(outside.size() == 3);
    for (const auto& p : outside.asArray())
        CHECK(std::find(before.asArray().begin(), before.asArray().end(), p) !=
              before.asArray().end());
    const auto cc = f.exec("midi.notes", R"({"item":")" + f.item + R"("})")["cc"];
    REQUIRE(cc.size() == 1);
    CHECK(cc.asArray().front().find("value")->asInt() == 95);
    f.exec("history.undo", "{}");
    f.frame();
    CHECK(f.pressure() == before);
    CHECK(f.editor->state().selected == std::set<std::size_t>{0});
    f.exec("history.redo", "{}");
    f.frame();
    CHECK(f.pressure() == after);
    CHECK(f.editor->state().selected == std::set<std::size_t>{0});
}

TEST_CASE("finger pressure: retrace a stroke, then erase the middle only, even with Snap on") {
    FingerFixture f;
    if (!f.ok) return;
    f.openLane(1);
    f.editor->state().snap = true;
    f.editor->state().grid = 1.;
    const auto n = f.steps();
    using T = ui::PointerEvent::Type;
    f.pointer(T::Down, f.touch(1.125, 0));
    f.pointer(T::Move, f.touch(1.875, 110));
    f.pointer(T::Move, f.touch(1.625, 12));
    f.pointer(T::Up, f.touch(1.625, 10));
    REQUIRE(f.steps() == n + 1);
    const auto before = f.pressure();
    REQUIRE(before.size() > 18);
    auto kept = json::Value::array();
    bool anchor = false;
    for (const auto& p : before.asArray()) {
        CHECK(p.find("pitch")->asInt() == 64);
        const double t = p.find("beat")->asDouble();
        if (t < 1.4 || t > 1.8) kept.push_back(p);
        if (t == 1.625) {
            anchor = true;
            CHECK(p.find("value")->asInt() == 10);
        }
    }
    CHECK(anchor);
    CHECK(before.asArray().back().find("value")->asInt() == 110);
    f.drag(f.touch(1.8, 0), f.touch(1.4, 120), {.mods = ui::kAlt});
    CHECK(f.steps() == n + 2);
    CHECK(f.pressure() == kept);
    f.drag(f.touch(1.8, 0), f.touch(1.4, 120), {.mods = ui::kAlt});
    CHECK(f.steps() == n + 2);
    f.root->pointer({T::Down, f.touch(1, 12), 3});
    f.root->pointer({T::Up, f.touch(2, 20), 3});
    f.frame();
    CHECK(f.pressure().size() == 0);
    f.exec("history.undo", "{}");
    CHECK(f.pressure() == kept);
}

TEST_CASE(
    "finger pressure: select one finger, on the written key across a wrapped offset and rate") {
    FingerFixture f({}, 820, 480);
    if (!f.ok) return;
    f.exec("item.set", R"({"item":")" + f.item + R"(","length":12,"loop":true})");
    const auto take = f.app->head().items.find(*model::Id::parse(f.item))->activeTake->str();
    f.exec("take.set", R"({"take":")" + take + R"(","start_offset":4,"playrate":2})");
    f.exec("key.set", R"({"at":0,"tonic":"E","scale":"minor"})");
    followTake(f, R"([{"beat":0,"type":"key","tonic":"C","scale":"major"}])", "key");
    f.openLane();
    auto& s = f.editor->state();
    REQUIRE(s.following);
    CHECK(s.frameShift == near(2));
    CHECK(s.notes[0].start == near(0));
    f.click(f.touch(.125, 71));
    auto points = f.pressure();
    REQUIRE(points.size() == 1);
    CHECK(points.asArray().front()["beat"].asDouble() == near(-1.875));
    CHECK(points.asArray().front()["pitch"].asInt() == 60);
    // The written C sounds E, and its pressure goes there. Use the same pressure lane in both
    // views.
    f.editor->loadLayout(json::parse(R"({"written":true})").value());
    f.frame();
    f.click(f.touch(.25, 118));
    points = f.pressure();
    REQUIRE(points.size() == 2);
    CHECK(points.asArray().back()["beat"].asDouble() == near(-1.75));
    CHECK(points.asArray().back()["pitch"].asInt() == 60);
    f.select(1);
    f.click(f.touch(.625, 18));
    points = f.pressure();
    REQUIRE(points.size() == 3);
    CHECK(points.asArray().back()["pitch"].asInt() == 64);
    CHECK(points.asArray().back()["beat"].asDouble() == near(-1.375));
    f.snapshot("midi-finger-pressure-small.png");
}

TEST_CASE("finger pressure: clip edits follow the channel even for two unisons and a pool") {
    FingerFixture f;
    if (!f.ok) return;
    f.exec("midi.edit", R"({"item":")" + f.item + R"(","ops":[
        {"op":"add","pitch":60,"start":0,"length":2,"channel":13},
        {"op":"add","pitch":60,"start":0.5,"length":1,"channel":13}]})");
    f.exec("scene.add", R"({"name":"Again"})");
    const auto item = f.item;
    f.item = f.exec("clip.add", R"({"track":"tr_1","scene":"sc_1","item":")" + item +
                                    R"(","pooled":true})")["clip"]
                 .asString();
    f.openLane();
    auto& s = f.editor->state();
    REQUIRE(s.notes.size() == 6);
    f.select(s.notes[0].channel == 13 ? 0 : 1);
    f.click(f.touch(.75, 100));
    auto points = f.pressure();
    REQUIRE(points.size() == 1);
    CHECK(points.asArray().front()["channel"].asInt() == 13);
    CHECK(points == f.pressure(item));
    f.select(2);
    f.click(f.touch(.75, 71));  // one address in both unisons
    points = f.pressure();
    REQUIRE(points.size() == 1);
    CHECK(points.asArray().front()["value"].asInt() == 71);
    CHECK(points == f.pressure(item));
    f.exec("history.undo", "{}");
    f.frame();
    CHECK(f.pressure(item).asArray().front()["value"].asInt() == 100);
}

TEST_CASE("finger pressure: stale, cancelled, outside and ambiguous strokes make no edit") {
    FingerFixture f;
    if (!f.ok) return;
    f.openLane();
    using T = ui::PointerEvent::Type;
    const auto before = f.steps();
    f.drag(f.touch(2.5, 20), f.touch(.8, 40));
    f.editor->selectNone();
    f.frame();
    f.drag(f.touch(.5, 20), f.touch(.6, 40));
    f.editor->selectAll();
    f.frame();
    f.drag(f.touch(.5, 20), f.touch(.6, 40));
    CHECK(f.steps() == before);
    f.select(0);
    auto start = [&] {
        f.pointer(T::Down, f.touch(.1, 1));
        f.pointer(T::Move, f.touch(.5, 99));
    };
    start();
    f.root->key(SDLK_ESCAPE);
    f.pointer(T::Up, f.touch(.9, 3));
    CHECK(f.steps() == before);
    start();
    f.select(1);
    f.pointer(T::Up, f.touch(1.25, 51));
    CHECK(f.steps() == before);
    f.select(0);
    start();
    f.exec("midi.edit",
           R"({"item":")" + f.item + R"(","ops":[{"op":"add","pitch":52,"start":0,"length":1}]})");
    f.root->pointer({T::Up, f.touch(.75, 13), 1});  // before sync
    f.frame();
    CHECK(f.steps() == before + 1);
    CHECK(f.pressure().size() == 0);
    f.select(0);
    start();
    f.exec("history.undo", "{}");
    f.frame();
    f.pointer(T::Up, f.touch(.75, 13));
    CHECK(f.pressure().size() == 0);
}

TEST_CASE("finger pressure: the note menu and lane menu share the same controller space") {
    FingerFixture f;
    if (!f.ok) return;
    REQUIRE(f.editor->open(f.item));
    f.frame();
    f.pickLane("CC 11 expression");
    auto* cc = f.root->find("midi.cc");
    auto* pressure = f.root->find("midi.pressure");
    REQUIRE(cc);
    REQUIRE(pressure);
    CHECK_FALSE(pressure->visible);
    const auto p = f.at(1.5, 64);
    using T = ui::PointerEvent::Type;
    f.root->pointer({T::Down, p, 3});
    f.root->pointer({T::Up, p, 3});
    f.frame();
    auto* menu = f.root->find("midi.menu");
    REQUIRE(menu);
    std::function<void()> show;
    for (const auto& row : ui::menuItems(*menu))
        if (row.label == "Draw finger pressure" && row.enabled) show = row.run;
    REQUIRE(show);
    f.root->closePopup();
    show();
    f.frame();
    CHECK(pressure->visible);
    CHECK_FALSE(cc->visible);
    CHECK(f.editor->state().selected == std::set<std::size_t>{1});
    auto layout = f.editor->saveLayout();
    CHECK(layout["pressure"].asBool());
    CHECK(layout["cc"].asInt() == 11);
    f.pickLane("Finger pressure");
    CHECK_FALSE(pressure->visible);
    CHECK(cc->visible);
    CHECK(f.editor->state().ccNumber == 11);
    f.editor->loadLayout(layout);
    f.frame();
    CHECK(pressure->visible);
    CHECK_FALSE(cc->visible);
    f.pickLane("CC 11 expression");
    CHECK_FALSE(pressure->visible);
    CHECK(cc->visible);
    f.actions->invoke("ui.midi.pressure");
    f.frame();
    CHECK(pressure->visible);
    CHECK_FALSE(cc->visible);
}

TEST_CASE("hear selection: the roll, its key and the word popup play the same notes") {
    if (!std::filesystem::exists(kTurnPlayer)) return;
    Hearing f;
    if (!f.ok) return;
    f.exec("project.set", R"({"console9":false})");
    f.frame();
    const auto before = f.app->head().version;
    auto& s = f.editor->state();
    const auto p = f.at(.125, 69);
    f.click(p);
    REQUIRE(s.selected == std::set<std::size_t>{0});
    f.root->key(SDLK_A);
    // Exercise the ordering where the input frame collects the completed job.
    const auto job = f.editor->hearingJob();
    REQUIRE_FALSE(job.empty());
    auto result = f.exec("job.wait", json::writeCompact(json::Value::object({{"job", job}})));
    REQUIRE(result["status"] == "done");
    f.frame();
    REQUIRE(f.editor->hearingJob().empty());
    const auto one = f.sample();
    CHECK(*std::max_element(one.begin(), one.end()) > .01f);
    f.root->key(SDLK_A);
    CHECK_FALSE(f.app->audition().status().playing);
    using T = ui::PointerEvent::Type;
    f.root->pointer({T::Down, p, 3});
    f.root->pointer({T::Up, p, 3});
    f.frame();
    f.runRow("midi.menu", "Hear selection");
    CHECK(f.sample() == one);
    f.openWords({0});
    CHECK_FALSE(f.app->audition().status().playing);
    f.root->key(SDLK_A);
    CHECK(f.sample() == one);
    REQUIRE(f.press("midi.words.close"));
    CHECK_FALSE(f.app->audition().status().playing);
    CHECK(f.app->head().version == before);
}

TEST_CASE("hear selection: draw a crescendo on one of two held keys and hear it on its own") {
    if (!std::filesystem::exists(kTurnPlayer)) return;
    Hearing f;
    if (!f.ok) return;
    f.exec("project.set", R"({"console9":false})");
    const std::string score = R"(
local v = instrument("Air",sine(pitch)*(.05+pressure)*adsr(.001,0,1,.1),{gain=.4})
play(v,0,60,1)
play(v,0,69,1)
)";
    const auto voice =
        f.exec("music.instrument",
               json::writeCompact(json::Value::object(
                   {{"source", score}, {"length", 2}, {"copy_notes", true}, {"target", "track"}})));
    f.item = voice.find("item")->asString();
    REQUIRE(f.editor->open(f.item));
    f.frame();
    f.pickLane("Finger pressure");
    auto& s = f.editor->state();
    auto* button = f.root->find("midi.pressure.hear");
    const auto lane = f.root->find("midi.pressure")->bounds();
    REQUIRE(button);
    f.frame();
    CHECK_FALSE(button->enabled);
    const auto hear = [&](std::size_t i) {
        s.selected = {i};
        f.frame();
        REQUIRE(button->enabled);
        CHECK(button->valueText() == "Hear");
        REQUIRE(f.press("midi.pressure.hear"));
        const auto samples = f.sample();
        CHECK(button->valueText() == "Stop");
        REQUIRE(f.press("midi.pressure.hear"));
        CHECK_FALSE(f.app->audition().status().playing);
        return samples;
    };
    const auto before = f.steps();
    const auto bottom = hear(0);
    const auto top = hear(1);
    const auto under = [&](double beat, float a) {
        return ui::Point{f.at(beat, 69).x, lane.bottom() - 5 - (lane.h - 27) * a};
    };
    f.drag(under(0, 0), under(.063, 1));
    f.snapshot("midi-hear-pressure.png");
    const auto loud = hear(1);
    CHECK(*std::max_element(loud.begin(), loud.end()) >
          10 * *std::max_element(top.begin(), top.end()));
    CHECK(hear(0) == bottom);
    CHECK(f.steps() == before + 1);
    f.exec("history.undo", "{}");
    f.frame();
    CHECK(hear(1) == top);
    CHECK(hear(0) == bottom);
}

TEST_CASE("hear selection: stale jobs, closing the roll and a later audition") {
    if (!std::filesystem::exists(kTurnPlayer)) return;
    Hearing f;
    if (!f.ok) return;
    auto& s = f.editor->state();
    s.selected = {0, 1};
    f.actions->invoke("ui.midi.hear");
    auto job = f.editor->hearingJob();
    REQUIRE_FALSE(job.empty());
    s.selected = {1};
    f.frame();
    CHECK_FALSE(f.dispatcher->jobs().status(job));
    CHECK_FALSE(f.app->audition().status().playing);
    f.actions->invoke("ui.midi.hear");
    job = f.editor->hearingJob();
    REQUIRE_FALSE(job.empty());
    f.exec("job.wait", json::writeCompact(json::Value::object({{"job", job}})));
    REQUIRE(f.app->audition().status().playing);
    f.editor->close();
    CHECK_FALSE(f.app->audition().status().playing);
    CHECK_FALSE(f.dispatcher->jobs().status(job));
    REQUIRE(f.editor->open(f.item));
    f.frame();
    s.selected = {2};
    f.actions->invoke("ui.midi.hear");
    f.settleTrial();
    f.exec("music.preview", R"lua({"source":"emit(sine(330),0,1)","play":true})lua");
    const auto path = f.app->audition().status().path;
    REQUIRE(path.starts_with("music:"));
    f.editor->close();
    CHECK(f.app->audition().status().playing);
    CHECK(f.app->audition().status().path == path);
}

namespace {
ui::Point listenAt(Hearing& f, double beat) {
    return {f.at(beat, 69).x, f.root->find("midi.bars")->bounds().y + 7};
}
}  // namespace

TEST_CASE("hear selection: mark two beats of a held note and replay after a pressure edit") {
    if (!std::filesystem::exists(kTurnPlayer)) return;
    Hearing f;
    if (!f.ok) return;
    f.exec("project.set", R"({"console9":false})");
    const std::string score = R"(
local v = instrument("Lung",sine(pitch)*(.08+pressure)*adsr(.001,0,1,.1),{gain=.4})
play(v,0,69,5)
)";
    auto voice =
        f.exec("music.instrument",
               json::writeCompact(json::Value::object(
                   {{"source", score}, {"length", 6}, {"copy_notes", true}, {"target", "track"}})));
    f.item = voice.find("item")->asString();
    REQUIRE(f.editor->open(f.item));
    f.frame();
    f.pickLane("Finger pressure");
    auto& s = f.editor->state();
    s.selected = {0};
    s.snap = true;
    s.grid = .25;
    f.frame();
    const auto before = f.steps();
    f.drag(listenAt(f, 4.04), listenAt(f, 1.96));
    auto first = f.sample();
    CHECK(f.app->audition().status().seconds == doctest::Approx(1.));
    CHECK(f.steps() == before);
    CHECK(s.selected == std::set<std::size_t>{0});
    f.root->key(SDLK_A);
    CHECK_FALSE(f.app->audition().status().playing);
    const auto lane = f.root->find("midi.pressure")->bounds();
    const auto high = [&](double beat) { return ui::Point{f.at(beat, 69).x, lane.y + 24}; };
    f.drag(high(.3), high(1.5));
    CHECK(f.steps() == before + 1);
    REQUIRE(f.press("midi.pressure.hear"));
    const auto next = f.sample();
    CHECK(f.app->audition().status().seconds == doctest::Approx(1.));
    CHECK(*std::max_element(next.begin(), next.end()) >
          5.f * *std::max_element(first.begin(), first.end()));
    f.snapshot("midi-hear-passage.png");
    REQUIRE(f.press("midi.pressure.hear"));
    f.exec("history.undo", "{}");
    f.frame();
    f.root->key(SDLK_A);
    CHECK(f.sample() == first);
    CHECK(f.app->audition().status().seconds == doctest::Approx(1.));
    f.click(listenAt(f, 2.5));
    CHECK_FALSE(f.app->audition().status().playing);
    f.root->key(SDLK_A);
    f.settleTrial();
    CHECK(f.app->audition().status().seconds > 2.5);
    CHECK(f.steps() == before);
}

TEST_CASE("hear selection: a ruler gesture belongs to its song, selection and pass") {
    if (!std::filesystem::exists(kTurnPlayer)) return;
    Hearing f;
    if (!f.ok) return;
    using T = ui::PointerEvent::Type;
    auto& s = f.editor->state();
    s.selected = {0, 1};
    s.snap = false;
    f.frame();
    const auto start = listenAt(f, .1), end = listenAt(f, .4);
    f.drag(start, end);
    f.settleTrial();
    CHECK(f.app->audition().status().seconds == doctest::Approx(.15));
    f.root->key(SDLK_A);
    f.pointer(T::Down, listenAt(f, .2));
    f.pointer(T::Move, listenAt(f, .7));
    SUBCASE("Escape") { f.root->key(SDLK_ESCAPE); }
    SUBCASE("Capture lost") { f.root->releaseWithin(f.root->find("midi.bars")); }
    SUBCASE("Selection changed") { s.selected = {1}; }
    SUBCASE("Song changed") {
        f.exec("midi.edit", R"({"item":")" + f.item +
                                R"(","ops":[{"op":"add","start":0,"length":1,"pitch":52}]})");
    }
    f.pointer(T::Up, listenAt(f, .7));
    CHECK(f.editor->hearingJob().empty());
    CHECK_FALSE(f.app->audition().status().playing);
    if (s.selected.empty()) return;
    f.root->focus(f.editor->roll());
    f.root->key(SDLK_A);
    f.settleTrial();
    if (s.selected.size() == 2)
        CHECK(f.app->audition().status().seconds == doctest::Approx(.15));
    else
        CHECK(f.app->audition().status().seconds > .6);
}

TEST_CASE("hear selection: ruler uses the drawn beats for a slipped loop and a launcher clip") {
    if (!std::filesystem::exists(kTurnPlayer)) return;
    Hearing f;
    if (!f.ok) return;
    auto& s = f.editor->state();
    SUBCASE("two whole cycles omitted from the roll") {
        f.exec("item.set", R"({"item":")" + f.item + R"(","length":6,"position":5,"loop":true})");
        f.exec("take.set",
               R"({"take":")" + f.made["take"].asString() + R"(","start_offset":4,"playrate":2})");
        f.frame();
        CHECK(s.frameShift == doctest::Approx(2));
        CHECK(s.notes.at(2).start == doctest::Approx(.5));
    }
    SUBCASE("launch inside a clip") {
        f.exec("scene.add", R"({"name":"Lift"})");
        auto clip =
            f.exec("clip.add", json::writeCompact(json::Value::object({{"track", f.made["track"]},
                                                                       {"scene", "sc_1"},
                                                                       {"item", f.item},
                                                                       {"pooled", true}})));
        f.exec("clip.set", R"({"clip":"cl_1","loop":{"on":true,"start":0.375,"length":1}})");
        REQUIRE(f.editor->open(clip["clip"].asString()));
        f.frame();
        CHECK(s.notes.at(2).start == doctest::Approx(1));
    }
    s.selected = {2};
    s.grid = 1;
    s.snap = true;
    f.frame();
    const auto n = s.notes.at(2).start;
    const auto v = f.app->head().version;
    f.drag(listenAt(f, n + .05), listenAt(f, n + .20), {.mods = ui::kAlt});
    f.settleTrial();
    CHECK(f.app->audition().status().seconds == doctest::Approx(.075).epsilon(.001));
    REQUIRE(f.press("midi.bars.hear"));
    CHECK_FALSE(s.passage);
    CHECK_FALSE(f.app->audition().status().playing);
    f.frame();
    REQUIRE(f.press("midi.bars.hear"));
    f.settleTrial();
    CHECK(f.app->audition().status().seconds > .15);
    CHECK(f.app->head().version == v);
}
