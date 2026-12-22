// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Editing the knob turns on notes (ADR-0133): midi.edit's turn op and add's
// turns, what midi.notes lists, and what the plain formats leave out. The song
// has no instrument with these knobs, so every turn here is stored and silent.
#include <supple/base/files.h>
#include <supple/json/write.h>
#include <supple/midi/midi.h>
#include <supple/test/result.h>

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

#include "app_rig.h"

namespace {
using namespace app_test;
using json::Value;

const std::string kGrit = R"({"key":"grit","name":"Grit","min":0,"max":1})";
const std::string kTone = R"({"key":"tone","name":"Tone","min":-4,"max":8})";

// One entry of a note's turns.
std::string turned(const std::string& knob, double amount) {
    return R"({"knob":)" + knob + R"(,"amount":)" + json::formatDouble(amount) + "}";
}
// An op that adds one beat of middle C, with `turns` from turned().
std::string add(double start, const std::string& turns = {}) {
    return R"({"op":"add","pitch":60,"length":1,"velocity":90,"start":)" +
           json::formatDouble(start) + (turns.empty() ? "" : R"(,"turns":[)" + turns + "]") + "}";
}
// A turn op: `how` holds the amount, delta or clear.
std::string turn(std::string_view notes, const std::string& knob, std::string_view how) {
    return R"({"op":"turn","notes":)" + std::string(notes) +
           (knob.empty() ? "" : R"(,"knob":)" + knob) + "," + std::string(how) + "}";
}

// it_1 holds two one-beat notes, at beats 0 and 2.
struct TurnRig : AppRig {
    TurnRig() { setupFixture(*app, d, "song_with_item"); }

    static std::string edits(const std::string& ops) {
        return R"({"item":"it_1","ops":[)" + ops + "]}";
    }
    Value edit(const std::string& ops) { return run("midi.edit", edits(ops)); }

    // The stored notes of an item's active take.
    std::vector<midi::Note> stored(std::string_view item = "it_1") {
        const auto& s = app->head();
        const auto id = model::Id::parse(item);
        REQUIRE(id);
        const auto* it = s.items.find(*id);
        REQUIRE(it);
        REQUIRE(it->activeTake);
        return s.midi.find(*s.takes.find(*it->activeTake)->source)->sequence.notes;
    }
    // Each note's turns as midi.notes lists them: "grit 0.25, tone -3.0".
    std::vector<std::string> turns(const std::string& item = "it_1") {
        const auto read = run("midi.notes", R"({"item":")" + item + R"("})");
        std::vector<std::string> out;
        for (const auto& note : read.find("notes")->asArray()) {
            std::string text;
            if (const auto* list = note.find("turns")) {
                CHECK(list->size() > 0);  // a plain note has no turns field at all
                for (const auto& one : list->asArray())
                    text += (text.empty() ? "" : ", ") + one.find("knob")->find("key")->asString() +
                            " " + json::formatDouble(one.find("amount")->asDouble());
            }
            out.push_back(std::move(text));
        }
        return out;
    }
};
using Turns = std::vector<std::string>;

std::vector<std::int64_t> indices(const Value& result) {
    std::vector<std::int64_t> out;
    for (const auto& index : result.find("notes")->asArray()) out.push_back(index.asInt());
    return out;
}
using Indices = std::vector<std::int64_t>;

TEST_CASE_FIXTURE(TurnRig, "midi turns: ordinary notes stay plain and knobs come only on request") {
    const auto result = edit(add(1));
    CHECK(indices(result) == Indices{1});
    CHECK_FALSE(result.find("merged"));
    CHECK(turns() == Turns{"", "", ""});

    const auto plain = run("midi.notes", R"({"item":"it_1"})");
    CHECK_FALSE(plain.find("knobs"));
    CHECK_FALSE(plain.find("turn_fx"));
    const auto asked = run("midi.notes", R"({"item":"it_1","knobs":true})");
    REQUIRE(asked.find("knobs"));
    CHECK(asked.find("knobs")->size() == 0);
    CHECK_FALSE(asked.find("turn_fx"));

    // A turn stays listed, with its whole knob, where no instrument has that knob.
    edit(turn("[1]", kTone, R"("amount":-3)"));
    const auto dormant = run("midi.notes", R"({"item":"it_1","knobs":true})");
    CHECK(dormant.find("knobs")->size() == 0);
    CHECK_FALSE(dormant.find("notes")->at(0).find("turns"));
    const auto* listed = dormant.find("notes")->at(1).find("turns");
    REQUIRE(listed);
    REQUIRE(listed->size() == 1);
    CHECK(*listed->at(0).find("knob") == j(kTone));
    CHECK(listed->at(0).find("amount")->asDouble() == -3);
}

TEST_CASE_FIXTURE(TurnRig, "midi turns: amount sets, delta adds within the range, zero clears") {
    edit(add(1));
    const auto before = app->head().version;
    // A note named twice is turned once.
    CHECK(indices(edit(turn("[0,1,1]", kGrit, R"("delta":0.25)"))) == Indices{0, 1});
    CHECK(app->head().version == before + 1);
    CHECK(turns() == Turns{"grit 0.25", "grit 0.25", ""});

    // Ops run in order: the amount replaces, then the delta adds to each note's own.
    edit(turn("[0]", kGrit, R"("amount":0.5)") + "," + turn("[0,1,2]", kGrit, R"("delta":0.25)"));
    CHECK(turns() == Turns{"grit 0.75", "grit 0.5", "grit 0.25"});

    // The limits are the knob's full range either way: 1 for Grit, 12 for Tone.
    edit(turn("[0,1]", kGrit, R"("delta":5)") + "," + turn("[2]", kGrit, R"("delta":-9)") + "," +
         turn("[0,1,2]", kTone, R"("delta":-100)"));
    CHECK(turns() ==
          Turns{"grit 1.0, tone -12.0", "grit 1.0, tone -12.0", "grit -1.0, tone -12.0"});
    edit(turn("[0,1,2]", kTone, R"("amount":12)"));
    CHECK(turns() == Turns{"grit 1.0, tone 12.0", "grit 1.0, tone 12.0", "grit -1.0, tone 12.0"});

    // One knob goes by clear, by a zero amount or by a delta that reaches zero.
    edit(turn("[0]", kGrit, R"("clear":true)") + "," + turn("[1]", kGrit, R"("amount":0)") + "," +
         turn("[2]", kGrit, R"("delta":1)"));
    CHECK(turns() == Turns{"tone 12.0", "tone 12.0", "tone 12.0"});
    edit(turn("[1]", kGrit, R"("amount":0.5)"));
    edit(turn("[0,1,2]", {}, R"("clear":true)"));
    CHECK(turns() == Turns{"", "", ""});
}

TEST_CASE_FIXTURE(TurnRig, "midi turns: decimal nudges back to centre leave a plain note") {
    for (const auto* delta : {R"("delta":0.1)", R"("delta":0.2)", R"("delta":-0.3)"})
        edit(turn("[0]", kGrit, delta));
    CHECK(stored().front().turns.empty());
    edit(turn("[0]", kGrit, R"("delta":1e-17)"));
    CHECK_FALSE(stored().front().turns.empty());
}

TEST_CASE_FIXTURE(TurnRig, "midi turns: add takes turns in any order and those midi.notes gives") {
    edit(add(1, turned(kTone, -3) + "," + turned(kGrit, .25)) + "," + add(3, turned(kGrit, 0)));
    CHECK(turns() == Turns{"", "grit 0.25, tone -3.0", "", ""});

    const auto read = run("midi.notes", R"({"item":"it_1"})");
    auto op = j(add(4));
    op["turns"] = *read.find("notes")->at(1).find("turns");
    edit(json::writeCompact(op));
    const auto notes = stored();
    REQUIRE(notes.size() == 5);
    CHECK(notes[4].turns == notes[1].turns);
}

TEST_CASE_FIXTURE(TurnRig, "midi turns: a refused edit says why and changes nothing") {
    edit(turn("[0]", kGrit, R"("amount":0.25)"));
    const auto before = stored();
    const auto version = app->head().version;
    const std::string renamed = R"({"key":"grit","name":"Other","min":0,"max":1})";
    const std::string wider = R"({"key":"grit","name":"Grit","min":0,"max":2})";
    const std::string op = "/args/ops/0";
    struct Case {
        std::string ops, code, path;
    };
    const Case cases[] = {
        // The note already turns another knob with this key.
        {turn("[0]", renamed, R"("amount":0.5)"), "midi.turn", op},
        {turn("[1,0]", wider, R"("delta":0.5)"), "midi.turn", op},
        {turn("[0]", wider, R"("amount":0)"), "midi.turn", op},
        {turn("[0]", wider, R"("clear":true)"), "midi.turn", op},
        // Past the knob's range.
        {turn("[0]", kGrit, R"("amount":1.5)"), "midi.turn", op},
        {turn("[0]", kTone, R"("amount":-12.5)"), "midi.turn", op},
        {add(1, turned(kGrit, -1.5)), "midi.turn", op + "/turns"},
        // One key twice in add.
        {add(1, turned(kGrit, .5) + "," + turned(kGrit, .25)), "midi.turn", op + "/turns"},
        {add(1, turned(kGrit, .5) + "," + turned(renamed, .5)), "midi.turn", op + "/turns"},
        // Exactly one of amount, delta and clear, and a knob for the first two.
        {R"({"op":"turn","notes":[0],"knob":)" + kGrit + "}", "midi.turn", op},
        {turn("[0]", kGrit, R"("amount":0.5,"delta":0.25)"), "midi.turn", op},
        {turn("[0]", kGrit, R"("amount":0.5,"clear":true)"), "midi.turn", op},
        {turn("[0]", kGrit, R"("clear":false)"), "midi.turn", op},
        {turn("[0]", {}, R"("delta":0.5)"), "midi.turn", op},
        // Arguments of one op on another.
        {turn("[0]", kGrit, R"("amount":0.5,"turns":[])"), "midi.turn", op + "/turns"},
        {R"({"op":"move","notes":[0],"beats":1,"turns":[]})", "midi.turn", op + "/turns"},
        {R"({"op":"move","notes":[0],"beats":1,"knob":)" + kGrit + "}", "midi.turn", op},
        {R"({"op":"velocity","notes":[0],"velocity":9,"amount":0.5})", "midi.turn", op},
        {R"({"op":"add","pitch":60,"start":1,"length":1,"delta":0.5})", "midi.turn", op},
        {R"({"op":"remove","notes":[0],"clear":true})", "midi.turn", op},
        // The notes.
        {R"({"op":"turn","clear":true})", "midi.no_notes", op + "/notes"},
        {turn("[2]", {}, R"("clear":true)"), "midi.note_index", op + "/notes"},
        // An edit that fails later keeps none of its earlier ops.
        {turn("[1]", kGrit, R"("amount":0.5)") + "," + turn("[1]", kGrit, R"("amount":2)"),
         "midi.turn", "/args/ops/1"},
    };
    for (const auto& c : cases) {
        CAPTURE(c.ops);
        const auto error = refusal("midi.edit", edits(c.ops));
        CHECK(error.code == c.code);
        CHECK(error.path == c.path);
        CHECK_FALSE(error.hint.empty());
        CHECK(app->head().version == version);
        CHECK(stored() == before);
    }

    // A knob no instrument could have is refused with the arguments.
    struct BadKnob {
        std::string knob, code;
    };
    const BadKnob knobs[] = {
        {R"({"key":"Grit","name":"Grit","min":0,"max":1})", "schema.key"},
        {R"({"key":"grit","name":"Grit","min":1,"max":1})", "schema.out_of_range"}};
    for (const auto& bad : knobs) {
        CAPTURE(bad.knob);
        const auto error = refusal("midi.edit", edits(turn("[1]", bad.knob, R"("amount":0.5)")));
        CHECK(error.code == "command.invalid_args");
        CHECK(std::any_of(error.details.begin(), error.details.end(),
                          [&](const Error& detail) { return detail.code == bad.code; }));
        CHECK(stored() == before);
    }

    // Clearing a knob the note does not turn leaves its own alone.
    edit(turn("[0]", kTone, R"("clear":true)"));
    CHECK(stored() == before);
}

TEST_CASE_FIXTURE(TurnRig, "midi turns: a note turns at most eight knobs") {
    const auto knob = [](int i) {
        const auto n = std::to_string(i);
        return R"({"key":"k)" + n + R"(","name":"Knob )" + n + R"(","min":0,"max":1})";
    };
    std::string eight;
    for (int i = 1; i <= 8; ++i) eight += (i == 1 ? "" : ",") + turned(knob(i), .5);

    const auto nine = refusal("midi.edit", edits(add(1, eight + "," + turned(knob(9), .5))));
    CHECK(nine.code == "command.invalid_args");
    CHECK(std::any_of(nine.details.begin(), nine.details.end(),
                      [](const Error& detail) { return detail.code == "schema.items"; }));
    edit(add(1, eight));
    const auto full = stored();
    REQUIRE(full[1].turns.size() == midi::kMaxTurns);
    for (const char* how : {R"("amount":0.5)", R"("delta":0.5)"}) {
        const auto error = refusal("midi.edit", edits(turn("[1]", knob(9), how)));
        CHECK(error.code == "midi.turn");
        CHECK(error.path == "/args/ops/0");
        CHECK(stored() == full);
    }

    // The eight can still change, and one cleared makes room.
    edit(turn("[1]", knob(8), R"("amount":0.25)") + "," + turn("[1]", knob(1), R"("clear":true)") +
         "," + turn("[1]", knob(9), R"("amount":0.75)"));
    const auto changed = stored()[1].turns;
    REQUIRE(changed.size() == midi::kMaxTurns);
    CHECK(changed.front().knob->key == "k2");
    CHECK(changed[6].amount == .25);
    CHECK(changed.back().knob->key == "k9");
}

TEST_CASE_FIXTURE(TurnRig, "midi turns: unisons stay apart by their turns and merge once alike") {
    // Three strikes of one key at once, sorted plain first and then by amount.
    const auto added =
        edit(add(1) + "," + add(1, turned(kGrit, .25)) + "," + add(1, turned(kGrit, -.25)));
    CHECK_FALSE(added.find("merged"));
    CHECK(indices(added) == Indices{1, 2, 3});
    CHECK(turns() == Turns{"", "", "grit -0.25", "grit 0.25", ""});

    const auto again = edit(add(1, turned(kGrit, .25)));
    REQUIRE(again.find("merged"));
    CHECK(again.find("merged")->asInt() == 1);
    CHECK(indices(again) == Indices{3});
    CHECK(stored().size() == 5);

    const auto alike = edit(turn("[2]", kGrit, R"("delta":0.5)"));
    REQUIRE(alike.find("merged"));
    CHECK(alike.find("merged")->asInt() == 1);
    CHECK(turns() == Turns{"", "", "grit 0.25", ""});

    // Every unison made plain is one note, and undo brings them back.
    run("history.undo");
    const auto cleared = edit(turn("[2,3]", {}, R"("clear":true)"));
    REQUIRE(cleared.find("merged"));
    CHECK(cleared.find("merged")->asInt() == 2);
    CHECK(indices(cleared) == Indices{1});
    CHECK(turns() == Turns{"", "", ""});
    run("history.undo");
    CHECK(turns() == Turns{"", "", "grit -0.25", "grit 0.25", ""});
}

TEST_CASE_FIXTURE(TurnRig, "midi turns: other edits and copies of a note keep its turns") {
    edit(turn("[0]", kGrit, R"("amount":0.5)") + "," + turn("[0]", kTone, R"("amount":-3)"));
    const auto made = stored()[0].turns;
    edit(R"({"op":"move","notes":[0],"beats":0.25,"semitones":2},
            {"op":"resize","notes":[0],"start_delta":0.125},
            {"op":"resize","notes":[0],"length":0.5},
            {"op":"velocity","notes":[0],"velocity":70},
            {"op":"quantize","notes":[0],"grid":1})");
    const auto kept = stored();
    REQUIRE(kept.size() == 2);
    CHECK(kept[0].pitch == 38);
    CHECK(kept[0].start == 0);
    CHECK(kept[0].length == 480);
    CHECK(kept[0].velocity == 70);
    CHECK(kept[0].turns == made);
    CHECK(kept[1].turns.empty());

    const auto version = app->versions().headVersion("main");
    const auto duplicate = run("item.duplicate", R"({"item":"it_1"})").find("id")->asString();
    CHECK(stored(duplicate) == kept);
    // The copies are independent, and a paste brings back the turns of the copied version.
    edit(turn("[0]", {}, R"("clear":true)"));
    CHECK(stored(duplicate) == kept);
    const auto track = run("track.add").find("track")->asString();
    const auto pasted = run("item.paste", R"({"version":)" + std::to_string(version) +
                                              R"(,"items":[{"item":"it_1","track":")" + track +
                                              R"(","position":8}]})");
    CHECK(stored(pasted.find("items")->at(0).asString()) == kept);
    CHECK(turns() == Turns{"", ""});
}

TEST_CASE_FIXTURE(TurnRig, "midi turns: undo, redo and a reopened project keep them exactly") {
    const auto plain = stored();
    edit(turn("[0,1]", kGrit, R"("amount":0.1)"));
    const auto set = stored();
    edit(turn("[0]", kGrit, R"("delta":0.2)") + "," + add(1, turned(kTone, -3)));
    const auto moved = stored();
    CHECK(moved != set);
    run("history.undo");
    CHECK(stored() == set);
    run("history.undo");
    CHECK(stored() == plain);
    run("history.redo");
    CHECK(stored() == set);
    run("history.redo");
    CHECK(stored() == moved);

    run("project.save", R"({"path":"turns.json","history":true})");
    edit(turn("[0,1,2]", {}, R"("clear":true)"));
    run("project.open", R"({"path":"turns.json"})");
    CHECK(stored() == moved);
    run("history.undo");
    CHECK(stored() == set);
}

TEST_CASE_FIXTURE(TurnRig, "midi turns: a saved branch replays its turn edits onto a moved main") {
    edit(turn("[0]", kGrit, R"("amount":0.25)"));
    const auto base = stored();
    run("branch.create", R"({"name":"agent/test/turns"})");
    edit(turn("[0]", kGrit, R"("delta":0.5)") + "," + add(1, turned(kTone, -3)));
    edit(turn("[1]", kTone, R"("amount":2)") + "," + turn("[2]", kGrit, R"("amount":-0.5)"));
    const auto edited = stored();
    CHECK(turns() == Turns{"grit 0.75", "tone 2.0", "grit -0.5"});
    run("branch.switch", R"({"name":"main"})");
    CHECK(stored() == base);
    run("track.set", R"({"track":"tr_1","mute":true})");  // the merge must replay

    run("project.save", R"({"path":"branch.json"})");
    run("project.open", R"({"path":"branch.json"})");
    CHECK(stored() == base);
    const auto merged = run("branch.merge", R"({"from":"agent/test/turns"})");
    CHECK_FALSE(merged.find("fast_forward")->asBool());
    CHECK(stored() == edited);
}

TEST_CASE_FIXTURE(TurnRig, "midi turns: notation leaves turns out and asks before dropping them") {
    const auto plain = run("midi.get", R"({"item":"it_1"})");
    CHECK_FALSE(plain.find("ignored_turns"));
    // Two knobs on one note count once.
    edit(turn("[0,1]", kGrit, R"("amount":0.5)") + "," + turn("[0]", kTone, R"("amount":-3)"));
    const auto read = run("midi.get", R"({"item":"it_1"})");
    CHECK(read.find("text")->asString() == plain.find("text")->asString());
    REQUIRE(read.find("ignored_turns"));
    CHECK(read.find("ignored_turns")->asInt() == 2);

    const auto before = stored();
    const auto version = app->head().version;
    for (const char* flag : {"", R"(,"discard_turns":false)"}) {
        CAPTURE(flag);
        const auto error = refusal("midi.write", R"({"item":"it_1","notation":"voice v; 1: C4:w")" +
                                                     std::string(flag) + "}");
        CHECK(error.code == "midi.turn");
        CHECK(error.path == "/args/notation");
        CHECK(error.hint.find("discard_turns") != std::string::npos);
        CHECK(app->head().version == version);
        CHECK(stored() == before);
    }
    run("midi.write", R"({"item":"it_1","notation":"voice v; 1: C4:w","discard_turns":true})");
    CHECK(turns() == Turns{""});
    run("history.undo");
    CHECK(stored() == before);

    // Plain notes need no flag.
    edit(turn("[0,1]", {}, R"("clear":true)"));
    CHECK_FALSE(run("midi.get", R"({"item":"it_1"})").find("ignored_turns"));
    run("midi.write", R"({"item":"it_1","notation":"voice v; 1: C4:w"})");
    CHECK(stored().size() == 1);
}

TEST_CASE_FIXTURE(TurnRig, "midi turns: a MIDI file holds plain notes and the export says so") {
    const auto exported = [&](const std::string& name) {
        return run("item.export", R"({"item":"it_1","path":")" + name + R"("})");
    };
    CHECK_FALSE(exported("plain.mid").find("ignored_turns"));

    // Two strikes that only their turns tell apart are one note in the file.
    edit(add(1, turned(kGrit, .5)) + "," + add(1, turned(kGrit, -.5)));
    const auto before = stored();
    REQUIRE(before.size() == 4);
    const auto result = exported("turned.mid");
    CHECK(result.find("notes")->asInt() == 3);
    REQUIRE(result.find("ignored_turns"));
    CHECK(result.find("ignored_turns")->asInt() == 2);

    const auto bytes = requireValue(readFile(fs::path(result.find("path")->asString())));
    const auto file = requireValue(midi::readSmf(bytes));
    CHECK(file.turnedNotes() == 0);
    REQUIRE(file.notes.size() == 3);
    CHECK(file.notes[1].pitch == 60);
    CHECK(file.notes[1].velocity == 90);
    CHECK(file.notes[1].start == file.ppq);
    CHECK(stored() == before);
}

}  // namespace
