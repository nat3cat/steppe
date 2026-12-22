// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What each action of the music editor sends (gui.md §4.7a), without a window.
#include <doctest/doctest.h>
#include <memory>
#include <string>

#include "music_requests.h"

using namespace supple;
using namespace supple::gui::music_requests;
using gui::music_draft::Draft;
using gui::music_draft::RackNotes;
using model::Id;
using model::Kind;

namespace {
template <class T>
std::shared_ptr<const T> make(T value) {
    return std::make_shared<const T>(std::move(value));
}

// Channel tr_1 with item it_1 from beat 8 to 12, and rack rk_1 on it with a
// Notes module mo_1.
struct Desk {
    model::Session song = model::Session::create();
    Id track{Kind::Track, 1}, item{Kind::Item, 1}, take{Kind::Take, 1};
    Id rack{Kind::Rack, 1}, notes{Kind::Module, 1};
    Draft draft;

    Desk() {
        song.tracks = song.tracks.with(track, 1, make(model::Track{}));
        model::Item it;
        it.track = track;
        it.position = 8;
        it.length = 4;
        it.takes = {take};
        it.activeTake = take;
        song.items = song.items.with(item, 1, make(it));
        model::Rack r;
        r.track = track;
        song.racks = song.racks.with(rack, 1, make(r));
        model::RackModule m;
        m.rack = rack;
        m.type = model::kNotesModule;
        song.modules = song.modules.with(notes, 1, make(m));
        draft.source = "note(0, 'C4', 1)";
        draft.position = 2;
        draft.length = "4";
        draft.seed = "7";
    }
    Page page() const { return {draft, song}; }
};
bool has(const Command& c, const char* key) { return c.args.find(key) != nullptr; }
std::string str(const Command& c, const char* key) {
    const auto* v = c.args.find(key);
    return v && v->isString() ? v->asString() : std::string("(absent)");
}
}  // namespace

TEST_CASE("a new draft is checked at its place, and written where it points") {
    Desk d;
    auto check = command(d.page(), {});
    CHECK(check.name == "music.check");
    CHECK(check.status.empty());
    CHECK(check.args.find("position")->asDouble() == 2);
    CHECK(check.args.find("length")->asDouble() == 4);
    CHECK(check.args.find("seed")->asInt() == 7);
    CHECK(check.args.find("outline")->asBool());
    CHECK(check.args.find("job")->asBool());
    // A check does not say where the notes will go.
    CHECK_FALSE(has(check, "track"));
    CHECK_FALSE(has(check, "new_track"));

    d.draft.name = "Rain";
    auto write = command(d.page(), {Action::Write});
    CHECK(write.name == "music.write");
    CHECK(write.args.find("new_track")->asBool());
    CHECK(str(write, "name") == "Rain");
    d.draft.track = d.track;
    write = command(d.page(), {Action::Write});
    CHECK(str(write, "track") == "tr_1");
    CHECK_FALSE(has(write, "new_track"));
}

TEST_CASE("a take is written back to its item, with the player's notes when they stay") {
    Desk d;
    d.draft.item = d.item;
    d.draft.take = d.take;
    d.draft.track = d.track;
    d.draft.name = "Rain";
    d.draft.midiHash = "abc";
    auto write = command(d.page(), {Action::Write});
    CHECK(str(write, "item") == "it_1");
    for (const char* key : {"position", "length", "track", "new_track", "name", "edits"})
        CHECK_FALSE_MESSAGE(has(write, key), key);
    CHECK(str(write, "expect_midi_hash") == "abc");

    d.draft.keepEdits = true;
    d.draft.codeLanes = {"pressure"};
    write = command(d.page(), {Action::Write});
    CHECK(str(write, "edits") == "keep");
    REQUIRE(write.args.find("code_lanes")->size() == 1);
    CHECK(write.args.find("code_lanes")->at(0).asString() == "pressure");
    // An instrument has no notes to keep.
    CHECK_FALSE(has(command(d.page(), {Action::Keyboard}), "expect_midi_hash"));
}

TEST_CASE("a rack's Notes module: written by name, previewed on the channel it plays") {
    Desk d;
    auto page = d.page();
    page.rackNotes = RackNotes{d.notes};
    page.mix = true;
    auto write = command(page, {Action::Write});
    CHECK(str(write, "rack") == "mo_1");
    CHECK_FALSE(has(write, "track"));
    CHECK_FALSE(has(write, "new_track"));
    CHECK(write.status.find("rack") != std::string::npos);
    CHECK(str(command(page, {Action::Preview}), "track") == "tr_1");

    page.rackNotes->newTrack = true;
    CHECK(command(page, {Action::Write}).args.find("new_track")->asBool());
    auto preview = command(page, {Action::Preview});
    CHECK_FALSE(has(preview, "track"));
    CHECK(preview.args.find("new_track")->asBool());

    // A module that has gone is no destination.
    d.song.modules = {};
    CHECK_FALSE(has(command(page, {Action::Write}), "rack"));
}

TEST_CASE("the loop and the mix belong to the whole score, never to one strike") {
    Desk d;
    auto page = d.page();
    page.loop = page.mix = true;
    page.voice = "Bell";
    page.word = "soft";
    page.pressure = .5;
    auto score = command(page, {Action::Preview});
    CHECK(score.args.find("mix")->asBool());
    CHECK(score.args.find("loop")->asBool());
    CHECK_FALSE(has(score, "instrument"));

    auto key = command(page, {Action::Preview, 0, 60, .4});
    CHECK_FALSE(has(key, "mix"));
    CHECK_FALSE(has(key, "new_track"));
    CHECK_FALSE(key.args.find("loop")->asBool());
    CHECK(str(key, "instrument") == "Bell");
    CHECK(key.args.find("key")->asInt() == 60);
    CHECK(str(key, "word") == "soft");
    CHECK(key.args.find("pressure")->asDouble() == .5);

    // A written note takes only a word tried on it, not the test key's.
    Request note{Action::Preview, 3};
    CHECK_FALSE(has(command(page, note), "word"));
    note.noteWord = "";
    CHECK(str(command(page, note), "word").empty());
    note.stage = "3.2";
    note.operation = "saw";
    const auto trial = command(page, note);
    CHECK(str(trial, "word").empty());
    CHECK(trial.args.find("swap")->find("op")->asString() == "saw");
    CHECK(trace(page, note).args.find("event")->asInt() == 3);
    CHECK_FALSE(has(trace(page, note), "swap"));
}

TEST_CASE("a drawing says what it replaces, and covers a curve only when asked") {
    Desk d;
    d.draft.env = Id{Kind::Envelope, 1};
    auto page = d.page();
    page.cover = true;
    auto write = command(page, {Action::Write});
    CHECK(write.name == "music.automate");
    CHECK(str(write, "env") == "en_1");
    CHECK(write.args.find("cover")->asBool());
    CHECK_FALSE(has(write, "new_track"));

    model::AutomationItem drawn;
    drawn.position = 8;
    drawn.length = 4;
    const Id drawing{Kind::AutoItem, 1};
    d.song.autoItems = d.song.autoItems.with(drawing, 1, make(drawn));
    d.draft.drawing = drawing;
    d.draft.recipeHash = "beef";
    write = command(page, {Action::Write});
    CHECK(str(write, "automation_item") == drawing.str());
    CHECK(str(write, "expect_hash") == "beef");
    CHECK_FALSE(has(write, "cover"));

    // The playhead is only told where it falls inside the drawing.
    d.draft.position = 8;
    page.playhead = 9.5;
    CHECK(command(page, {}).args.find("at")->asDouble() == 1.5);
    page.playhead = 12;
    CHECK_FALSE(has(command(page, {}), "at"));
}

TEST_CASE("an instrument goes back to its player, a rack, a file or a new track") {
    Desk d;
    auto page = d.page();
    page.voice = "Bell";
    CHECK(str(command(page, {Action::Library}), "target") == "library");
    CHECK(str(command(page, {Action::Keyboard}), "target") == "track");
    CHECK_FALSE(command(page, {Action::Keyboard}).args.find("copy_notes")->asBool());
    CHECK(command(page, {Action::Phrase}).args.find("copy_notes")->asBool());
    Request rack{Action::Rack};
    rack.rack = d.rack;
    CHECK(str(command(page, rack), "rack") == "rk_1");
    Request file{Action::SaveFile};
    file.path = "/tmp/bell.instrument";
    CHECK(str(command(page, file), "path") == "/tmp/bell.instrument");
    CHECK(command(page, file).status == "Saving Bell…");

    d.draft.instrument = gui::music_draft::Instrument{Id{Kind::Fx, 3}, {}, "f00d"};
    const auto revise = command(page, {Action::Revise});
    CHECK(str(revise, "target") == "fx");
    CHECK(str(revise, "fx") == "fx_3");
    CHECK(str(revise, "fx_hash") == "f00d");
}

TEST_CASE("opening an instrument sends nothing of the draft beside it") {
    Desk d;
    d.draft.voiceHash = "cafe";
    Request open{Action::OpenFile};
    open.path = "/tmp/bell.instrument";
    auto file = command(d.page(), open);
    CHECK(file.name == "music.check");
    CHECK_FALSE(has(file, "source"));
    CHECK_FALSE(has(file, "voice_hash"));
    // Finding the draft's own file again must give the same recording.
    open.locate = true;
    CHECK(str(command(d.page(), open), "voice_hash") == "cafe");
    for (const auto action : {Action::Check, Action::Preview, Action::OpenFile, Action::OpenFx})
        CHECK_FALSE(publishes(action));
    for (const auto action : {Action::Write, Action::Library, Action::Rack, Action::Revise})
        CHECK(publishes(action));
}

TEST_CASE("a check guards the part it read, and a field that cannot be sent is named") {
    Desk d;
    gui::music_results::Check check;
    check.part.emplace().hash = "1234";
    auto page = d.page();
    CHECK_FALSE(has(command(page, {Action::Write}), "expect_part_hash"));
    page.check = &check;
    CHECK(str(command(page, {Action::Write}), "expect_part_hash") == "1234");

    CHECK_FALSE(fieldError(d.draft));
    for (const char* seed : {"", "-1", "2.5", "99999999999"}) {
        d.draft.seed = seed;
        REQUIRE(fieldError(d.draft));
        CHECK(std::string(fieldError(d.draft)->summary) == "Invalid seed");
    }
    d.draft.seed = "1";
    for (const char* length : {"", "0", "-4", "4096.5", "four"}) {
        d.draft.length = length;
        REQUIRE(fieldError(d.draft));
        CHECK(std::string(fieldError(d.draft)->summary) == "Invalid length");
    }
}
