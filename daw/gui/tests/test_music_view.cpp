// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the music editor's page says about each kind of draft
// (docs/specs/gui-editors.md#music-code), without a window.
#include <doctest/doctest.h>
#include <string>

#include "music/music_view.h"
#include "music_desk.h"

using namespace supple;
using namespace supple::gui::music_view;
using gui::music_draft::RackNotes;
using gui::test::Desk;
using gui::test::make;
using model::Id;
using model::Kind;

namespace {
// A desk whose draft has just been checked: eight dry notes by "Bell".
struct Checked : Desk {
    gui::music_results::Check check;
    Facts facts;

    Checked() : facts{draft, song, check} {
        check.kind = "audio";
        check.events = 8;
        check.seconds = 2.5;
        check.instruments = {"Bell"};
        check.instrumentNodes = {{"Bell", 12}};
        check.liveNodeLimit = 100;
        facts.checked = facts.sameCode = facts.everChecked = true;
        facts.voice = "Bell";
    }
    View view() const { return describe(facts); }
    // A drawing on lane en_1, over a curve or into another drawing.
    void onLane(const char* blocked) {
        draft.env = Id{Kind::Envelope, 1};
        facts.lane = "Volume";
        check.kind = "automation";
        check.blocked.emplace();
        check.blocked->code = blocked;
        check.blocked->message = "The span is taken.";
        check.blocked->hint = "Move it.";
    }
};
bool contains(const std::string& text, const char* part) {
    return text.find(part) != std::string::npos;
}
}  // namespace

TEST_CASE("a new score says where it will go, and can be heard and written") {
    Checked d;
    auto v = d.view();
    CHECK(v.title == "Music code");
    CHECK(v.mark == "New");
    CHECK(v.place == "Bar 1.3");
    CHECK(v.target.text == "New track…");
    CHECK(v.preview.text == "Preview");
    CHECK(v.preview.enabled);
    CHECK(v.write.text == "Create item");
    CHECK(v.write.enabled);
    CHECK(v.instrument);
    CHECK(v.voice.text == "Bell   ·   12 / 100");
    CHECK(v.live.enabled);
    CHECK(contains(v.status, "Ctrl+Enter to preview"));

    d.draft.source.clear();
    d.facts.checked = false;
    v = d.view();
    CHECK_FALSE(v.preview.enabled);
    CHECK_FALSE(v.write.enabled);
}

TEST_CASE("a write in progress and a changed target both take the page's hands off the song") {
    Checked d;
    d.draft.item = d.item;
    CHECK(d.view().write.text == "New take");
    d.facts.busy = true;
    CHECK(d.view().write.text == "Working…");
    CHECK_FALSE(d.view().write.enabled);
    CHECK_FALSE(d.view().preview.enabled);

    d.facts.busy = false;
    d.facts.conflict = true;
    d.facts.alert = "An older failure.";
    const auto v = d.view();
    CHECK(v.place == "Target");
    CHECK(v.target.text == "Changed");
    CHECK_FALSE(v.write.enabled);
    // What stopped the draft comes before anything it was told earlier.
    CHECK(contains(v.status, "active take changed"));
    // Something still playing can always be stopped.
    d.facts.playing = true;
    CHECK(d.view().preview.text == "Stop");
    CHECK(d.view().preview.enabled);
}

TEST_CASE("the status line: a failure, then news, then advice") {
    Checked d;
    d.check.input.emplace().notice = "The recording has changed.";
    CHECK(d.view().status == "The recording has changed.");
    d.facts.status = "Item created.";
    CHECK(d.view().status == "Item created.");
    d.facts.alert = "The render failed.";
    CHECK(d.view().status == "The render failed.");
}

TEST_CASE("an instrument without a phrase plays keys, and an opened one goes back") {
    Checked d;
    d.check.events = 0;
    d.check.instrumentKeys.emplace()["Bell"] = {60, 64, 200};
    auto v = d.view();
    CHECK(v.onlyKeys);
    CHECK(v.preview.text == "Try key");
    CHECK_FALSE(v.write.enabled);
    REQUIRE(v.keys);
    CHECK(v.keys->count() == 2);
    CHECK(contains(v.voiceTitle, "2 keys"));

    d.draft.instrument = gui::music_draft::Instrument{Id{Kind::Fx, 3}, {}, "f00d"};
    v = d.view();
    CHECK(v.mark == "FX");
    CHECK(v.write.text == "Update voice");
    CHECK(v.write.enabled);
    CHECK(v.live.text == "Make a copy…");
    // The player keeps its voice until one of several is chosen.
    d.facts.voice.clear();
    d.check.instruments = {"Bell", "Drum"};
    v = d.view();
    CHECK_FALSE(v.write.enabled);
    CHECK(v.voice.text == "Choose instrument…");
    CHECK(v.voice.enabled);
    CHECK(contains(v.status, "Choose the instrument"));
    CHECK_FALSE(v.keys);
}

TEST_CASE("a voice over the live limit can be written but not made playable") {
    Checked d;
    d.check.instrumentNodes["Bell"] = 101;
    const auto v = d.view();
    CHECK(v.voiceTooLarge);
    CHECK_FALSE(v.live.enabled);
    CHECK(v.write.enabled);
    CHECK(contains(v.status, "fewer nodes"));
}

TEST_CASE("a drawing over a curve waits for Cover, and never runs into a neighbor") {
    Checked d;
    d.onLane("music.cover");
    auto v = d.view();
    CHECK(v.target.text == "Volume…");
    CHECK(v.covers);
    CHECK(v.preview.enabled);
    CHECK_FALSE(v.write.enabled);
    CHECK(contains(v.status, "Cover original curve"));
    d.facts.cover = true;
    v = d.view();
    CHECK(v.write.enabled);
    CHECK(contains(v.status, "dotted line"));

    d.onLane("music.overlap");
    v = d.view();
    CHECK(v.neighbor);
    CHECK_FALSE(v.preview.enabled);
    CHECK_FALSE(v.write.enabled);
    CHECK(v.status == "The span is taken.    Move it.");
}

TEST_CASE("a rack takes notes: not audio, and not once its module has gone") {
    Checked d;
    d.facts.rackNotes = RackNotes{d.notes};
    auto v = d.view();
    CHECK(contains(v.target.text, " rack…"));
    CHECK(contains(v.target.hint, "Notes for the "));
    CHECK(v.write.text == "Write notes");
    CHECK_FALSE(v.write.enabled);
    CHECK(contains(v.write.hint, "A rack plays notes"));
    d.check.kind = "midi";
    CHECK(d.view().write.enabled);

    d.song.modules = {};
    v = d.view();
    CHECK(v.target.text == "Rack removed…");
    CHECK_FALSE(v.write.enabled);
    CHECK(contains(v.write.hint, "Choose where"));
}

TEST_CASE("piano-roll edits: what stays with the next take") {
    Checked d;
    d.draft.item = d.item;
    d.draft.modified = true;
    CHECK_FALSE(d.view().edited);
    CHECK(contains(d.view().status, "leave the piano-roll edits"));
    d.draft.midiHash = "abc";
    CHECK(d.view().edits == "Original notes unavailable");
    d.draft.canKeep = true;
    CHECK(d.view().edits == "Edits stay on the earlier take");
    d.draft.keepEdits = true;
    CHECK(d.view().edits == "Keep the player's notes");
    auto& edits = d.check.edits.emplace();
    CHECK(d.view().edits == "No note edits");
    edits.removed = 1;
    edits.added = 2;
    edits.controls = 3;
    CHECK(d.view().edits == "1 removed   ·   2 added    ·    3 controls");
}

TEST_CASE("an instrument file that was only opened offers a phrase in place of an item") {
    Checked d;
    d.facts.voiceProgram = d.draft.source;
    CHECK(d.view().offerPhrase);
    d.draft.source += "\n";
    CHECK_FALSE(d.view().offerPhrase);
}

TEST_CASE("the score in one line") {
    gui::music_results::Check c;
    c.kind = "audio";
    c.events = 1;
    c.seconds = 2.5;
    CHECK(summary(c) == "Audio    1 note    2.5 s");
    c.kind = "midi";
    c.events = 3;
    CHECK(summary(c) == "MIDI    3 notes    2.5 s");
    c.events = 0;
    CHECK(summary(c) == "MIDI    ·    All notes removed");
    c.kind = "audio";
    CHECK(summary(c) == "Instrument    ·    No phrase");
    c.kind = "automation";
    CHECK(summary(c) == "Automation    0 points");
    auto& points = c.points.emplace(2);
    points[0].value = -6;
    points[1].value = 0;
    c.lane.emplace().unit = "dB";
    CHECK(summary(c) == "Automation    2 points    -6 to 0 dB");
    c.nodeSamples = 25;
    c.renderBudget = 100;
    CHECK(budgetPercent(c) == 25);
}
