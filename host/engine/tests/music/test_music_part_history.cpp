// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A MIDI part is captured when music code reads it. The copy outlives its source through saves,
// undo, takes, merges and hand edits, and only an explicit `part` replaces it. Every step goes
// through the dispatcher.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <filesystem>
#include <memory>
#include <source_location>
#include <string>
#include <utility>
#include <vector>

#include "engine_fixture.h"
#include "supple/base/files.h"
#include "supple/engine/app.h"
#include "supple/json/json.h"
#include "supple/model/schemas.h"

using namespace supple;
using namespace supple::engine;
namespace fs = std::filesystem;

namespace {

using json::Value;
using Pitches = std::vector<int>;

constexpr const char* kLine = "voice v; 1: C4:q D4:q E4:q F4:q";
constexpr const char* kOther = "voice v; 1: G4:h A4:h";
// The source's first note moves from C4 to Bb3.
constexpr const char* kMoveFirst = R"([{"op":"move","notes":[0],"semitones":-2}])";

// An octave above the part, or a C4 when none is bound.
constexpr const char* kReply = R"lua(local up = math.floor(control("Up", 12, 0, 24))
note(part(phrase("1: C3:w")), {transpose = up}))lua";
const Pitches kBefore{72, 74, 76, 77}, kAfter{70, 74, 76, 77};

// One point per note: C4 is -12 dB.
constexpr const char* kFollow = R"lua(local depth = control("Depth", 1, 0, 2)
for _, n in ipairs(part()) do curve(n.beat, (n.key - 72) * depth) end)lua";

Value j(const char* text) { return json::parse(text).value(); }

struct Root {
    engine_fixture::ProcessTempDir root{"supple-music-part-"};
};

// One running app with its own project.
struct Desk {
    fs::path work;
    std::unique_ptr<EngineApp> app;
    engine_fixture::EngineRegistry registry;
    cmd::Dispatcher bus;

    Desk(const fs::path& folder, const fs::path& library)
        : work(folder), app(create(folder, library)), bus(registry, *app) {}

    static std::unique_ptr<EngineApp> create(const fs::path& base, const fs::path& library) {
        AppOptions o;
        o.workdir = base;
        o.scratchDir = base / "scratch";
        o.chainDir = base / "chains";
        o.presetDir = base / "presets";
        o.templateDir = base / "templates";
        o.projectTemplateDir = base / "project-templates";
        o.pluginPath = {base / "no-plugins"};
        o.musicDir = library;
        return engine_fixture::createApp(std::move(o), model::Project::linear());
    }

    Result<Value> call(const std::string& command, Value args) {
        return bus.execute({command, std::move(args), {cmd::Origin::Type::Test, "music-part", ""}});
    }
    Value run(const std::string& command, Value args = Value::object(),
              std::source_location at = std::source_location::current()) {
        INFO(command);
        return requireValue(call(command, std::move(args)), at);
    }
    // A refusal leaves the session exactly as it was.
    Error refused(const std::string& command, Value args,
                  std::source_location at = std::source_location::current()) {
        INFO(command);
        const auto before = app->head().version;
        auto error = requireError(call(command, std::move(args)), at);
        CHECK(app->head().version == before);
        return error;
    }

    // --- commands ---------------------------------------------------------------------------
    std::string addTrack(const char* name) {
        return run("track.add", Value::object({{"name", name}}))["track"].asString();
    }
    // A played item on its own track.
    std::string addSource(const char* notation = kLine, double position = 0) {
        return run("item.add", Value::object({{"track", addTrack("Player")},
                                              {"position", position},
                                              {"notation", notation}}))["item"]
            .asString();
    }
    void edit(const std::string& item, const char* ops) {
        run("midi.edit", Value::object({{"item", item}, {"ops", j(ops)}}));
    }
    void remove(const std::string& item) { run("item.remove", ref(item)); }
    static Value ref(const std::string& target) {
        return Value::object({{target.starts_with("ai_") ? "automation_item" : "item", target}});
    }
    static Value with(Value args, const char* key, const std::string& value) {
        args[key] = value;
        return args;
    }
    static Value bound(const std::string& target, const std::string& part) {
        return with(ref(target), "part", part);
    }
    static Value control(const std::string& target, const char* name, double value) {
        auto args = ref(target);
        args["controls"] = Value::object();
        args["controls"][name] = value;
        return args;
    }
    static Value score(const std::string& part, const char* source = kReply) {
        return Value::object({{"part", part}, {"source", source}});
    }
    std::string reply(const std::string& part, const char* source = kReply) {
        auto args = score(part, source);
        args["new_track"] = true;
        return run("music.write", args)["item"].asString();
    }
    std::string follow(const std::string& part) {
        auto lane = j(R"({"param":"volume","points":[{"beat":0,"value":0}]})");
        lane["track"] = addTrack("Pad");
        auto args = score(part, kFollow);
        args["env"] = run("env.add", lane)["env"];
        return run("music.automate", args)["automation_item"].asString();
    }
    void reopen(bool history = false) {
        const auto path = (work / "song" / "song.json").string();
        run("project.save", Value::object({{"path", path}, {"history", history}}));
        // A branch whose steps may not replay would be dropped with a warning.
        CHECK_FALSE(run("project.open", Value::object({{"path", path}})).find("warnings"));
    }
    void createBranch() { run("branch.create", j(R"({"name":"variation"})")); }
    void switchBranch(const char* name) { run("branch.switch", Value::object({{"name", name}})); }
    // Main has moved since the fork in every case here: the branch's steps must replay.
    Value replayMerge() {
        auto merged = run("branch.merge", j(R"({"from":"variation"})"));
        CHECK_FALSE(merged["fast_forward"].asBool());
        CHECK_FALSE(merged["up_to_date"].asBool());
        return merged;
    }

    // --- what the project holds (copies: a reference would not outlive the next edit) --------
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
    midi::Sequence sequence(const std::string& item) const {
        const auto source = app->head().takes.find(id(active(item)))->source;
        REQUIRE(source.has_value());
        const auto* found = app->head().midi.find(*source);
        REQUIRE_MESSAGE(found, item);
        return found->sequence;
    }
    Pitches pitches(const std::string& item) const {
        Pitches out;
        for (const auto& n : sequence(item).notes) out.push_back(n.pitch);
        return out;
    }
    std::vector<double> levels(const std::string& drawing) const {
        const auto* found = app->head().autoItems.find(id(drawing));
        REQUIRE_MESSAGE(found, drawing);
        std::vector<double> out;
        for (const auto& p : found->points) out.push_back(p.value);
        return out;
    }
    model::MusicRecipe recipe(const std::string& target) const {
        const auto owner = id(target);
        const auto held = owner.kind == model::Kind::AutoItem
                              ? app->head().autoItems.find(owner)->music
                              : app->head().takes.find(id(active(target)))->music;
        REQUIRE_MESSAGE(held.has_value(), target);
        return *held;
    }
    model::MusicPart part(const std::string& target) const {
        const auto held = recipe(target).part;
        REQUIRE_MESSAGE(held.has_value(), target);
        return *held;
    }
    Value get(const std::string& target) { return run("music.get", ref(target)); }
    std::string status(const std::string& target) {
        return get(target)["part"]["status"].asString();
    }
    std::string hash(const std::string& target) { return get(target)["part"]["hash"].asString(); }
};

struct PartRig : Root, Desk {
    PartRig() : Desk(root.path / "work", root.path / "library") {}
};

// `id` as the merge's target knows it.
std::string mapped(const Value& merged, const std::string& id) {
    const auto* remapped = merged.find("remapped");
    REQUIRE(remapped);
    const auto* fresh = remapped->find(id);
    return fresh ? fresh->asString() : id;
}

}  // namespace

TEST_CASE_FIXTURE(PartRig,
                  "music part history: a saved reply keeps its performance without the source") {
    const auto source = addSource();
    edit(source, R"([{"op":"cc.set","number":1,"points":[{"beat":1,"value":64}]}])");
    auto played = sequence(source);
    played.canonicalize();
    REQUIRE(played.notes.size() == 4);
    REQUIRE(played.controls.size() == 1);

    const auto it = reply(source);
    CHECK(pitches(it) == kBefore);
    CHECK(part(it) == model::MusicPart{id(source), played, 0});
    auto expected = get(it);
    REQUIRE(expected.find("part"));
    CHECK(expected["part"]["item"].asString() == source);
    CHECK(expected["part"]["status"].asString() == "current");
    CHECK(expected["part"]["notes"].asInt() == 4);
    CHECK(expected["part"]["controls"].asInt() == 1);
    CHECK(expected["part"]["length"].asDouble() == 4);
    CHECK(*run("music.check", ref(it)).find("part") == expected["part"]);

    // Nothing but the reported status follows the source.
    const auto now = [&](const char* state) {
        expected["part"]["status"] = state;
        CHECK(get(it) == expected);
        CHECK(*run("music.check", ref(it)).find("part") == expected["part"]);
    };
    edit(source, kMoveFirst);
    now("changed");
    run("history.undo");
    now("current");
    run("history.redo");
    remove(source);
    now("missing");
    reopen();
    now("missing");

    refused("music.write", bound(it, source));
    run("music.write", control(it, "Up", 24));
    CHECK(pitches(it) == Pitches{84, 86, 88, 89});
    CHECK(part(it) == model::MusicPart{id(source), played, 0});
    CHECK(status(it) == "missing");
}

TEST_CASE_FIXTURE(PartRig,
                  "music part history: capture, refresh and deletion undo and redo in step") {
    bool saveDone = false, saveUndone = false;
    SUBCASE("live") {}
    SUBCASE("saved and reopened before the undo") { saveDone = true; }
    SUBCASE("undone, then saved and reopened before the redo") { saveUndone = true; }
    const auto source = addSource();
    const auto it = reply(source);
    std::vector<std::pair<Value, Pitches>> states;
    const auto record = [&] { states.emplace_back(get(it), pitches(it)); };
    record();
    edit(source, kMoveFirst);
    record();
    run("music.write", bound(it, source));
    record();
    remove(source);
    record();
    run("music.write", control(it, "Up", 24));
    record();
    REQUIRE(states[1].second == kBefore);
    REQUIRE(states[2].second == kAfter);
    if (saveDone) reopen(true);

    for (std::size_t i = states.size(); i-- > 0;) {
        CAPTURE(i);
        CHECK(get(it) == states[i].first);
        CHECK(pitches(it) == states[i].second);
        run("history.undo");
    }
    CHECK_FALSE(app->head().items.contains(id(it)));  // with its track, in one step
    CHECK(app->head().items.contains(id(source)));
    if (saveUndone) reopen(true);
    for (std::size_t i = 0; i < states.size(); ++i) {
        CAPTURE(i);
        run("history.redo");
        CHECK(get(it) == states[i].first);
        CHECK(pitches(it) == states[i].second);
    }
}

TEST_CASE_FIXTURE(PartRig,
                  "music part history: each take keeps its own part, to refresh, borrow or clear") {
    const auto source = addSource();
    const auto it = reply(source), first = active(it);
    const auto before = part(it);
    edit(source, kMoveFirst);
    run("music.write", ref(it));  // nothing asked for the new notes
    CHECK(pitches(it) == kBefore);
    CHECK(part(it) == before);
    run("music.write", bound(it, source));
    const auto second = active(it);
    const auto after = part(it);
    CHECK(pitches(it) == kAfter);
    CHECK(status(it) == "current");
    remove(source);

    // Both performances are still there to borrow, by this item or another score.
    run("music.write", bound(it, "saved:" + first));
    CHECK(pitches(it) == kBefore);
    CHECK(part(it) == before);
    auto args = score("saved:" + second);
    args["new_track"] = true;
    args["position"] = 8;
    args["length"] = 4;
    const auto other = run("music.write", args)["item"].asString();
    CHECK(pitches(other) == kAfter);
    CHECK(part(other) == after);

    run("music.write", bound(it, "none"));
    const auto cleared = active(it);
    CHECK_FALSE(recipe(it).part);
    CHECK_FALSE(get(it).find("part"));
    CHECK(pitches(it) == Pitches{60});
    run("music.write", ref(it));
    CHECK_FALSE(recipe(it).part);
    refused("music.write", bound(it, "saved:" + cleared));

    // A new take starts from the active one, not from the latest.
    run("take.activate", Value::object({{"item", it}, {"take", second}}));
    run("music.write", control(it, "Up", 0));
    CHECK(part(it) == after);
    CHECK(pitches(it) == Pitches{58, 62, 64, 65});
}

TEST_CASE_FIXTURE(PartRig, "music part history: expect_part_hash guards the performance it reads") {
    const auto source = addSource();
    const auto it = reply(source);
    const auto before = hash(it);
    // The same notes elsewhere are the same performance, whatever item they came from.
    const auto copy = run("item.duplicate", ref(source))["id"].asString();
    REQUIRE(copy != source);
    auto copied = run("music.check", bound(it, copy));
    CHECK(copied["part"]["item"].asString() == copy);
    CHECK(copied["part"]["hash"].asString() == before);

    edit(source, kMoveFirst);
    const auto after = run("music.check", score(source))["part"]["hash"].asString();
    REQUIRE(after != before);
    for (const char* command : {"music.check", "music.preview", "music.write"}) {
        CAPTURE(command);
        auto saved = ref(it);
        if (command == std::string("music.preview")) {
            saved["preview"] = false;
            saved["include_audio"] = false;
        }
        const auto fresh = with(saved, "part", source);
        CHECK(refused(command, with(fresh, "expect_part_hash", before)).code == "music.stale");
        CHECK(refused(command, with(saved, "expect_part_hash", after)).code == "music.stale");
        // Without `part` the saved copy is read, so the source's edit is no reason to refuse.
        run(command, with(saved, "expect_part_hash", before));
        run(command, with(fresh, "expect_part_hash", after));
    }
    CHECK(hash(it) == after);
    CHECK(pitches(it) == kAfter);
}

TEST_CASE_FIXTURE(PartRig,
                  "music part history: a player's edits of the reply survive a refreshed part") {
    const auto source = addSource();
    const auto it = reply(source), first = active(it);
    const auto keep = [](Value args) { return with(std::move(args), "edits", "keep"); };

    SUBCASE("beside the notes that changed") {
        edit(it, R"([{"op":"velocity","notes":[2],"velocity":40},
                     {"op":"add","pitch":84,"start":3.5,"length":0.5,"velocity":100}])");
        const auto byHand = sequence(it);
        edit(source, R"([{"op":"move","notes":[0],"semitones":-2},
                         {"op":"velocity","notes":[3],"velocity":60}])");
        bool reopened = false;
        SUBCASE("live") {}
        SUBCASE("from the project file alone") { reopened = true; }
        if (reopened) reopen();

        auto same = run("music.check", keep(ref(it)));
        CHECK(same["edits"]["unchanged"].asBool());
        auto made = run("music.write", keep(bound(it, source)));
        CHECK(made["edits"]["removed"].asInt() == 1);
        CHECK(made["edits"]["added"].asInt() == 2);
        auto expected = byHand.notes;
        REQUIRE(expected.size() == 5);
        expected[0].pitch = 70;
        expected[3].velocity = 60;
        CHECK(sequence(it).notes == expected);
        CHECK(status(it) == "current");
        CHECK(get(it)["modified"].asBool());

        // The kept edits outlive the source, and the earlier take has them too.
        remove(source);
        run("music.write", keep(ref(it)));
        CHECK(sequence(it).notes == expected);
        run("take.activate", Value::object({{"item", it}, {"take", first}}));
        CHECK(sequence(it) == byHand);
    }
    SUBCASE("a deleted note whose own source changed conflicts only on a refresh") {
        edit(it, R"([{"op":"remove","notes":[0]}])");
        edit(source, kMoveFirst);
        const auto captured = part(it);
        CHECK(refused("music.write", keep(bound(it, source))).code == "music.edits.conflict");
        CHECK(active(it) == first);
        run("music.write", keep(ref(it)));
        CHECK(pitches(it) == Pitches{74, 76, 77});
        CHECK(part(it) == captured);
    }
}

TEST_CASE_FIXTURE(PartRig, "music part history: a merge renumbers the origin and nothing else") {
    // Both sides start at it_1, so a hint left as it was would name main's unrelated item.
    createBranch();
    const auto source = addSource();
    const auto it = reply(source), drawing = follow(source);
    bool removed = false, reopened = false;
    SUBCASE("with its source") {}
    SUBCASE("with its source removed on the branch") { removed = true; }
    SUBCASE("after a save and a reopen") { reopened = true; }
    if (removed) remove(source);
    const auto onBranch = get(it);
    auto taken = recipe(it), drawn = recipe(drawing);

    switchBranch("main");
    REQUIRE(addSource(kOther) == source);
    const auto mainNotes = sequence(source);
    if (reopened) reopen();
    const auto merged = replayMerge();
    const auto newSource = mapped(merged, source), newItem = mapped(merged, it),
               newDrawing = mapped(merged, drawing);
    REQUIRE(newSource != source);
    taken.part->item = drawn.part->item = id(newSource);
    CHECK(recipe(newItem) == taken);
    CHECK(recipe(newDrawing) == drawn);
    CHECK(pitches(newItem) == kBefore);
    CHECK(sequence(source) == mainNotes);
    const std::string expected = removed ? "missing" : "current";
    for (const auto& target : {newItem, newDrawing}) {
        CHECK(status(target) == expected);
        CHECK(hash(target) == onBranch.find("part")->find("hash")->asString());
    }
    if (!removed) {
        edit(newSource, kMoveFirst);
        run("music.write", bound(newItem, newSource));
        CHECK(pitches(newItem) == kAfter);
    }
    switchBranch("variation");
    CHECK(get(it) == onBranch);
}

TEST_CASE_FIXTURE(PartRig,
                  "music part history: a merge attaches the part that was heard on the branch") {
    const auto source = addSource();
    createBranch();
    const auto it = reply(source);
    const auto heard = recipe(it);
    switchBranch("main");
    std::string expected;
    // Reading the source is no edit of it, so neither change is a conflict.
    SUBCASE("main changed the source") {
        edit(source, kMoveFirst);
        expected = "changed";
    }
    SUBCASE("main removed the source") {
        remove(source);
        expected = "missing";
    }
    const auto added = mapped(replayMerge(), it);
    CHECK(recipe(added) == heard);
    CHECK(pitches(added) == kBefore);
    CHECK(status(added) == expected);
    run("music.write", control(added, "Up", 24));
    CHECK(pitches(added) == Pitches{84, 86, 88, 89});
}

TEST_CASE_FIXTURE(PartRig, "music part history: a drawing keeps, refreshes and lends its part") {
    using Levels = std::vector<double>;
    const auto source = addSource(kLine, 4);
    const auto ai = follow(source);
    auto got = get(ai);
    CHECK(got["position"].asDouble() == 4);
    CHECK(got["length"].asDouble() == 4);
    CHECK(got["part"]["status"].asString() == "current");
    CHECK(levels(ai) == Levels{-12, -10, -8, -7});
    const auto before = part(ai);

    edit(source, kMoveFirst);
    CHECK(status(ai) == "changed");
    run("music.automate", control(ai, "Depth", .5));
    CHECK(levels(ai) == Levels{-6, -5, -4, -3.5});
    CHECK(part(ai) == before);
    CHECK(refused("music.automate",
                  with(bound(ai, source), "expect_part_hash", got["part"]["hash"].asString()))
              .code == "music.stale");
    run("music.automate", bound(ai, source));
    CHECK(levels(ai) == Levels{-7, -5, -4, -3.5});
    const auto after = part(ai);
    run("history.undo");
    CHECK(part(ai) == before);
    run("history.redo");

    remove(source);
    reopen();
    // The next item is a new one: it may not pass for the origin.
    const auto unrelated = addSource(kOther);
    CHECK(unrelated != source);
    CHECK(status(ai) == "missing");
    CHECK(part(ai) == after);
    run("music.automate", control(ai, "Depth", 1));
    CHECK(levels(ai) == Levels{-14, -10, -8, -7});

    // A take reads the drawing's copy, and the drawing a take's.
    auto args = score("saved:" + ai);
    args["new_track"] = true;
    args["length"] = 4;
    const auto it = run("music.write", args)["item"].asString();
    CHECK(pitches(it) == kAfter);
    CHECK(part(it) == after);
    run("music.write", bound(it, unrelated));
    run("music.automate", bound(ai, "saved:" + active(it)));
    CHECK(levels(ai) == Levels{-5, -3});
    CHECK(part(ai) == part(it));
}

TEST_CASE_FIXTURE(PartRig, "music part history: the library keeps the code and no performance") {
    constexpr const char* kEcho = "note(part(), {transpose = 12})";
    const auto source = addSource();
    const auto it = reply(source, kEcho);
    const auto digest = hash(it).substr(7);
    auto entry = run("music.library.save", Value::object({{"name", "Echo"}, {"item", it}}));
    CHECK(entry["uses_part"] == true);
    CHECK(entry["material"] == false);
    auto kept =
        run("music.library.save",
            Value::object({{"name", "Echo"}, {"source", kEcho}, {"expect_hash", entry["hash"]}}));
    CHECK(kept["uses_part"] == true);
    const auto file = requireValue(readTextFile(root.path / "library" / "Echo.lua"));
    const auto read = json::writeCompact(run("music.library.get", j(R"({"name":"Echo"})")));
    for (const auto& held : {file, read}) {
        CHECK(held.find(kEcho) != std::string::npos);
        for (const auto& leaked : {source, digest, std::string("sequence")})
            CHECK_MESSAGE(held.find(leaked) == std::string::npos, leaked);
    }

    // Another project also has an it_1: the program must ask, not find it by itself.
    Desk other(root.path / "other", root.path / "library");
    REQUIRE(other.addSource(kOther) == source);
    auto args = j(R"({"library":"Echo","new_track":true,"length":4})");
    CHECK(other.refused("music.write", args).code == "music.part");
    const auto made = other.run("music.write", with(args, "part", source))["item"].asString();
    CHECK(other.pitches(made) == Pitches{79, 81});
    CHECK(other.hash(made).substr(7) != digest);

    // On an existing reply the new program reads that reply's own saved part.
    const auto plain = other.reply(source, "note(part())");
    other.remove(source);
    other.run("music.write", with(ref(plain), "library", "Echo"));
    CHECK(other.pitches(plain) == Pitches{79, 81});
    CHECK(other.status(plain) == "missing");
}

TEST_CASE_FIXTURE(PartRig,
                  "music part history: the part and the audio input are separate bindings") {
    const auto source = addSource();
    const auto bell = run("music.write", Value::object({{"new_track", true},
                                                        {"source", "emit(.3, 0, 4, 1)"},
                                                        {"length", 4}}))["item"]
                          .asString();
    auto args = score(source, R"lua(for _, n in ipairs(part()) do
    emit(sample(t), n.beat, n.duration, n.velocity / 127)
end)lua");
    args["input"] = bell;
    args["new_track"] = true;
    const auto it = run("music.write", args)["item"].asString();
    const auto made = recipe(it);
    REQUIRE(made.input.has_value());
    REQUIRE(made.part.has_value());

    edit(source, R"([{"op":"velocity","notes":[0],"velocity":20}])");
    run("music.write", bound(it, source));
    const auto refreshed = recipe(it);
    CHECK(refreshed.input == made.input);
    CHECK(refreshed.part != made.part);
    CHECK(refreshed.outputHash != made.outputHash);

    auto silent = with(ref(it), "input", "none");
    silent["source"] = "play(sine(pitch), part())";
    run("music.write", silent);
    CHECK_FALSE(recipe(it).input);
    CHECK(recipe(it).part == refreshed.part);

    auto whole = bound(it, "none");
    whole["input"] = bell;
    whole["source"] = "emit(sample(t), 0, 4, 1)";
    run("music.write", whole);
    CHECK(recipe(it).input == made.input);
    CHECK_FALSE(recipe(it).part);
    // A take with only a recording has no performance to lend.
    refused("music.write", bound(it, "saved:" + active(it)));
}
