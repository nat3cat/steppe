// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Hand edits of a generated MIDI take, carried to its next take: through commands, undo, saved
// history, copies, merges and an overdub. test_music_history.cpp covers takes that leave them.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <optional>
#include <source_location>
#include <string>
#include <utility>
#include <vector>

#include "engine_fixture.h"
#include "supple/base/sha256.h"
#include "supple/engine/app.h"
#include "supple/engine/realtime.h"
#include "supple/json/json.h"
#include "supple/model/schemas.h"

using namespace supple;
using namespace supple::engine;
namespace fs = std::filesystem;

namespace {

using Notes = std::vector<midi::Note>;

// Three notes at 960 PPQ: {start, length, channel, pitch, velocity, off velocity}.
constexpr const char* kPhrase = R"lua(local key = control("Key", 60, 48, 72)
local touch = math.floor(control("Touch", 90, 1, 127))
local late = control("Late", 0, 0, 1)
note(0, math.floor(key), 1, touch)
note(1, 64, .5, touch)
note(2 + late, 67, 1, touch))lua";
const Notes kOriginal{{0, 960, 0, 60, 90, 0}, {960, 480, 0, 64, 90, 0}, {1920, 960, 0, 67, 90, 0}};

// The E moves later, the G gets softer, a C and a modulation point are new. The first C is as
// the code wrote it.
constexpr const char* kHand = R"([{"op":"move","notes":[1],"beats":0.25},
    {"op":"velocity","notes":[2],"velocity":40},
    {"op":"add","pitch":72,"start":3,"length":0.5,"velocity":100},
    {"op":"cc.set","number":1,"points":[{"beat":1,"value":64}]}])";
const midi::Note kMoved{1200, 480, 0, 64, 90, 0}, kSoft{1920, 960, 0, 67, 40, 0},
    kAdded{2880, 480, 0, 72, 100, 0};
constexpr const char* kSoften = R"([{"op":"velocity","notes":[2],"velocity":40}])";
constexpr const char* kRemoveFirst = R"([{"op":"remove","notes":[0]}])";

json::Value j(const char* text) { return json::parse(text).value(); }

struct EditsRig {
    std::unique_ptr<EngineApp> setup() {
        AppOptions o;
        o.workdir = root.path / "work";
        o.scratchDir = root.path / "scratch";
        o.chainDir = root.path / "chains";
        o.presetDir = root.path / "presets";
        o.templateDir = root.path / "templates";
        o.projectTemplateDir = root.path / "project-templates";
        o.pluginPath = {root.path / "no-plugins"};
        return engine_fixture::createApp(std::move(o), model::Project::linear());
    }

    engine_fixture::ProcessTempDir root{"supple-music-edits-"};
    std::unique_ptr<EngineApp> app = setup();
    engine_fixture::EngineRegistry registry;
    cmd::Dispatcher bus{registry, *app};

    static cmd::Origin origin() { return {cmd::Origin::Type::Test, "music-edits", ""}; }
    json::Value run(const std::string& command, json::Value args = json::Value::object(),
                    std::source_location at = std::source_location::current()) {
        INFO(command);
        return requireValue(bus.execute({command, std::move(args), origin()}), at);
    }
    // A refusal leaves the session exactly as it was.
    Error refused(const std::string& command, json::Value args,
                  std::source_location at = std::source_location::current()) {
        INFO(command);
        const auto before = app->head().version;
        auto error = requireError(bus.execute({command, std::move(args), origin()}), at);
        CHECK(app->head().version == before);
        return error;
    }

    // --- commands ---------------------------------------------------------------------------
    std::string phrase(const char* name = "Keys") {  // a new track's item, with its first take
        const auto track = run("track.add", json::Value::object({{"name", name}}))["track"];
        return run("music.write", json::Value::object({{"track", track},
                                                       {"source", kPhrase},
                                                       {"length", 4},
                                                       {"seed", 2},
                                                       {"name", name},
                                                       {"position", 0}}))["item"]
            .asString();
    }
    void edit(const std::string& item, const char* ops) {
        run("midi.edit", json::Value::object({{"item", item}, {"ops", j(ops)}}));
    }
    static json::Value ref(const std::string& item) {
        return json::Value::object({{"item", item}});
    }
    static json::Value change(const std::string& item, const char* controls,
                              const char* edits = "keep") {
        auto args = json::Value::object({{"item", item}, {"controls", j(controls)}});
        if (edits) args["edits"] = edits;
        return args;
    }
    json::Value keep(const std::string& item, const char* controls,
                     std::source_location at = std::source_location::current()) {
        auto made = run("music.write", change(item, controls), at);
        CHECK(made["item"].asString() == item);
        CHECK(made["take"].asString() == active(item));
        return made;
    }
    void save(bool history = false) {
        run("project.save", json::Value::object({{"path", song()}, {"history", history}}));
    }
    void open() {
        const auto opened = run("project.open", json::Value::object({{"path", song()}}));
        CHECK_FALSE(opened.find("warnings"));
    }
    std::string song() const { return (root.path / "song" / "song.json").string(); }
    void createBranch() { run("branch.create", json::Value::object({{"name", "variation"}})); }
    void switchBranch(const char* name) {
        run("branch.switch", json::Value::object({{"name", name}}));
    }

    // --- what the project holds --------------------------------------------------------------
    static model::Id id(const std::string& text) {
        const auto parsed = model::Id::parse(text);
        REQUIRE_MESSAGE(parsed.has_value(), text);
        return *parsed;
    }
    std::string active(const std::string& item) const {
        const auto* found = app->head().items.find(id(item));
        REQUIRE_MESSAGE(found, item);
        REQUIRE(found->activeTake.has_value());
        return found->activeTake->str();
    }
    model::Take take(const std::string& text) const {
        const auto* found = app->head().takes.find(id(text));
        REQUIRE_MESSAGE(found, text);
        return *found;
    }
    model::MidiSource midi(const std::string& text) const {
        const auto source = take(text).source;
        REQUIRE(source.has_value());
        const auto* found = app->head().midi.find(*source);
        REQUIRE_MESSAGE(found, text);
        return *found;
    }
    Notes notes(const std::string& text) const { return midi(text).sequence.notes; }
    // A take and all its MIDI source holds, the code's own notes included.
    std::string material(const std::string& text) const {
        return json::writeCompact(model::toJson(take(text))) +
               json::writeCompact(model::toJson(midi(text)));
    }
    // What plays, hashed as the session model says: not pooled, without the base.
    std::string played(const std::string& text) const {
        auto source = midi(text);
        source.pooled = false;
        source.musicBase.reset();
        return "sha256:" + sha256Hex(json::writeCompact(model::toJson(source)));
    }
    json::Value get(const std::string& item) { return run("music.get", ref(item)); }
    // The active take against the code's own notes, as music.get and the model tell it.
    void checkTake(const std::string& item, bool modified,
                   std::source_location at = std::source_location::current()) {
        INFO("line ", at.line());
        const auto got = get(item);
        const auto tk = active(item);
        const auto source = midi(tk);
        const auto hash = take(tk).music->outputHash;
        REQUIRE(got.find("can_keep_edits"));
        REQUIRE(got.find("midi_hash"));
        CHECK(got.find("modified")->asBool() == modified);
        CHECK(got.find("can_keep_edits")->asBool());
        CHECK(got.find("midi_hash")->asString() == played(tk));
        CHECK((played(tk) != hash) == modified);
        REQUIRE(source.musicBase.has_value() == modified);
        if (!modified) return;
        model::MidiSource base;
        base.sequence = *source.musicBase;
        CHECK("sha256:" + sha256Hex(json::writeCompact(model::toJson(base))) == hash);
    }
};

void checkEdits(const json::Value& result, int removed, int added, int absorbed, int controls = 0,
                int sysex = 0, std::source_location at = std::source_location::current()) {
    INFO("line ", at.line());
    const auto* edits = result.find("edits");
    REQUIRE(edits);
    INFO(json::writeCompact(*edits));
    for (const char* key :
         {"removed", "added", "absorbed", "code_notes", "controls", "sysex", "unchanged"})
        REQUIRE_MESSAGE(edits->find(key), key);
    CHECK(edits->find("removed")->asInt() == removed);
    CHECK(edits->find("added")->asInt() == added);
    CHECK(edits->find("absorbed")->asInt() == absorbed);
    CHECK(edits->find("controls")->asInt() == controls);
    CHECK(edits->find("sysex")->asInt() == sysex);
}

// `id` as the merge's target knows it.
std::string mapped(const json::Value& merged, const std::string& id) {
    const auto* remapped = merged.find("remapped");
    REQUIRE(remapped);
    const auto* fresh = remapped->find(id);
    return fresh ? fresh->asString() : id;
}

TEST_CASE_FIXTURE(EditsRig, "music edits: a longer played loop sets the playhead and active note") {
    const auto it = phrase();
    edit(it, R"([{"op":"add","pitch":72,"start":3.5,"length":1,"velocity":100}])");
    run("item.set", json::Value::object({{"item", it}, {"length", 12}, {"loop", true}}));
    for (auto beat : {4.1, 8.75}) {
        auto args = change(it, "{}");
        args["at"] = beat;
        auto check = run("music.check", args);
        REQUIRE(check["edits"]["period"] == 4.5);
        REQUIRE(check["active_count"] == 1);
        CHECK(check["active"].at(0).find("pitch")->asInt() == 72);
        CHECK(check["active"].at(0).find("by_hand")->asBool());
        CHECK(check["source_frame"].asInt() == (beat == 4.1 ? 98400 : 102000));
        CHECK(check["source_beat"].asDouble() == doctest::Approx(beat == 4.1 ? 4.1 : 4.25));
    }
    auto made = keep(it, "{}");
    CHECK(made["edits"]["period"] == 4.5);
}

TEST_CASE_FIXTURE(EditsRig, "music edits: refuse an implicit length change after a short rewrite") {
    const auto track = run("track.add", j(R"({"name":"Kit"})"))["track"];
    const auto it = run("music.write", json::Value::object({{"track", track},
                                                            {"position", 0},
                                                            {"length", 8},
                                                            {"source", "note(0,60,1) note(5,67,1)"},
                                                            {"edits", "leave"}}))["item"]
                        .asString();
    run("item.set", json::Value::object({{"item", it}, {"length", 16}, {"loop", true}}));
    run("midi.write",
        json::Value::object({{"item", it}, {"notation", "voice v; 1: C5:q D5:q E5:q F5:q"}}));
    auto args = change(it, "{}");
    auto check = run("music.check", args);
    CHECK(check["edits"]["period"] == 4.);
    CHECK(check["seconds"] == 2.);
    args["source"] = "note(0,60,1) note(5,67,1)\nnote(6,64,.5)";
    for (const char* command : {"music.check", "music.write", "music.preview"}) {
        auto e = refused(command, args);
        CHECK(e.code == "music.edits.conflict");
        REQUIRE(e.loc);
        CHECK(e.loc->line == 2);
    }
    CHECK(midi(active(it)).sequence.length == 3840);
}

}  // namespace

TEST_CASE_FIXTURE(
    EditsRig, "music edits: touched notes stay as played and their neighbours follow the code") {
    const auto it = phrase(), first = active(it);
    REQUIRE(notes(first) == kOriginal);
    checkTake(it, false);
    edit(it, kHand);
    // No command writes sysex into an item.
    const midi::Sysex message{480, {0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7}};
    const auto step = requireValue(app->beginTransaction(origin(), "Sysex"));
    app->txn().modify<model::MidiSource>(*take(first).source,
                                         [&](auto& source) { source.sequence.sysex = {message}; });
    REQUIRE(app->commitTransaction(step));
    checkTake(it, true);
    const auto byHand = material(first);
    const auto controls = midi(first).sequence.controls;
    REQUIRE(controls.size() == 1);

    // Trying it out reports the same edits and makes no take.
    const auto start = app->head().version;
    const auto checked = run("music.check", change(it, R"({"Touch":50})"));
    checkEdits(checked, 2, 3, 0, 1, 1);
    CHECK(checked.find("edits")->find("code_notes")->asInt() == 1);
    CHECK_FALSE(checked.find("edits")->find("unchanged")->asBool());
    const auto same = run("music.check", change(it, "{}"));
    REQUIRE(same.find("edits"));
    CHECK(same.find("edits")->find("unchanged")->asBool());
    auto quiet = change(it, R"({"Touch":50})");
    quiet["preview"] = false;
    const auto previewed = run("music.preview", quiet);
    CHECK(app->head().version == start);

    const auto made = keep(it, R"({"Touch":50})");
    CHECK(app->head().version == start + 1);
    REQUIRE(previewed.find("edits"));
    REQUIRE(made.find("edits"));
    CHECK(*previewed.find("edits") == *checked.find("edits"));
    CHECK(*made.find("edits") == *checked.find("edits"));
    const auto second = active(it);
    REQUIRE(second != first);
    CHECK(notes(second) == Notes{{0, 960, 0, 60, 50, 0}, kMoved, kSoft, kAdded});
    CHECK(midi(second).sequence.controls == controls);
    CHECK(midi(second).sequence.sysex == std::vector<midi::Sysex>{message});
    checkTake(it, true);
    CHECK(material(first) == byHand);
}

TEST_CASE_FIXTURE(EditsRig, "music edits: a take leaves them behind unless asked") {
    const auto it = phrase(), first = active(it);
    edit(it, kHand);
    const auto byHand = material(first);
    const char* mode = nullptr;
    SUBCASE("by default") {}
    SUBCASE("explicitly") { mode = "leave"; }
    const auto made = run("music.write", change(it, R"({"Touch":50})", mode));
    CHECK_FALSE(made.find("edits"));
    const auto& fresh = midi(active(it)).sequence;
    CHECK(fresh.notes ==
          Notes{{0, 960, 0, 60, 50, 0}, {960, 480, 0, 64, 50, 0}, {1920, 960, 0, 67, 50, 0}});
    CHECK(fresh.controls.empty());
    checkTake(it, false);
    CHECK(material(first) == byHand);
}

TEST_CASE_FIXTURE(EditsRig, "music edits: an unedited take may keep, and gets the code's notes") {
    const auto it = phrase();
    const auto made = keep(it, R"({"Touch":50})");
    checkEdits(made, 0, 0, 0);
    CHECK(made.find("edits")->find("code_notes")->asInt() == 3);
    const auto kept = played(active(it));
    checkTake(it, false);
    run("history.undo");
    run("music.write", change(it, R"({"Touch":50})", "leave"));
    CHECK(played(active(it)) == kept);
}

TEST_CASE_FIXTURE(EditsRig, "music edits: edits the new code makes itself leave a plain take") {
    const auto it = phrase(), first = active(it);
    SUBCASE("a transposed note, which overlaps only the player's own new one") {
        edit(it, R"([{"op":"move","notes":[0],"semitones":2}])");
        const auto made = keep(it, R"({"Key":62})");
        checkEdits(made, 1, 1, 1);
        CHECK(notes(active(it)) == notes(first));
    }
    SUBCASE("a deleted note") {
        edit(it, R"([{"op":"remove","notes":[1]}])");
        auto args = ref(it);
        args["source"] = "note(0,60,1,90)\nnote(2,67,1,90)";
        args["edits"] = "keep";
        run("music.write", args);
        CHECK(notes(active(it)) == Notes{kOriginal[0], kOriginal[2]});
    }
    checkTake(it, false);
}

TEST_CASE_FIXTURE(EditsRig, "music edits: a retimed note is followed for 120 ticks, then refused") {
    const auto it = phrase();
    edit(it, kSoften);
    SUBCASE("120 ticks") {
        checkEdits(keep(it, R"({"Late":0.125})"), 1, 1, 0);
        CHECK(notes(active(it)) == Notes{kOriginal[0], kOriginal[1], kSoft});
        checkTake(it, true);
    }
    SUBCASE("121 ticks") {
        const char* late = R"({"Late":0.12604166666666666})";
        CHECK(refused("music.write", change(it, late)).code == "music.edits.conflict");
        run("music.write", change(it, late, "leave"));
        CHECK(notes(active(it)).back() == midi::Note{2041, 960, 0, 67, 90, 0});
    }
}

TEST_CASE_FIXTURE(EditsRig,
                  "music edits: new code over a deleted note is a conflict, not a guess") {
    const auto it = phrase(), first = active(it);
    edit(it, kRemoveFirst);
    const auto byHand = material(first);
    for (const char* command : {"music.check", "music.preview", "music.write"}) {
        CHECK(refused(command, change(it, R"({"Key":62})")).code == "music.edits.conflict");
        CHECK(active(it) == first);
        CHECK(material(first) == byHand);
    }
    // While the code still writes that note, it stays deleted.
    checkEdits(keep(it, R"({"Touch":50})"), 1, 0, 0);
    CHECK(notes(active(it)) == Notes{{960, 480, 0, 64, 50, 0}, {1920, 960, 0, 67, 50, 0}});
    checkTake(it, true);
}

TEST_CASE_FIXTURE(EditsRig, "music edits: rewritten and overhanging notes carry exactly") {
    const auto it = phrase(), first = active(it);
    SUBCASE("midi.write replaces every note") {
        run("midi.write",
            json::Value::object({{"item", it}, {"notation", "voice v; 1: C5:q D5:q E5:q F5:q"}}));
        const auto written = notes(first);
        REQUIRE(written.size() == 4);
        checkTake(it, true);
        checkEdits(keep(it, R"({"Touch":50})"), 3, 4, 0);
        CHECK(notes(active(it)) == written);
    }
    SUBCASE("a note that rings past the item's end") {
        edit(it, R"([{"op":"add","pitch":72,"start":3.5,"length":1,"velocity":100}])");
        checkEdits(keep(it, R"({"Touch":50})"), 0, 1, 0);
        REQUIRE(notes(active(it)).size() == 4);
        CHECK(notes(active(it)).back() == midi::Note{3360, 960, 0, 72, 100, 0});
    }
    checkTake(it, true);
}

TEST_CASE_FIXTURE(EditsRig, "music edits: carrying again starts from the last take's own code") {
    const auto it = phrase(), first = active(it);
    edit(it, kSoften);
    const auto one = material(first);
    keep(it, R"({"Late":0.125})");
    const auto second = active(it);
    REQUIRE(notes(second) == Notes{kOriginal[0], kOriginal[1], kSoft});
    edit(it, kRemoveFirst);  // a further edit, of the carried take
    const auto two = material(second);

    // The G is now 240 ticks from where the first take's code had it, 120 from the second's.
    checkEdits(keep(it, R"({"Late":0.25,"Touch":50})"), 2, 1, 0);
    const auto third = active(it);
    CHECK(notes(third) == Notes{{960, 480, 0, 64, 50, 0}, kSoft});
    checkTake(it, true);
    CHECK(material(first) == one);
    CHECK(material(second) == two);

    // The first take is still a place to start from.
    const auto three = material(third);
    run("take.activate", json::Value::object({{"item", it}, {"take", first}}));
    keep(it, R"({"Touch":70})");
    CHECK(notes(active(it)) == Notes{{0, 960, 0, 60, 70, 0}, {960, 480, 0, 64, 70, 0}, kSoft});
    CHECK(material(third) == three);
}

TEST_CASE_FIXTURE(EditsRig, "music edits: carried edits undo, redo and reopen with the history") {
    bool saveDone = false, saveUndone = false;
    SUBCASE("live") {}
    SUBCASE("saved and reopened before the undo") { saveDone = true; }
    SUBCASE("undone, then saved and reopened before the redo") { saveUndone = true; }
    auto reopen = [&] {
        save(true);
        open();
    };
    const auto it = phrase(), first = active(it);
    const auto generated = material(first);
    edit(it, kHand);
    const auto byHand = material(first);
    const auto edited = get(it);
    keep(it, R"({"Touch":50})");
    const auto second = active(it), carried = material(second);
    const auto made = get(it);
    if (saveDone) reopen();

    run("history.undo");
    CHECK(get(it) == edited);
    CHECK(material(first) == byHand);
    CHECK_FALSE(app->head().takes.contains(id(second)));
    checkTake(it, true);
    run("history.undo");
    CHECK(material(first) == generated);
    checkTake(it, false);
    if (saveUndone) reopen();
    run("history.redo");
    CHECK(get(it) == edited);
    CHECK(material(first) == byHand);
    run("history.redo");
    CHECK(get(it) == made);
    CHECK(material(second) == carried);

    // The project file alone, without its history, is enough to carry them again.
    save();
    open();
    CHECK(get(it) == made);
    checkEdits(keep(it, R"({"Touch":70})"), 2, 3, 0, 1);
    CHECK(notes(active(it)) == Notes{{0, 960, 0, 60, 70, 0}, kMoved, kSoft, kAdded});
    CHECK(material(first) == byHand);
    CHECK(material(second) == carried);
}

TEST_CASE_FIXTURE(EditsRig, "music edits: expect_midi_hash refuses notes changed since the read") {
    const auto it = phrase();
    const auto before = get(it);
    edit(it, kSoften);
    const auto after = get(it);
    CHECK(*before.find("recipe_hash") == *after.find("recipe_hash"));  // only the notes tell
    const char* mode = "keep";
    SUBCASE("keep") {}
    SUBCASE("leave") { mode = "leave"; }
    for (const char* command : {"music.check", "music.preview", "music.write"}) {
        auto args = change(it, R"({"Touch":50})", mode);
        args["expect_midi_hash"] = *before.find("midi_hash");
        CHECK(refused(command, args).code == "music.stale");
        args["expect_midi_hash"] = *after.find("midi_hash");
        run(command, args);
    }
}

TEST_CASE_FIXTURE(EditsRig, "music edits: edits that cannot be carried are refused, not dropped") {
    const auto it = phrase(), first = active(it);
    edit(it, kSoften);
    auto args = change(it, "{}");
    SUBCASE("the new code makes audio") { args["source"] = "play(sine(pitch), 0, 60, 1)"; }
    SUBCASE("the code's own notes were never kept") {
        // A take edited before the project held them.
        const auto step = requireValue(app->beginTransaction(origin(), "Older project"));
        app->txn().modify<model::MidiSource>(*take(first).source,
                                             [](auto& source) { source.musicBase.reset(); });
        REQUIRE(app->commitTransaction(step));
        const auto got = get(it);
        CHECK(got.find("modified")->asBool());
        CHECK_FALSE(got.find("can_keep_edits")->asBool());
    }
    const auto byHand = material(first);
    refused("music.write", args);
    CHECK(active(it) == first);
    args["edits"] = "leave";
    run("music.write", args);
    CHECK(active(it) != first);
    CHECK(material(first) == byHand);
}

TEST_CASE_FIXTURE(EditsRig, "music edits: a copied or pooled item carries without its sharers") {
    const auto it = phrase(), first = active(it);
    SUBCASE("a duplicate") {
        edit(it, kHand);
        const auto original = material(first);
        const auto copy = run("item.duplicate", ref(it))["id"].asString();
        checkTake(copy, true);
        keep(copy, R"({"Touch":50})");
        CHECK(notes(active(copy)) == Notes{{0, 960, 0, 60, 50, 0}, kMoved, kSoft, kAdded});
        CHECK(active(it) == first);
        CHECK(material(first) == original);
        checkTake(it, true);
    }
    SUBCASE("a pool, edited through its clip") {
        run("scene.add", j(R"({"name":"Verse"})"));
        auto args = ref(it);
        args["track"] = app->head().items.find(id(it))->track.str();
        args["scene"] = app->head().scenes.begin()->id.str();
        args["pooled"] = true;
        run("clip.add", args);
        const auto clip = app->head().clips.begin()->id.str();
        const auto shared = app->head().clips.begin()->value->takes.at(0).str();
        REQUIRE(take(shared).source == take(first).source);
        REQUIRE(midi(first).pooled);
        checkTake(it, false);
        edit(clip, kHand);
        checkTake(it, true);
        const auto pool = material(shared);

        keep(it, R"({"Touch":50})");
        CHECK(notes(active(it)) == Notes{{0, 960, 0, 60, 50, 0}, kMoved, kSoft, kAdded});
        CHECK_FALSE(midi(active(it)).pooled);
        checkTake(it, true);
        CHECK(material(shared) == pool);

        // Detaching one sharer may not take the other's original notes away.
        run("take.activate", json::Value::object({{"item", it}, {"take", first}}));
        run("music.detach", ref(it));
        CHECK(material(shared) == pool);
    }
}

TEST_CASE_FIXTURE(EditsRig, "music edits: detaching keeps the notes, and its undo the choice") {
    const auto it = phrase();
    edit(it, kHand);
    keep(it, R"({"Touch":50})");
    const auto second = active(it), carried = material(second);
    const auto sequence = midi(second).sequence;
    run("music.detach", ref(it));
    CHECK(midi(second).sequence == sequence);
    refused("music.write", change(it, R"({"Touch":70})"));
    run("history.undo");
    CHECK(material(second) == carried);
    keep(it, R"({"Touch":70})");
    CHECK(notes(active(it)) == Notes{{0, 960, 0, 60, 70, 0}, kMoved, kSoft, kAdded});
}

TEST_CASE_FIXTURE(EditsRig, "music edits: a carried take replays in a merge under new numbers") {
    createBranch();
    const auto it = phrase(), first = active(it);
    edit(it, kHand);
    keep(it, R"({"Touch":50})");
    const auto second = active(it);
    const auto firstMidi = midi(first), secondMidi = midi(second);
    const auto recipe = take(second).music;
    switchBranch("main");
    const auto lead = phrase("Lead");
    REQUIRE(lead == it);
    const auto leadBefore = material(active(lead));

    const auto merged = run("branch.merge", j(R"({"from":"variation"})"));
    CHECK_FALSE(merged.find("fast_forward")->asBool());
    const auto newItem = mapped(merged, it), newFirst = mapped(merged, first),
               newSecond = mapped(merged, second);
    REQUIRE(newItem != it);
    REQUIRE(newSecond != second);
    CHECK(active(newItem) == newSecond);
    CHECK(model::toJson(midi(newFirst)) == model::toJson(firstMidi));
    CHECK(model::toJson(midi(newSecond)) == model::toJson(secondMidi));
    CHECK(take(newSecond).music == recipe);
    checkTake(newItem, true);
    CHECK(material(active(lead)) == leadBefore);

    keep(newItem, R"({"Touch":70})");
    CHECK(notes(active(newItem)) == Notes{{0, 960, 0, 60, 70, 0}, kMoved, kSoft, kAdded});
}

TEST_CASE_FIXTURE(EditsRig, "music edits: a merge refuses a take made from notes main changed") {
    const auto it = phrase(), first = active(it);
    const char* mode = nullptr;
    SUBCASE("left by default") {}
    SUBCASE("left explicitly") { mode = "leave"; }
    SUBCASE("kept") { mode = "keep"; }
    edit(it, kSoften);
    createBranch();
    run("music.write", change(it, R"({"Touch":50})", mode));
    const auto second = active(it), onBranch = material(second);
    switchBranch("main");
    edit(it, kRemoveFirst);
    const auto onMain = material(first);

    CHECK(refused("branch.merge", j(R"({"from":"variation"})")).code == "branch.conflict");
    CHECK(active(it) == first);
    CHECK(material(first) == onMain);
    switchBranch("variation");
    CHECK(active(it) == second);
    CHECK(material(second) == onBranch);
}

TEST_CASE_FIXTURE(EditsRig, "music edits: an overdub keeps its code and carries what was played") {
    const auto it = phrase(), first = active(it);
    const auto track = app->head().items.find(id(it))->track;
    bool edited = false;
    SUBCASE("over the code's notes") {}
    SUBCASE("over hand edits") { edited = true; }
    if (edited) edit(it, kSoften);
    const auto before = material(first);
    run("track.set",
        json::Value::object({{"track", track.str()}, {"record_mode", "midi_overdub"}}));

    // E5 from 1.5 to 1.75 s: beats 3 to 3.5 at 120 BPM.
    RecordedTake pass;
    pass.track = track;
    pass.isMidi = true;
    pass.sampleRate = 48000;
    pass.frames = 96000;
    pass.segments = {{0, 0}};
    pass.midi = {{72000, 0, {0x90, 76, 100}}, {84000, 0, {0x80, 76, 0}}};
    REQUIRE(requireValue(app->commitTakes({pass})).size() == 1);
    const auto second = active(it);
    REQUIRE(second != first);
    const midi::Note played{2880, 480, 0, 76, 100, 0};
    const auto third = edited ? kSoft : kOriginal[2];
    REQUIRE(notes(second) == Notes{kOriginal[0], kOriginal[1], third, played});
    CHECK(take(second).music == take(first).music);
    CHECK(take(second).source != take(first).source);
    checkTake(it, true);
    CHECK(material(first) == before);
    const auto overdub = material(second);

    checkEdits(keep(it, R"({"Touch":50})"), edited ? 1 : 0, edited ? 2 : 1, 0);
    CHECK(notes(active(it)) == Notes{{0, 960, 0, 60, 50, 0},
                                     {960, 480, 0, 64, 50, 0},
                                     edited ? kSoft : midi::Note{1920, 960, 0, 67, 50, 0},
                                     played});
    checkTake(it, true);
    CHECK(material(first) == before);
    CHECK(material(second) == overdub);
}
