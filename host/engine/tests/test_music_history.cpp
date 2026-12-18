// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Music code takes (ADR-0121) as the rest of a project treats them: on disk, through undo,
// replayed by a merge, edited by hand and copied. Every step goes through the dispatcher.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <set>
#include <source_location>
#include <string>
#include <utility>

#include "engine_fixture.h"
#include "supple/base/sha256.h"
#include "supple/engine/app.h"
#include "supple/json/json.h"
#include "supple/model/schemas.h"

using namespace supple;
using namespace supple::engine;
namespace fs = std::filesystem;

namespace {

constexpr const char* kBell = R"lua(local ring = knob("Ring", .1, .05, 1)
play(sine(pitch) * decay(ring), 0, "A4", 1))lua";
constexpr const char* kNote = "note(0,60,1,90)";

struct MusicRig {
    explicit MusicRig(bool scratch = true) : app(create(root.path, scratch)) {}

    engine_fixture::ProcessTempDir root{"supple-music-history-"};
    std::unique_ptr<EngineApp> app;
    engine_fixture::EngineRegistry registry;
    cmd::Dispatcher bus{registry, *app};

    // Every folder is inside `root`, the plug-in path included (it names none).
    static std::unique_ptr<EngineApp> create(const fs::path& base, bool scratch) {
        AppOptions o;
        o.workdir = base / "work";
        if (scratch) o.scratchDir = base / "scratch";
        o.chainDir = base / "chains";
        o.presetDir = base / "presets";
        o.templateDir = base / "templates";
        o.projectTemplateDir = base / "project-templates";
        o.pluginPath = {base / "no-plugins"};
        return engine_fixture::createApp(std::move(o), model::Project::linear());
    }

    json::Value run(std::string command, json::Value args,
                    std::source_location at = std::source_location::current()) {
        INFO(command);
        return requireValue(bus.execute({command, std::move(args), origin()}), at);
    }
    json::Value run(std::string command, const char* args = "{}",
                    std::source_location at = std::source_location::current()) {
        return run(std::move(command), json::parse(args).value(), at);
    }
    static cmd::Origin origin() { return {cmd::Origin::Type::Test, "music-history", ""}; }

    // --- commands ---------------------------------------------------------------------------
    std::string addTrack(const char* name) {
        return run("track.add", json::Value::object({{"name", name}}))["track"].asString();
    }
    json::Value write(const std::string& track, const char* source, const char* name = "Bell") {
        return run("music.write", json::Value::object({{"track", track},
                                                       {"source", source},
                                                       {"length", 4},
                                                       {"seed", 2},
                                                       {"name", name},
                                                       {"position", 0}}));
    }
    json::Value regenerate(const std::string& item, const char* control, double value, int seed) {
        auto controls = json::Value::object();
        controls[control] = value;
        return run("music.write",
                   json::Value::object(
                       {{"item", item}, {"controls", std::move(controls)}, {"seed", seed}}));
    }
    void save(const fs::path& path, bool history = false) {
        run("project.save", json::Value::object({{"path", path.string()}, {"history", history}}));
    }
    void open(const fs::path& path) {
        const auto opened = run("project.open", json::Value::object({{"path", path.string()}}));
        // A branch whose steps may not replay would be dropped with a warning.
        const auto* warnings = opened.find("warnings");
        CHECK_MESSAGE(!warnings, (warnings ? json::writeCompact(*warnings) : std::string()));
    }
    void createBranch(const char* name) {
        run("branch.create", json::Value::object({{"name", name}}));
    }
    void switchBranch(const char* name) {
        run("branch.switch", json::Value::object({{"name", name}}));
    }
    // Main has moved since the fork in every case here: the branch's steps must replay.
    json::Value replayMerge(const char* from) {
        auto merged = run("branch.merge", json::Value::object({{"from", from}}));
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
    model::Item item(const std::string& text) const {
        const auto* found = app->head().items.find(id(text));
        REQUIRE_MESSAGE(found, text);
        return *found;
    }
    model::Take take(const std::string& text) const {
        const auto* found = app->head().takes.find(id(text));
        REQUIRE_MESSAGE(found, text);
        return *found;
    }
    std::string takeJson(const std::string& text) const {
        return json::writeCompact(model::toJson(take(text)));
    }
    model::MusicRecipe recipe(const std::string& text) const {
        const auto held = take(text).music;
        REQUIRE_MESSAGE(held.has_value(), text);
        return *held;
    }
    midi::Sequence notes(const std::string& text) const {
        const auto source = take(text).source;
        REQUIRE(source.has_value());
        const auto* found = app->head().midi.find(*source);
        REQUIRE_MESSAGE(found, text);
        return found->sequence;
    }
    // music.get's documented members, as text.
    std::string facts(const std::string& item) {
        const auto got = run("music.get", json::Value::object({{"item", item}}));
        auto out = json::Value::object();
        for (const char* key : {"item", "take", "track", "kind", "recipe", "modified"}) {
            const auto* value = got.find(key);
            REQUIRE_MESSAGE(value, key);
            out[key] = *value;
        }
        return json::writeCompact(out);
    }
    bool modified(const std::string& item) {
        return run("music.get", json::Value::object({{"item", item}}))["modified"].asBool();
    }
    void checkMissing(const std::string& item) {
        const auto got =
            bus.execute({"music.get", json::Value::object({{"item", item}}), origin()});
        REQUIRE_FALSE(got);
        CHECK(got.error().code == "music.missing");
    }
    // An audio take's file: in the current project's media folder, and what was rendered.
    fs::path checkAudio(const std::string& text) const {
        INFO(text);
        const auto held = take(text);
        REQUIRE(held.source.has_value());
        const auto* media = app->head().media.find(*held.source);
        REQUIRE(media);
        fs::path file = media->path;
        if (file.is_relative()) file = app->mediaDir() / file;
        CHECK(file.parent_path().lexically_normal() == app->mediaDir().lexically_normal());
        REQUIRE_MESSAGE(fs::is_regular_file(file), file.string());
        CHECK(requireValue(sha256File(file)) == media->hash);
        if (held.music) CHECK(held.music->outputHash == media->hash);
        return file;
    }
    std::set<std::string> mediaFiles() const {
        std::set<std::string> out;
        std::error_code ec;
        for (fs::recursive_directory_iterator it(app->mediaDir(), ec), end; !ec && it != end;
             it.increment(ec))
            if (it->is_regular_file())
                out.insert(it->path().lexically_relative(app->mediaDir()).generic_string());
        return out;
    }
};

// A headless engine's unsaved project: no folder of its own, media in the work directory.
struct HeadlessRig : MusicRig {
    HeadlessRig() : MusicRig(false) {}
};

// `id` as the merge's target knows it.
std::string mapped(const json::Value& merged, const std::string& id) {
    const auto* remapped = merged.find("remapped");
    REQUIRE(remapped);
    const auto* fresh = remapped->find(id);
    return fresh ? fresh->asString() : id;
}

double controlValue(const model::MusicRecipe& recipe, const std::string& name) {
    const auto found = std::find_if(recipe.controls.begin(), recipe.controls.end(),
                                    [&](const auto& control) { return control.name == name; });
    REQUIRE_MESSAGE(found != recipe.controls.end(), name);
    return found->value;
}

}  // namespace

TEST_CASE_FIXTURE(MusicRig,
                  "music history: the first save moves every take's audio, a save as copies it") {
    const auto track = addTrack("Bell");
    auto written = write(track, kBell);
    const std::string it = written["item"].asString(), first = written["take"].asString();
    auto again = regenerate(it, "Ring", 0.3, 3);
    const std::string second = again["take"].asString();
    CHECK(again["item"].asString() == it);
    CHECK(recipe(first).outputHash != recipe(second).outputHash);
    CHECK(app->mediaDir() == root.path / "scratch" / "media");
    const auto got = facts(it), firstTake = takeJson(first), secondTake = takeJson(second);
    const auto files = mediaFiles();
    CHECK(files.size() == 2);  // the inactive take keeps its own file

    auto intact = [&](const fs::path& folder) {
        INFO(folder.string());
        CHECK(app->mediaDir() == folder / "media");
        CHECK(facts(it) == got);
        CHECK(takeJson(first) == firstTake);
        CHECK(takeJson(second) == secondTake);
        CHECK(mediaFiles() == files);
        checkAudio(first);
        checkAudio(second);
    };
    intact(root.path / "scratch");

    const auto one = root.path / "one", two = root.path / "two";
    save(one / "song.json");
    CHECK_FALSE(fs::exists(root.path / "scratch"));
    intact(one);
    open(one / "song.json");
    intact(one);

    save(two / "song.json");
    CHECK(fs::exists(one / "media"));
    intact(two);
    fs::remove_all(one);  // nothing may still lead back to the first folder
    open(two / "song.json");
    intact(two);

    // The file alone is enough to make another take, in the new folder.
    const std::string third = regenerate(it, "Ring", 0.6, 4)["take"].asString();
    CHECK(recipe(third).source == kBell);
    CHECK(controlValue(recipe(third), "Ring") == doctest::Approx(0.6));
    checkAudio(third);
    CHECK(takeJson(first) == firstTake);
    CHECK(takeJson(second) == secondTake);
    CHECK(mediaFiles().size() == 3);
}

TEST_CASE_FIXTURE(MusicRig, "music history: each write is one undo step, kept by a saved history") {
    bool saveDone = false, saveUndone = false;
    SUBCASE("live") {}
    SUBCASE("saved and reopened before the undo") { saveDone = true; }
    SUBCASE("undone, then saved and reopened before the redo") { saveUndone = true; }
    auto reopen = [&] {
        save(root.path / "song" / "song.json", true);
        CHECK_FALSE(fs::exists(root.path / "scratch"));
        open(root.path / "song" / "song.json");
    };

    const auto track = addTrack("Bell");
    auto written = write(track, kBell);
    const std::string it = written["item"].asString(), first = written["take"].asString();
    const auto written1 = facts(it);
    const std::string second = regenerate(it, "Ring", 0.3, 3)["take"].asString();
    const auto written2 = facts(it);
    const auto files = mediaFiles();
    if (saveDone) reopen();

    run("history.undo");
    CHECK(facts(it) == written1);
    CHECK(item(it).takes == std::vector<model::Id>{id(first)});
    CHECK_FALSE(app->head().takes.contains(id(second)));
    checkAudio(first);
    run("history.undo");
    CHECK(app->head().items.size() == 0);
    CHECK(app->head().takes.size() == 0);
    CHECK(app->head().media.size() == 0);
    CHECK(app->head().tracks.contains(id(track)));
    CHECK(mediaFiles() == files);  // a redo, or another branch, still needs them
    if (saveUndone) reopen();

    run("history.redo");
    CHECK(facts(it) == written1);
    checkAudio(first);
    run("history.redo");
    CHECK(facts(it) == written2);
    CHECK(item(it).takes == std::vector<model::Id>{id(first), id(second)});
    checkAudio(first);
    checkAudio(second);
    CHECK(mediaFiles() == files);
}

TEST_CASE_FIXTURE(MusicRig,
                  "music history: a new take keeps the item's settings and every earlier take") {
    auto written = write(addTrack("Bell"), kBell);
    const std::string it = written["item"].asString(), first = written["take"].asString();
    auto settings = json::parse(R"({"position":2,"length":3,"gain_db":-3,"mute":true,"loop":true,
                                    "fade_in":0.1,"fade_out":0.2,"name":"Kept bell"})")
                        .value();
    settings["item"] = it;
    run("item.set", settings);
    auto expected = item(it);
    REQUIRE(expected.gainDb == doctest::Approx(-3.0));
    const auto firstTake = takeJson(first);

    const std::string second = regenerate(it, "Ring", 0.3, 3)["take"].asString();
    expected.takes.push_back(id(second));
    expected.activeTake = id(second);
    CHECK(item(it) == expected);
    CHECK(takeJson(first) == firstTake);
    CHECK(recipe(second).source == recipe(first).source);
    CHECK(recipe(second).seed == 3);
    CHECK(controlValue(recipe(second), "Ring") == doctest::Approx(0.3));

    // Back to the first take, and on from it: its own code and values answer.
    const auto secondTake = takeJson(second);
    run("take.activate", json::Value::object({{"item", it}, {"take", first}}));
    auto got = run("music.get", json::Value::object({{"item", it}}));
    CHECK(got["take"].asString() == first);
    CHECK(got["recipe"]["seed"].asInt() == 2);
    CHECK(got["recipe"]["source"].asString() == kBell);
    const std::string third = regenerate(it, "Ring", 0.6, 7)["take"].asString();
    expected.takes.push_back(id(third));
    expected.activeTake = id(third);
    CHECK(item(it) == expected);
    CHECK(takeJson(first) == firstTake);
    CHECK(takeJson(second) == secondTake);
    for (const auto& each : {first, second, third}) checkAudio(each);
}

TEST_CASE_FIXTURE(MusicRig, "music history: a hand edit marks a MIDI take and survives a new one") {
    auto written = write(addTrack("Keys"), kNote, "Phrase");
    const std::string it = written["item"].asString(), first = written["take"].asString();
    CHECK(written["kind"].asString() == "midi");
    CHECK_FALSE(modified(it));
    const auto generated = notes(first);
    REQUIRE(generated.notes.size() == 1);
    CHECK(generated.notes[0].pitch == 60);
    CHECK(generated.notes[0].velocity == 90);
    const auto made = recipe(first);

    auto edit = json::Value::object({{"item", it}});
    std::string command;
    SUBCASE("midi.write") {
        command = "midi.write";
        edit["notation"] = "voice v; 1: C4:q D4:q E4:q F4:q";
    }
    SUBCASE("midi.edit") {
        command = "midi.edit";
        edit["ops"] = json::parse(R"([{"op":"add","pitch":67,"start":2,"length":1}])").value();
    }
    run(command, edit);
    const auto byHand = notes(first);
    CHECK_FALSE(byHand == generated);
    CHECK(modified(it));
    CHECK(recipe(first) == made);  // a record of the generated performance, not of the edit
    run("history.undo");
    CHECK_FALSE(modified(it));
    CHECK(notes(first) == generated);
    run("history.redo");
    CHECK(modified(it));
    const auto edited = facts(it), editedTake = takeJson(first);

    const std::string second =
        run("music.write", json::Value::object({{"item", it}, {"seed", 5}}))["take"].asString();
    REQUIRE(second != first);
    CHECK_FALSE(modified(it));
    CHECK(notes(second) == generated);
    CHECK(item(it).takes == std::vector<model::Id>{id(first), id(second)});
    CHECK(takeJson(first) == editedTake);
    CHECK(notes(first) == byHand);

    const auto song = root.path / "song" / "song.json";
    save(song);
    open(song);
    CHECK_FALSE(modified(it));
    CHECK(notes(first) == byHand);
    run("take.activate", json::Value::object({{"item", it}, {"take", first}}));
    CHECK(facts(it) == edited);
}

TEST_CASE_FIXTURE(MusicRig, "music history: a merge renumbers objects and leaves the code alone") {
    // Both sides start at tr_1, it_1 and tk_1, so the branch's are renumbered on main. The
    // control and the take are named exactly "tr_1": no text may follow the renumbering.
    const char* source = R"lua(-- tr_1 it_1 tk_1 md_1
local ring = knob("tr_1", .1, .05, 1)
play(sine(pitch) * decay(ring), 0, "A4", 1))lua";
    createBranch("agent/bell");
    const auto track = addTrack("Bell");
    REQUIRE(track == "tr_1");
    auto written = write(track, source, "tr_1");
    const std::string it = written["item"].asString(), first = written["take"].asString();
    const std::string second = regenerate(it, "tr_1", 0.3, 3)["take"].asString();
    const auto onBranch = facts(it);
    const auto firstRecipe = recipe(first), secondRecipe = recipe(second);

    switchBranch("main");
    CHECK(app->head().items.size() == 0);
    const auto lead = addTrack("Lead");
    REQUIRE(lead == track);
    const std::string leadItem = write(lead, kNote, "Phrase")["item"].asString();
    REQUIRE(leadItem == it);
    const auto leadFacts = facts(leadItem);

    SUBCASE("live, in the scratch folder") {}
    SUBCASE("after the first save moved the media") { save(root.path / "song" / "song.json"); }
    SUBCASE("after the first save and a reopen") {
        save(root.path / "song" / "song.json");
        open(root.path / "song" / "song.json");
    }
    SUBCASE("after a save as, without the first folder") {
        save(root.path / "one" / "song.json");
        save(root.path / "two" / "song.json");
        fs::remove_all(root.path / "one");
        open(root.path / "two" / "song.json");
    }
    const auto files = mediaFiles();
    REQUIRE(files.size() == 2);

    const auto merged = replayMerge("agent/bell");
    const auto newTrack = mapped(merged, track), newItem = mapped(merged, it);
    const auto newFirst = mapped(merged, first), newSecond = mapped(merged, second);
    REQUIRE(newTrack != track);
    REQUIRE(newItem != it);
    REQUIRE(newFirst != first);
    CHECK(facts(leadItem) == leadFacts);
    CHECK(item(newItem).track == id(newTrack));
    CHECK(item(newItem).takes == std::vector<model::Id>{id(newFirst), id(newSecond)});
    CHECK(item(newItem).activeTake == id(newSecond));
    CHECK(recipe(newFirst) == firstRecipe);
    CHECK(recipe(newSecond) == secondRecipe);
    CHECK(recipe(newSecond).source == source);
    CHECK(controlValue(recipe(newSecond), "tr_1") == doctest::Approx(0.3));
    CHECK(take(newFirst).name == "tr_1");
    auto got = run("music.get", json::Value::object({{"item", newItem}}));
    CHECK(got["track"].asString() == newTrack);
    CHECK(got["take"].asString() == newSecond);
    CHECK_FALSE(got["modified"].asBool());
    checkAudio(newFirst);
    checkAudio(newSecond);
    CHECK(mediaFiles() == files);  // replay attaches what was rendered, it renders nothing

    // The replayed steps are ordinary ones, and the branch is as it was.
    run("history.undo");
    CHECK(item(newItem).activeTake == id(newFirst));
    run("history.redo");
    CHECK(item(newItem).activeTake == id(newSecond));
    switchBranch("agent/bell");
    CHECK(facts(it) == onBranch);
}

TEST_CASE_FIXTURE(MusicRig,
                  "music history: a larger-profile take replays in a merge with its profile") {
    const auto wait = [&](const json::Value& job) {
        auto done = run("job.wait", job);
        REQUIRE_MESSAGE(done["status"] == "done", json::writeCompact(done));
        return done["result"];
    };
    createBranch("agent/long");
    const auto track = addTrack("Drone");
    // 3,000,000 loop steps: past Interactive's 2 million Lua instructions.
    auto busy = wait(
        run("music.write",
            json::Value::object(
                {{"track", track},
                 {"source",
                  "local n=0 for i=1,3000000 do n=n+i end play(sine(pitch)*decay(.2),0,'A4',1)"},
                 {"length", 4},
                 {"position", 0},
                 {"job", true},
                 {"profile", "background"}})));
    // 260 s at 120 BPM and 48 kHz: past the 12,000,000 frames of an interactive take.
    auto longer = wait(
        run("music.write", json::Value::object({{"track", track},
                                                {"source", "play(sine(pitch)*decay(.2),0,'A4',1)"},
                                                {"length", 520},
                                                {"position", 8},
                                                {"job", true},
                                                {"profile", "extended"}})));
    const std::string busyTake = busy["take"].asString(), longTake = longer["take"].asString();
    CHECK(recipe(busyTake).profile == "background");
    CHECK(recipe(longTake).profile == "extended");
    REQUIRE(take(longTake).source);
    CHECK(app->head().media.find(*take(longTake).source)->frames == 12480000);
    const auto busyFacts = facts(busy["item"].asString());
    const auto busyRecipe = recipe(busyTake);

    switchBranch("main");
    // Main's own take holds the branch's first IDs, so the replay renumbers them.
    write(addTrack("Lead"), kNote, "Phrase");
    const auto merged = replayMerge("agent/long");
    const auto newBusy = mapped(merged, busyTake), newLong = mapped(merged, longTake);
    REQUIRE(newLong != longTake);
    CHECK(recipe(newBusy) == busyRecipe);
    CHECK(recipe(newBusy).profile == "background");
    CHECK(recipe(newLong).profile == "extended");
    checkAudio(newLong);
    auto got = run("music.get",
                   json::Value::object({{"item", mapped(merged, longer["item"].asString())}}));
    CHECK(got["recipe"]["profile"] == "extended");
    CHECK_FALSE(got["modified"].asBool());
    run("history.undo");
    run("history.redo");
    checkAudio(newLong);
    switchBranch("agent/long");
    CHECK(facts(busy["item"].asString()) == busyFacts);
}

TEST_CASE_FIXTURE(MusicRig,
                  "music history: a new take merges with a move or detached earlier take") {
    write(addTrack("Bell"), kBell);
    const auto secondTrack = addTrack("Other");
    createBranch("variation");
    const auto next = regenerate("it_1", "Ring", .55, 3)["take"].asString();
    const auto expected = recipe(next);
    switchBranch("main");
    SUBCASE("move") {
        run("item.move",
            json::Value::object({{"item", "it_1"}, {"track", secondTrack}, {"position", 2}}));
    }
    SUBCASE("detach") { run("music.detach", R"({"item":"it_1"})"); }
    auto track = item("it_1").track;
    auto old = takeJson("tk_1");
    replayMerge("variation");
    CHECK(item("it_1").track == track);
    CHECK(takeJson("tk_1") == old);
    CHECK(recipe(item("it_1").activeTake->str()) == expected);
}

TEST_CASE_FIXTURE(MusicRig, "music history: a hand edit between two takes replays in a merge") {
    createBranch("agent/keys");
    auto written = write(addTrack("Keys"), kNote, "Phrase");
    const std::string it = written["item"].asString(), first = written["take"].asString();
    run("midi.write",
        json::Value::object({{"item", it}, {"notation", "voice v; 1: C4:q D4:q E4:q F4:q"}}));
    const std::string second =
        run("music.write", json::Value::object({{"item", it}, {"seed", 5}}))["take"].asString();
    const auto byHand = notes(first), generated = notes(second);
    const auto firstRecipe = recipe(first), secondRecipe = recipe(second);
    switchBranch("main");
    write(addTrack("Lead"), kNote, "Lead");

    const auto merged = replayMerge("agent/keys");
    const auto newItem = mapped(merged, it);
    const auto newFirst = mapped(merged, first), newSecond = mapped(merged, second);
    REQUIRE(newItem != it);
    CHECK(item(newItem).activeTake == id(newSecond));
    CHECK_FALSE(modified(newItem));
    CHECK(notes(newFirst) == byHand);
    CHECK(notes(newSecond) == generated);
    CHECK(recipe(newFirst) == firstRecipe);
    CHECK(recipe(newSecond) == secondRecipe);
    run("take.activate", json::Value::object({{"item", newItem}, {"take", newFirst}}));
    CHECK(modified(newItem));
}

TEST_CASE_FIXTURE(MusicRig, "music history: detaching a take replays, undoes and saves") {
    auto written = write(addTrack("Bell"), kBell);
    const std::string it = written["item"].asString(), first = written["take"].asString();
    const std::string second = regenerate(it, "Ring", 0.3, 3)["take"].asString();
    const auto attached = facts(it), firstTake = takeJson(first);
    const auto itemBefore = item(it);
    auto plain = take(second);
    plain.music.reset();
    const auto detached = json::writeCompact(model::toJson(plain));
    const auto file = checkAudio(second);

    auto isDetached = [&] {
        checkMissing(it);
        CHECK(takeJson(second) == detached);  // the same source and settings: the same sound
        CHECK(item(it) == itemBefore);
        CHECK(takeJson(first) == firstTake);  // only the active take's recipe goes
    };
    createBranch("agent/detach");
    run("music.detach", json::Value::object({{"item", it}}));
    isDetached();
    CHECK(checkAudio(second) == file);
    run("history.undo");
    CHECK(facts(it) == attached);
    run("history.redo");
    isDetached();

    switchBranch("main");
    CHECK(facts(it) == attached);
    addTrack("Lead");  // main moves on
    replayMerge("agent/detach");
    isDetached();
    run("history.undo");
    CHECK(facts(it) == attached);
    run("history.redo");

    const auto song = root.path / "song" / "song.json";
    save(song);
    open(song);
    isDetached();
    checkAudio(second);
    run("take.activate", json::Value::object({{"item", it}, {"take", first}}));
    CHECK(run("music.get", json::Value::object({{"item", it}}))["take"].asString() == first);
}

TEST_CASE_FIXTURE(MusicRig,
                  "music history: a new take of a copied item leaves the original alone") {
    bool onMidi = false;
    SUBCASE("audio") {}
    SUBCASE("MIDI") { onMidi = true; }
    const char* source = onMidi ? R"lua(local key = control("Key", 60, 48, 72)
note(0, math.floor(key), 1, 90))lua"
                                : kBell;
    auto written = write(addTrack("Music"), source);
    const std::string it = written["item"].asString(), original = written["take"].asString();
    const auto before = facts(it), takeBefore = takeJson(original);
    const auto itemBefore = item(it);
    midi::Sequence notesBefore;
    if (onMidi) notesBefore = notes(original);

    const std::string copy =
        run("item.duplicate", json::Value::object({{"item", it}}))["id"].asString();
    REQUIRE(copy != it);
    REQUIRE(item(copy).activeTake.has_value());
    const std::string copied = item(copy).activeTake->str();
    REQUIRE(copied != original);
    CHECK(recipe(copied) == recipe(original));
    CHECK_FALSE(modified(copy));
    auto originalIntact = [&] {
        CHECK(facts(it) == before);
        CHECK(item(it) == itemBefore);
        CHECK(takeJson(original) == takeBefore);
        if (onMidi)
            CHECK(notes(original) == notesBefore);
        else
            checkAudio(original);
    };

    if (onMidi) {  // a hand edit of the copy is the copy's alone too
        run("midi.write",
            json::Value::object({{"item", copy}, {"notation", "voice v; 1: C4:h D4:h"}}));
        CHECK(modified(copy));
        originalIntact();
    }
    const std::string fresh =
        regenerate(copy, onMidi ? "Key" : "Ring", onMidi ? 67 : 0.3, 3)["take"].asString();
    CHECK(item(copy).takes == std::vector<model::Id>{id(copied), id(fresh)});
    CHECK(recipe(fresh).outputHash != recipe(original).outputHash);
    if (onMidi) {
        REQUIRE(notes(fresh).notes.size() == 1);
        CHECK(notes(fresh).notes[0].pitch == 67);
    } else {
        CHECK(checkAudio(fresh) != checkAudio(original));
    }
    originalIntact();

    const auto song = root.path / "song" / "song.json";
    save(song);
    open(song);
    originalIntact();
    CHECK(item(copy).activeTake == id(fresh));
}

TEST_CASE_FIXTURE(MusicRig,
                  "music history: media beside the project file remains available to a score") {
    auto bell = write(addTrack("Source"), kBell);
    auto made = run("music.write", json::Value::object({{"new_track", true},
                                                        {"input", bell["item"]},
                                                        {"source", "emit(sample(t*.7),0,2)"}}));
    const auto path = root.path / "song.json";
    save(path);
    auto source = app->head().media.find(id(bell["source"].asString()));
    REQUIRE(source);
    auto file = fs::path(source->path).filename();
    fs::rename(app->mediaDir() / file, root.path / file);
    open(path);
    auto check = run("music.check", json::Value::object({{"item", made["item"]}}));
    CHECK(check["input"]["frames"].asInt() == 96000);
}

TEST_CASE_FIXTURE(MusicRig,
                  "music history: a bound sample survives paste from another version and Save As") {
    const auto track = addTrack("Source");
    const auto original = app->head().version;
    auto bell = write(track, kBell);
    auto made = run("music.write", json::Value::object({{"track", track},
                                                        {"input", bell["item"]},
                                                        {"source", "emit(sample(t*.7),0,2)"}}));
    const auto copied = app->head().version;
    auto expected = run("music.get", json::Value::object({{"item", made["item"]}}))["recipe"];
    run("history.undo");
    run("history.undo");
    CHECK(app->head().version == original);
    CHECK(app->head().media.empty());
    auto refs = json::Value::array();
    refs.push_back(
        json::Value::object({{"item", made["item"]}, {"track", track}, {"position", 4}}));
    auto pasted =
        run("item.paste",
            json::Value::object({{"version", static_cast<std::int64_t>(copied)}, {"items", refs}}));
    auto itemArgs = json::Value::object({{"item", pasted["items"].at(0)}});
    REQUIRE(app->head().media.size() == 2);
    const auto path = root.path / "first" / "song.json";
    fs::create_directories(path.parent_path());
    save(path);
    const auto elsewhere = root.path / "second" / "song.json";
    fs::create_directories(elsewhere.parent_path());
    save(elsewhere);
    fs::remove_all(path.parent_path());
    open(elsewhere);
    run("music.write", itemArgs);
    CHECK(run("music.get", itemArgs)["recipe"]["output_hash"] == expected["output_hash"]);
    // Undo went back before the origin was created. The pasted range
    // survives intact without naming an item outside the shared history.
    REQUIRE(expected["input"].find("item"));
    expected["input"].asObject().erase("item");
    CHECK(run("music.get", itemArgs)["recipe"]["input"] == expected["input"]);
}

TEST_CASE_FIXTURE(MusicRig,
                  "music history: merging an answer remaps its origin but never its samples") {
    createBranch("duet");
    const auto track = addTrack("Voice");
    auto phrase = write(track, kBell);
    auto answer =
        run("music.write", json::Value::object({{"new_track", true},
                                                {"source", "-- it_1\nemit(sample(t*.71),0,2)"},
                                                {"input", phrase["item"]}}));
    auto query = json::Value::object({{"item", answer["item"]}});
    const auto saved = run("music.get", query);
    switchBranch("main");
    auto rival = write(addTrack("Other"), kNote);
    REQUIRE(rival["item"] == phrase["item"]);
    const auto path = root.path / "song" / "song.json";
    save(path);
    open(path);
    const auto merged = replayMerge("duet");
    auto origin = mapped(merged, phrase["item"].asString());
    REQUIRE(origin != rival["item"].asString());
    query["item"] = mapped(merged, answer["item"].asString());
    auto updated = run("music.get", query);
    CHECK(updated["input"]["item"] == origin);
    CHECK(updated["input"]["status"] == "current");
    CHECK(updated["input"]["range_hash"] == *saved.find("input")->find("range_hash"));
    auto expected = *saved.find("recipe");
    expected["input"]["item"] = origin;
    CHECK(updated["recipe"] == expected);
    auto list = run("music.list", json::Value::object({{"input", origin}}));
    REQUIRE(list["scores"].size() == 1);
    CHECK(*list["scores"].at(0).find("item") == query["item"]);
    CHECK(run("music.list", json::Value::object({{"input", rival["item"]}}))["scores"].size() == 0);
    save(path);
    open(path);
    CHECK(run("music.get", query)["input"] == updated["input"]);
}

TEST_CASE_FIXTURE(HeadlessRig,
                  "music history: a headless project's branch merges after its first save") {
    // Such a project names its audio by absolute path and the first save does not move it, so
    // the recorded step names a file outside the saved project's media folder.
    createBranch("agent/bell");
    auto written = write(addTrack("Bell"), kBell);
    const std::string it = written["item"].asString(), made = written["take"].asString();
    const auto expected = recipe(made);
    switchBranch("main");
    addTrack("Lead");
    bool saved = false;
    SUBCASE("unsaved") {}
    SUBCASE("saved in another folder and reopened") { saved = true; }
    if (saved) {
        save(root.path / "song" / "song.json");
        open(root.path / "song" / "song.json");
    }

    const auto merged = replayMerge("agent/bell");
    const auto newTake = mapped(merged, made);
    CHECK(item(mapped(merged, it)).activeTake == id(newTake));
    CHECK(recipe(newTake) == expected);
    const auto source = take(newTake).source;
    REQUIRE(source.has_value());
    const auto* media = app->head().media.find(*source);
    REQUIRE(media);
    fs::path file = media->path;
    if (file.is_relative()) file = app->mediaDir() / file;
    REQUIRE_MESSAGE(fs::is_regular_file(file), file.string());
    CHECK(requireValue(sha256File(file)) == expected.outputHash);
}
