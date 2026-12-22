// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Automation items drawn by music code as the rest of a project treats them: through undo, on
// disk, replayed by a merge, edited by hand and copied. Every step goes through the dispatcher.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <filesystem>
#include <memory>
#include <source_location>
#include <string>
#include <utility>
#include <vector>

#include "engine_fixture.h"
#include "supple/engine/app.h"
#include "supple/json/json.h"
#include "supple/model/schemas.h"

using namespace supple;
using namespace supple::engine;
namespace fs = std::filesystem;

namespace {

// The lane falls one dB a beat, so a point shows which beat and which lane it was drawn from.
constexpr const char* kDip = R"lua(local x = control("Depth", 6, 0, 12)
curve(0, base(0), "slow")
curve(2, base(2) - x)
curve(beats, base(beats)))lua";

struct AutomationRig {
    engine_fixture::ProcessTempDir root{"supple-music-automation-"};
    std::unique_ptr<EngineApp> app = create(root.path);
    engine_fixture::EngineRegistry registry;
    cmd::Dispatcher bus{registry, *app};

    static std::unique_ptr<EngineApp> create(const fs::path& base) {
        AppOptions o;
        o.workdir = base / "work";
        o.scratchDir = base / "scratch";
        o.chainDir = base / "chains";
        o.presetDir = base / "presets";
        o.templateDir = base / "templates";
        o.projectTemplateDir = base / "project-templates";
        o.pluginPath = {base / "no-plugins"};
        return engine_fixture::createApp(std::move(o), model::Project::linear());
    }

    Result<json::Value> call(std::string command, json::Value args) {
        return bus.execute({std::move(command),
                            std::move(args),
                            {cmd::Origin::Type::Test, "music-automation", ""}});
    }
    json::Value run(std::string command, json::Value args,
                    std::source_location at = std::source_location::current()) {
        INFO(command);
        return requireValue(call(command, std::move(args)), at);
    }
    json::Value run(std::string command, const char* args = "{}",
                    std::source_location at = std::source_location::current()) {
        return run(std::move(command), json::parse(args).value(), at);
    }

    // --- commands ---------------------------------------------------------------------------
    // A track and its volume lane, as the lane's ID.
    std::string addLane(const char* name) {
        const auto track = run("track.add", json::Value::object({{"name", name}}))["track"];
        auto args = json::parse(R"({"param":"volume","points":[{"beat":0,"value":0},
                                    {"beat":16,"value":-16}]})")
                        .value();
        args["track"] = track;
        return run("env.add", std::move(args))["env"].asString();
    }
    static json::Value request(const std::string& lane, double position,
                               const char* source = kDip) {
        return json::Value::object({{"env", lane},
                                    {"position", position},
                                    {"cover", true},  // the fixture lane falls by 1 dB per beat
                                    {"length", 4},
                                    {"source", source},
                                    {"name", "Dip"},
                                    {"seed", 2}});
    }
    std::string automate(const std::string& lane, double position = 0, const char* source = kDip) {
        const auto made = run("music.automate", request(lane, position, source));
        const auto* id = made.find("automation_item");
        REQUIRE(id);
        return id->asString();
    }
    static json::Value ref(const std::string& item) {
        return json::Value::object({{"automation_item", item}});
    }
    static json::Value depth(const std::string& item, double value, const char* control = "Depth") {
        auto args = ref(item);
        args["controls"] = json::Value::object();
        args["controls"][control] = value;
        return args;
    }
    // Always an edit of the one object: never a second item.
    void regenerate(const std::string& item, double value, const char* control = "Depth") {
        const auto count = app->head().autoItems.size();
        auto again = run("music.automate", depth(item, value, control));
        CHECK(again["automation_item"].asString() == item);
        CHECK(app->head().autoItems.size() == count);
    }
    // Refused, and nothing moved.
    Error refused(const char* command, json::Value args,
                  std::source_location at = std::source_location::current()) {
        const auto version = app->head().version;
        auto error = requireError(call(command, std::move(args)), at);
        CHECK(app->head().version == version);
        return error;
    }
    json::Value set(const std::string& item, const char* changes) {
        auto args = json::parse(changes).value();
        args["item"] = item;
        return run("autoitem.set", std::move(args));
    }
    void reopen(const char* folder, bool history = false) {
        const auto path = (root.path / folder / "song.json").string();
        run("project.save", json::Value::object({{"path", path}, {"history", history}}));
        const auto opened = run("project.open", json::Value::object({{"path", path}}));
        // A branch whose steps may not replay would be dropped with a warning.
        const auto* warnings = opened.find("warnings");
        CHECK_MESSAGE(!warnings, (warnings ? json::writeCompact(*warnings) : std::string()));
    }
    // Creating the branch also switches to it.
    void createBranch() { run("branch.create", R"({"name":"variation"})"); }
    void switchBranch(const char* name) {
        run("branch.switch", json::Value::object({{"name", name}}));
    }
    // Main has moved since the fork in every case here: the branch's steps must replay.
    json::Value replayMerge() {
        auto merged = run("branch.merge", R"({"from":"variation"})");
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
    model::AutomationItem item(const std::string& text) const {
        const auto* found = app->head().autoItems.find(id(text));
        REQUIRE_MESSAGE(found, text);
        return *found;
    }
    model::MusicRecipe recipe(const std::string& text) const {
        const auto held = item(text).music;
        REQUIRE_MESSAGE(held.has_value(), text);
        return *held;
    }
    model::Envelope envelope(const std::string& text) const {
        const auto* found = app->head().envelopes.find(id(text));
        REQUIRE_MESSAGE(found, text);
        return *found;
    }
    static std::string text(const model::AutomationItem& held) {
        return json::writeCompact(model::toJson(held));
    }
    std::string itemJson(const std::string& name) const { return text(item(name)); }
    json::Value get(const std::string& name) { return run("music.get", ref(name)); }
    bool modified(const std::string& name) { return get(name)["modified"].asBool(); }
    void checkMissing(const std::string& name) {
        CHECK(requireError(call("music.get", ref(name))).code == "music.missing");
    }
    // Three points at beats 0, 2 and 4 of the item, as kDip draws them.
    void checkDip(const std::string& name, double start, double middle, double end) const {
        INFO(name);
        const auto points = item(name).points;
        REQUIRE(points.size() == 3);
        CHECK(points[0].pos == doctest::Approx(0));
        CHECK(points[1].pos == doctest::Approx(2));
        CHECK(points[2].pos == doctest::Approx(4));
        CHECK(points[0].value == doctest::Approx(start));
        CHECK(points[1].value == doctest::Approx(middle));
        CHECK(points[2].value == doctest::Approx(end));
        CHECK(points[0].shape == model::PointShape::Slow);
        CHECK(points[1].shape == model::PointShape::Linear);
    }
    double played(const std::string& lane, double beat) const {
        return model::pointsValueAt(model::effectivePoints(app->head(), id(lane)), beat, 99);
    }
};

// `id` as the merge's target knows it.
std::string mapped(const json::Value& merged, const std::string& id) {
    const auto* remapped = merged.find("remapped");
    REQUIRE(remapped);
    const auto* fresh = remapped->find(id);
    return fresh ? fresh->asString() : id;
}

}  // namespace

TEST_CASE_FIXTURE(AutomationRig,
                  "music automation history: each gesture is one undo step, kept on disk") {
    bool saveDone = false, saveUndone = false;
    SUBCASE("live") {}
    SUBCASE("saved and reopened before the undo") { saveDone = true; }
    SUBCASE("undone, then saved and reopened before the redo") { saveUndone = true; }

    const auto lane = addLane("Pad");
    const auto under = envelope(lane);
    const auto before = app->head().version;
    const auto ai = automate(lane);
    CHECK(app->head().version == before + 1);
    checkDip(ai, 0, -8, -4);
    const auto first = get(ai);
    const auto firstItem = itemJson(ai);
    for (const char* key :
         {"automation_item", "env", "position", "length", "kind", "name", "modified", "recipe"})
        CHECK_MESSAGE(first.find(key), key);
    CHECK(*first.find("recipe") == *model::toJson(item(ai)).find("music"));
    CHECK(recipe(ai).source == kDip);
    CHECK(recipe(ai).seed == 2);

    regenerate(ai, 9);
    CHECK(app->head().version == before + 2);
    checkDip(ai, 0, -11, -4);
    CHECK(recipe(ai).outputHash != (*first.find("recipe")->find("output_hash")).asString());
    const auto second = get(ai);
    const auto secondItem = itemJson(ai);
    CHECK(envelope(lane) == under);
    if (saveDone) reopen("song", true);
    CHECK(get(ai) == second);

    run("history.undo");
    CHECK(itemJson(ai) == firstItem);
    CHECK(get(ai) == first);
    run("history.undo");
    CHECK(app->head().autoItems.empty());
    CHECK(envelope(lane) == under);
    if (saveUndone) reopen("song", true);

    run("history.redo");
    CHECK(itemJson(ai) == firstItem);
    CHECK(get(ai) == first);
    run("history.redo");
    CHECK(itemJson(ai) == secondItem);
    CHECK(get(ai) == second);
    CHECK(envelope(lane) == under);
}

TEST_CASE_FIXTURE(AutomationRig,
                  "music automation history: a merge renumbers objects and leaves the code alone") {
    // Both sides start at tr_1, en_1 and ai_1, so the branch's are renumbered on main. The
    // control and the item are named exactly like IDs: no text may follow the renumbering.
    const char* source = R"lua(-- tr_1 en_1 ai_1
local x = control("en_1", 6, 0, 12)
curve(0, base(0), "slow")
curve(2, base(2) - x)
curve(beats, base(beats)))lua";
    createBranch();
    const auto lane = addLane("Pad");
    REQUIRE(lane == "en_1");
    auto args = request(lane, 0, source);
    args["name"] = "tr_1";
    const auto ai = run("music.automate", args)["automation_item"].asString();
    REQUIRE(ai == "ai_1");
    const auto firstItem = item(ai);
    regenerate(ai, 9, "en_1");
    auto expected = item(ai);
    const auto onBranch = get(ai);

    switchBranch("main");
    REQUIRE(addLane("Lead") == lane);
    REQUIRE(automate(lane) == ai);
    const auto mainItem = itemJson(ai);
    SUBCASE("live") {}
    SUBCASE("after a save and a reopen") { reopen("song"); }

    const auto merged = replayMerge();
    const auto newLane = mapped(merged, lane), newItem = mapped(merged, ai);
    REQUIRE(newLane != lane);
    REQUIRE(newItem != ai);
    CHECK(itemJson(ai) == mainItem);
    expected.envelope = id(newLane);
    CHECK(itemJson(newItem) == text(expected));
    CHECK(recipe(newItem).source == source);
    CHECK(recipe(newItem).controls.at(0).name == "en_1");
    auto got = get(newItem);
    CHECK(got["env"].asString() == newLane);
    CHECK(got["name"].asString() == "tr_1");
    CHECK_FALSE(got["modified"].asBool());

    // The replayed steps are ordinary ones, and the branch is as it was.
    run("history.undo");
    auto earlier = firstItem;
    earlier.envelope = id(newLane);
    CHECK(itemJson(newItem) == text(earlier));
    run("history.redo");
    regenerate(newItem, 3, "en_1");
    checkDip(newItem, 0, -5, -4);
    CHECK(itemJson(ai) == mainItem);
    switchBranch("variation");
    CHECK(get(ai) == onBranch);
}

TEST_CASE_FIXTURE(AutomationRig,
                  "music automation history: a merge attaches the points, it does not draw them") {
    const auto lane = addLane("Pad");
    createBranch();
    const auto ai = automate(lane);
    regenerate(ai, 9);
    const auto drawn = itemJson(ai);
    switchBranch("main");
    auto flat = json::parse(R"({"points":[{"beat":0,"value":-3}]})").value();
    flat["env"] = lane;
    run("env.points.set", flat);
    const auto under = envelope(lane);

    replayMerge();
    CHECK(itemJson(ai) == drawn);  // evaluated here it would have followed main's lane
    CHECK_FALSE(modified(ai));
    CHECK(envelope(lane) == under);
    regenerate(ai, 9);  // an explicit one does
    checkDip(ai, -3, -12, -3);
}

TEST_CASE_FIXTURE(AutomationRig,
                  "music automation history: a merge never cuts an item main added meanwhile") {
    const auto lane = addLane("Pad");
    createBranch();
    const auto ai = automate(lane);
    const auto drawn = itemJson(ai);
    switchBranch("main");

    bool overlaps = true;
    auto plain = json::parse(R"({"position":2,"length":4,"name":"Hand",
                                 "points":[{"beat":0,"value":-20}]})")
                     .value();
    plain["env"] = lane;
    SUBCASE("music code in the same place") { REQUIRE(automate(lane) == ai); }
    SUBCASE("a plain item over its end") { run("autoitem.add", plain); }
    SUBCASE("a plain item right after it") {
        overlaps = false;
        plain["position"] = 4;
        run("autoitem.add", plain);
    }
    const auto mainItem = itemJson(ai);
    const double at3 = played(lane, 3), at5 = played(lane, 5);

    if (overlaps) {
        const auto error = refused("branch.merge", json::parse(R"({"from":"variation"})").value());
        CHECK(error.code == "branch.conflict");
        CHECK(app->head().autoItems.size() == 1);
        CHECK(played(lane, 3) == at3);
    } else {
        const auto added = mapped(replayMerge(), ai);
        REQUIRE(added != ai);
        CHECK(itemJson(added) == drawn);
        CHECK(played(lane, 2) == doctest::Approx(-8));
    }
    CHECK(itemJson(ai) == mainItem);
    CHECK(played(lane, 5) == at5);
}

TEST_CASE_FIXTURE(
    AutomationRig,
    "music automation history: new points merge with main's scaling, not its points") {
    const auto lane = addLane("Pad");
    const auto ai = automate(lane);
    createBranch();
    regenerate(ai, 9);
    const auto drawn = item(ai);
    switchBranch("main");
    bool conflicts = true;
    SUBCASE("scaled and renamed on main") {
        set(ai, R"({"amplitude":0.5,"baseline":-1,"name":"Softer"})");
        conflicts = false;
    }
    SUBCASE("redrawn by hand on main") {
        set(ai, R"({"points":[{"beat":0,"value":-1},{"beat":4,"value":-2}]})");
    }
    SUBCASE("detached on main") { run("music.detach", ref(ai)); }
    auto expected = item(ai);

    if (conflicts) {
        const auto error = refused("branch.merge", json::parse(R"({"from":"variation"})").value());
        CHECK(error.code == "branch.conflict");
    } else {
        replayMerge();
        expected.points = drawn.points;
        expected.music = drawn.music;
        CHECK_FALSE(modified(ai));
    }
    CHECK(itemJson(ai) == text(expected));
}

TEST_CASE_FIXTURE(AutomationRig,
                  "music automation history: a hand edit marks the item and is never redrawn") {
    const auto lane = addLane("Pad");
    createBranch();
    const auto ai = automate(lane);
    const auto made = recipe(ai);
    const auto drawn = itemJson(ai);
    const char* edit = nullptr;
    SUBCASE("points") { edit = R"({"points":[{"beat":0,"value":-1},{"beat":4,"value":-2}]})"; }
    SUBCASE("source length") { edit = R"({"source_length":2})"; }
    REQUIRE(edit);
    set(ai, edit);
    const auto byHand = itemJson(ai);
    REQUIRE(byHand != drawn);
    CHECK(modified(ai));
    CHECK(recipe(ai) == made);  // a record of the generated points, not of the edit
    CHECK(refused("music.automate", depth(ai, 9)).code == "music.modified");
    CHECK(itemJson(ai) == byHand);
    run("history.undo");
    CHECK_FALSE(modified(ai));
    CHECK(itemJson(ai) == drawn);
    run("history.redo");
    CHECK(modified(ai));

    // The edit is as durable as the gesture: replayed by a merge, then saved.
    switchBranch("main");
    run("track.add", R"({"name":"Lead"})");
    replayMerge();
    reopen("song");
    CHECK(itemJson(ai) == byHand);
    CHECK(modified(ai));
    CHECK(refused("music.automate", depth(ai, 9)).code == "music.modified");
}

TEST_CASE_FIXTURE(AutomationRig,
                  "music automation history: new points keep where the item is and how it plays") {
    const auto lane = addLane("Pad");
    const auto ai = automate(lane);
    set(ai, R"({"position":8,"amplitude":0.5,"baseline":-1,"loop":false,"name":"Kept dip"})");
    CHECK_FALSE(modified(ai));
    auto expected = item(ai);
    regenerate(ai, 9);
    checkDip(ai, -8, -19, -12);  // the lane where the item now is
    const auto next = item(ai);
    expected.points = next.points;
    expected.music = next.music;
    CHECK(text(next) == text(expected));
    reopen("song");
    CHECK(itemJson(ai) == text(expected));
    CHECK_FALSE(modified(ai));
}

TEST_CASE_FIXTURE(AutomationRig,
                  "music automation history: detaching replays, undoes and saves the same points") {
    const auto lane = addLane("Pad");
    const auto ai = automate(lane);
    const auto attached = itemJson(ai);
    auto plain = item(ai);
    plain.music.reset();
    auto isDetached = [&] {
        checkMissing(ai);
        CHECK(itemJson(ai) == text(plain));  // only the recipe goes
    };
    createBranch();
    run("music.detach", ref(ai));
    isDetached();
    run("history.undo");
    CHECK(itemJson(ai) == attached);
    run("history.redo");
    isDetached();

    switchBranch("main");
    CHECK(itemJson(ai) == attached);
    addLane("Lead");
    replayMerge();
    isDetached();
    reopen("song");
    isDetached();
}

TEST_CASE_FIXTURE(AutomationRig,
                  "music automation history: a copy is redrawn alone, once it has its own points") {
    const auto lane = addLane("Pad");
    const auto ai = automate(lane);
    bool pooled = false;
    SUBCASE("an independent copy") {}
    SUBCASE("a pooled copy, taken out of the pool") { pooled = true; }
    const auto copy =
        run("autoitem.duplicate", json::Value::object({{"item", ai}, {"pooled", pooled}}))["id"]
            .asString();
    REQUIRE(copy != ai);
    CHECK(recipe(copy) == recipe(ai));
    CHECK_FALSE(modified(copy));
    const auto original = itemJson(ai), copied = itemJson(copy);
    if (pooled) {
        for (const auto& each : {ai, copy}) refused("music.automate", depth(each, 9));
        CHECK(itemJson(ai) == original);
        CHECK(itemJson(copy) == copied);
        run("autoitem.unpool", json::Value::object({{"item", copy}}));
    }
    regenerate(copy, 9);
    checkDip(copy, -4, -15, -8);  // beat 4 on, where the copy sits
    CHECK(item(copy).position == doctest::Approx(4));
    CHECK(itemJson(ai) == original);
    const auto redrawn = itemJson(copy);
    reopen("song");
    CHECK(itemJson(ai) == original);
    CHECK(itemJson(copy) == redrawn);
}

TEST_CASE_FIXTURE(AutomationRig,
                  "music automation history: only drawing again needs the audio it listened to") {
    const auto lane = addLane("Bell");
    const auto bell = run("music.write", R"json({"track":"tr_1","position":0,"length":4,"seed":2,
        "source":"play(sine(pitch) * decay(.1), 0, 'A4', 1)"})json")["item"]
                          .asString();
    createBranch();
    auto args = request(lane, 0, R"lua(local x = control("Depth", 6, 0, 12)
local rms, peak = level(0, .1)
curve(0, base(0) - x * peak)
curve(beats, base(beats)))lua");
    args["input"] = bell;
    const auto ai = run("music.automate", args)["automation_item"].asString();
    const auto drawn = itemJson(ai);
    const auto bound = recipe(ai).input;
    REQUIRE(bound.has_value());
    const double dip = item(ai).points.at(0).value;
    CHECK(dip < -0.01);  // it heard the bell

    REQUIRE(app->head().media.size() == 1);
    fs::path file = (*app->head().media.begin()).value->path;
    if (file.is_relative()) file = app->mediaDir() / file;
    const auto hidden = root.path / "hidden.wav";
    REQUIRE(fs::is_regular_file(file));
    fs::rename(file, hidden);

    run("history.undo");
    run("history.redo");
    CHECK(itemJson(ai) == drawn);
    switchBranch("main");
    run("track.add", R"({"name":"Lead"})");
    replayMerge();
    CHECK(itemJson(ai) == drawn);
    CHECK(refused("music.automate", depth(ai, 9)).code == "music.input");
    CHECK(itemJson(ai) == drawn);

    // Back in place, the binding is found again after the first save has moved the recording.
    fs::rename(hidden, file);
    reopen("song");
    CHECK(itemJson(ai) == drawn);
    regenerate(ai, 9);
    CHECK(recipe(ai).input == bound);
    CHECK(item(ai).points.at(0).value == doctest::Approx(dip * 1.5));
}
