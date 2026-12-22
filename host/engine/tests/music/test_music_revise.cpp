// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// music.revise makes one change across several saved scores. Either all of them move, in one
// undo step, or the project and its media folder stay exactly as they were.
#include <filesystem>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "music/music_fixture.h"
#include "music/music_jobs.h"
#include "supple/base/files.h"
#include "supple/base/sha256.h"

namespace {
using namespace supple;
using namespace music_fixture;
namespace fs = std::filesystem;
using Ids = std::vector<std::string>;
using Notes = std::vector<std::pair<int, int>>;  // pitch, velocity

constexpr const char* kTone = R"lua(local tone = control("Tone", .4, .1, 1)
play(sine(pitch) * decay(tone), 0, "A4", 1))lua";
// Both kinds of take declare Level, so one control value can reach the two of them.
constexpr const char* kStrike = R"lua(local level = control("Level", .5, 0, 1)
play(sine(pitch) * decay(.1), 0, "A4", 1, level))lua";
constexpr const char* kKeys = R"lua(local level = control("Level", .5, 0, 1)
for i = 0, 2 do note(i, 60 + i, 1, math.floor(level * 100)) end)lua";

Value j(const char* text) { return requireValue(json::parse(text)); }

struct ReviseRig : Rig {
    using Rig::Rig;

    // Named apart from call and run: a JSON literal would convert to either argument type.
    Result<Value> send(const std::string& command, const Value& args) {
        return bus->execute({command, args, origin});
    }
    Value ask(const std::string& command, const Value& args) {
        INFO(command);
        return requireValue(send(command, args));
    }

    // --- scores -----------------------------------------------------------------------------
    std::string write(const char* source, double position, double length = 2,
                      const char* controls = "{}") {
        return ask("music.write", Value::object({{"track", "tr_1"},
                                                 {"position", position},
                                                 {"length", length},
                                                 {"source", source},
                                                 {"controls", j(controls)}}))["item"]
            .asString();
    }
    void edit(const std::string& item, const char* ops) {
        ask("midi.edit", Value::object({{"item", item}, {"ops", j(ops)}}));
    }
    static Value ref(const std::string& target) {
        return Value::object({{target.starts_with("ai_") ? "automation_item" : "item", target}});
    }
    Value get(const std::string& target) { return ask("music.get", ref(target)); }
    std::vector<Value> read(const Ids& targets) {
        std::vector<Value> out;
        for (const auto& target : targets) out.push_back(get(target));
        return out;
    }

    // --- revisions --------------------------------------------------------------------------
    // Every guard comes from music.list, as a caller revising a whole song would read them.
    Value request(const Ids& targets, bool refresh = false) {
        auto listed = run("music.list");
        auto scores = Value::array();
        for (const auto& target : targets) {
            auto guarded = ref(target);
            for (auto& row : listed["scores"].asArray()) {
                const auto* name = row.find(guarded.asObject().begin()->key);
                if (!name || name->asString() != target) continue;
                guarded["expect_hash"] = row["recipe_hash"];
                if (const auto* midi = row.find("midi_hash")) guarded["expect_midi_hash"] = *midi;
                if (refresh) guarded["expect_part_hash"] = row["part"]["current_hash"];
            }
            REQUIRE_MESSAGE(guarded.find("expect_hash"), target);
            scores.push_back(std::move(guarded));
        }
        auto args = Value::object({{"scores", std::move(scores)}});
        if (refresh) args["refresh_part"] = true;
        return args;
    }
    Value patch(const Ids& targets, const char* before, const char* after) {
        auto args = request(targets);
        args["patch"] = Value::array();
        args["patch"].push_back(Value::object({{"old", before}, {"new", after}}));
        return args;
    }
    Value level(const Ids& targets, double value) {
        auto args = request(targets);
        args["controls"] = Value::object({{"Level", value}});
        return args;
    }
    // A dry run is the default, and never changes anything.
    Value dry(const Value& args) {
        const auto version = app->head().version;
        const auto files = media();
        auto result = ask("music.revise", args);
        CHECK(app->head().version == version);
        CHECK(media() == files);
        CHECK(result["written"] == 0);
        CHECK_FALSE(result.find("version"));
        CHECK(result["scores"].size() == args.find("scores")->size());
        return result;
    }
    static Value writing(Value args) {
        args["dry_run"] = false;
        return args;
    }
    Value revise(const Value& args) {
        auto result = ask("music.revise", writing(args));
        CHECK(result["ready"] == true);
        CHECK(result["version"] == app->head().version);
        CHECK(result["written"].asInt() == static_cast<std::int64_t>(args.find("scores")->size()));
        return result;
    }
    // Refused at this row, with nothing moved and no file left behind.
    Error refused(const Value& args, int index) {
        const auto version = app->head().version;
        const auto files = media();
        auto error = requireError(send("music.revise", writing(args)));
        INFO(error.path);
        CHECK(error.path.find("/scores/" + std::to_string(index)) != std::string::npos);
        CHECK(app->head().version == version);
        CHECK(media() == files);
        return error;
    }

    // --- what the project holds -------------------------------------------------------------
    static model::Id id(const std::string& text) {
        const auto parsed = model::Id::parse(text);
        REQUIRE_MESSAGE(parsed.has_value(), text);
        return *parsed;
    }
    Notes notes(const std::string& item) const {
        const auto& song = app->head();
        const auto* found = song.items.find(id(item));
        REQUIRE(found);
        REQUIRE(found->activeTake.has_value());
        const auto source = song.takes.find(*found->activeTake)->source;
        REQUIRE(source.has_value());
        const auto* midi = song.midi.find(*source);
        REQUIRE(midi);
        Notes out;
        for (const auto& n : midi->sequence.notes) out.emplace_back(n.pitch, n.velocity);
        return out;
    }
    std::vector<double> levels(const std::string& drawing) const {
        const auto* found = app->head().autoItems.find(id(drawing));
        REQUIRE(found);
        std::vector<double> out;
        for (const auto& p : found->points) out.push_back(p.value);
        return out;
    }
    std::set<std::string> media() const {
        std::set<std::string> out;
        std::error_code ec;
        for (fs::recursive_directory_iterator it(app->mediaDir(), ec), end; !ec && it != end;
             it.increment(ec))
            if (it->is_regular_file())
                out.insert(it->path().lexically_relative(app->mediaDir()).generic_string());
        return out;
    }
};

double control(const Value& row, const char* when, const char* name) {
    const auto* values = row.find(when);
    REQUIRE_MESSAGE(values, when);
    const auto* value = values->find(name);
    REQUIRE_MESSAGE(value, name);
    return value->asDouble();
}

TEST_CASE_FIXTURE(
    ReviseRig, "music revise: a new default moves the sections a player left alone, in one step") {
    const auto verse = write(kTone, 0), chorus = write(kTone, 4);
    const auto bridge = write(kTone, 8, 2, R"({"Tone":0.8})");
    const Ids song{chorus, bridge, verse};  // answered in this order, not the timeline's
    const auto before = read(song);
    const auto args = patch(song, ".4, .1", ".6, .1");

    bool reopened = false;
    SUBCASE("live") {}
    SUBCASE("saved and reopened before the undo and the redo") { reopened = true; }
    const auto reopen = [&] {
        if (!reopened) return;
        const auto path = (dir.path / "song" / "song.json").string();
        ask("project.save", Value::object({{"path", path}, {"history", true}}));
        CHECK_FALSE(ask("project.open", Value::object({{"path", path}})).find("warnings"));
    };

    auto planned = dry(args);
    CHECK(planned["ready"] == true);
    auto background = args;
    background["job"] = true;
    auto waited = ask("job.wait", ask("music.revise", background));
    REQUIRE(waited["status"] == "done");
    CHECK(waited["result"] == planned);
    CHECK(read(song) == before);

    auto made = revise(args);
    REQUIRE(made["scores"].size() == song.size());
    const auto after = read(song);
    for (std::size_t i = 0; i < song.size(); ++i) {
        CAPTURE(song[i]);
        const bool adjusted = song[i] == bridge;
        const auto &plan = planned["scores"].at(i), &row = made["scores"].at(i);
        for (const auto* shown : {&plan, &row}) {
            REQUIRE(shown->find("item"));
            CHECK(*shown->find("item") == song[i]);
            CHECK(*shown->find("kind") == "audio");
            CHECK(control(*shown, "before", "Tone") == (adjusted ? .8 : .4));
            CHECK(control(*shown, "after", "Tone") == (adjusted ? .8 : .6));
        }
        REQUIRE(row.find("take"));
        REQUIRE(row.find("recipe_hash"));
        auto was = before[i], now = after[i];
        CHECK(*row.find("take") == now["take"]);
        CHECK(*row.find("recipe_hash") == now["recipe_hash"]);
        CHECK(now["take"] != was["take"]);
        CHECK(now["position"] == was["position"]);
        CHECK(now["recipe"]["source"].asString().find(".6, .1") != std::string::npos);
        // The bridge has the new text and sounds exactly as it did.
        CHECK((now["recipe"]["output_hash"] == was["recipe"]["output_hash"]) == adjusted);
    }

    reopen();
    run("history.undo");
    CHECK(read(song) == before);
    reopen();
    run("history.redo");
    CHECK(read(song) == after);
}

TEST_CASE_FIXTURE(ReviseRig, "music revise: every score that cannot take the patch is reported") {
    const auto plain = write(kTone, 0);
    const auto adjusted = write(kTone, 4, 2, R"({"Tone":0.8})");  // outside the new range
    const auto other = write("play(sine(pitch), 0, 'A4', 1)", 8);
    const auto fragile = write(R"lua(local tone = control("Tone", .4, .1, 1)
assert(tone < .45)
play(sine(pitch) * decay(tone), 0, "A4", 1))lua",
                               12);
    const Ids song{plain, adjusted, other, fragile};
    const auto before = read(song);
    const auto args = patch(song, ".4, .1, 1", ".5, .1, .7");

    auto planned = dry(args);
    CHECK(planned["ready"] == false);
    REQUIRE(planned["scores"].size() == song.size());
    const auto& first = planned["scores"].at(0);
    CHECK_FALSE(first.find("error"));
    CHECK(control(first, "after", "Tone") == .5);
    for (std::size_t i = 1; i < song.size(); ++i) {
        CAPTURE(song[i]);
        const auto& row = planned["scores"].at(i);
        REQUIRE(row.find("item"));
        CHECK(*row.find("item") == song[i]);
        const auto* error = row.find("error");
        REQUIRE(error);
        for (const char* key : {"code", "message", "path", "hint"})
            CHECK_MESSAGE(error->find(key), key);
        CHECK_FALSE(error->find("code")->asString().empty());
    }
    CHECK(*planned["scores"].at(2).find("error")->find("code") == "music.patch");

    refused(args, 1);
    CHECK(read(song) == before);
    // The one that was ready can go alone.
    revise(patch({plain}, ".4, .1, 1", ".5, .1, .7"));
    CHECK(get(plain) != before[0]);
    CHECK(get(adjusted) == before[1]);
}

TEST_CASE_FIXTURE(ReviseRig, "music revise: an old guard on one score holds back all of them") {
    const auto strike = write(kStrike, 0), keys = write(kKeys, 4, 4);
    const auto args = level({strike, keys}, .75);
    SUBCASE("the recipe") {
        ask("music.write",
            Value::object({{"item", keys}, {"controls", Value::object({{"Level", .25}})}}));
    }
    SUBCASE("the notes") { edit(keys, R"([{"op":"velocity","notes":[0],"velocity":33}])"); }
    const auto before = read({strike, keys});
    auto planned = dry(args);
    CHECK(planned["ready"] == false);
    CHECK_FALSE(planned["scores"].at(0).find("error"));
    const auto* error = planned["scores"].at(1).find("error");
    REQUIRE(error);
    CHECK(*error->find("code") == "music.stale");
    CHECK(refused(args, 1).code == "music.stale");
    CHECK(read({strike, keys}) == before);
}

TEST_CASE_FIXTURE(ReviseRig, "music revise: piano-roll edits are carried without being asked for") {
    const auto strike = write(kStrike, 0), keys = write(kKeys, 4, 4);
    const auto first = get(keys)["take"];
    edit(keys, R"([{"op":"velocity","notes":[2],"velocity":40},
                   {"op":"add","pitch":84,"start":3.5,"length":0.5,"velocity":100}])");
    const Notes byHand{{60, 50}, {61, 50}, {62, 40}, {84, 100}};
    REQUIRE(notes(keys) == byHand);

    auto unguarded = level({strike, keys}, .75);
    unguarded["scores"].asArray()[1].asObject().erase("expect_midi_hash");
    refused(unguarded, 1);

    const auto args = level({strike, keys}, .75);
    auto planned = dry(args);
    CHECK(planned["ready"] == true);
    CHECK(*planned["scores"].at(1).find("kind") == "midi");
    CHECK(notes(keys) == byHand);
    revise(args);
    CHECK(notes(keys) == Notes{{60, 75}, {61, 75}, {62, 40}, {84, 100}});
    CHECK(get(keys)["modified"] == true);
    ask("take.activate", Value::object({{"item", keys}, {"take", first}}));
    CHECK(notes(keys) == byHand);
}

TEST_CASE_FIXTURE(ReviseRig, "music revise: an edit that cannot be carried stops the revision") {
    const auto verse = write(kKeys, 0, 4), chorus = write(kKeys, 4, 4);
    edit(chorus, R"([{"op":"remove","notes":[0]}])");
    const auto before = read({verse, chorus});
    const auto args = patch({verse, chorus}, "60 + i", "62 + i");  // the removed note moves
    auto planned = dry(args);
    CHECK(planned["ready"] == false);
    CHECK_FALSE(planned["scores"].at(0).find("error"));
    const auto* error = planned["scores"].at(1).find("error");
    REQUIRE(error);
    CHECK(*error->find("code") == "music.edits.conflict");
    CHECK(refused(args, 1).code == "music.edits.conflict");
    CHECK(read({verse, chorus}) == before);
}

TEST_CASE_FIXTURE(ReviseRig,
                  "music revise: a singer and a fader follow the same edited part in one step") {
    using Levels = std::vector<double>;
    const auto part = run("item.add", R"({"track":"tr_1","position":4,
                            "notation":"voice v; 1: C4:q D4:q E4:q F4:q"})")["item"]
                          .asString();
    auto sung =
        ask("music.write", Value::object({{"new_track", true},
                                          {"part", part},
                                          {"source", "play(sine(pitch) * decay(.1), part())"}}));
    const auto singer = sung["item"].asString();
    auto lane = j(R"({"param":"volume","points":[{"beat":0,"value":-3}]})");
    lane["track"] = sung["track"];
    const auto fader =
        ask("music.automate",
            Value::object(
                {{"env", run("env.add", json::writeCompact(lane))["env"]},
                 {"part", part},
                 {"source", "for _, n in ipairs(part()) do curve(n.beat, (n.key - 72) * .5) end"}}))
            ["automation_item"]
                .asString();
    const Ids both{singer, fader};
    REQUIRE(levels(fader) == Levels{-6, -5, -4, -3.5});

    edit(part, R"([{"op":"move","notes":[0],"semitones":-2}])");
    const auto before = read(both);
    for (auto score : before) REQUIRE(score["part"]["status"] == "changed");
    const auto args = request(both, true);
    auto planned = dry(args);
    CHECK(planned["ready"] == true);
    CHECK(read(both) == before);

    SUBCASE("then written") {
        auto made = revise(args);
        const auto &take = made["scores"].at(0), &drawing = made["scores"].at(1);
        CHECK(*take.find("item") == singer);
        CHECK(take.find("take"));
        CHECK(*drawing.find("automation_item") == fader);
        CHECK(*drawing.find("kind") == "automation");
        CHECK_FALSE(drawing.find("take"));
        const auto after = read(both);
        for (std::size_t i = 0; i < both.size(); ++i) {
            CAPTURE(both[i]);
            auto score = after[i], was = before[i];
            CHECK(score["part"]["status"] == "current");
            CHECK(score["part"]["hash"] == *args.find("scores")->at(i).find("expect_part_hash"));
            CHECK(score["recipe"]["source"] == was["recipe"]["source"]);
            CHECK(score["recipe"]["output_hash"] != was["recipe"]["output_hash"]);
            CHECK(score["recipe_hash"] == *made["scores"].at(i).find("recipe_hash"));
        }
        CHECK(levels(fader) == Levels{-7, -5, -4, -3.5});
        run("history.undo");
        CHECK(read(both) == before);
        run("history.redo");
        CHECK(read(both) == after);
    }
    SUBCASE("then the part moves again") {
        edit(part, R"([{"op":"move","notes":[1],"semitones":1}])");
        CHECK(refused(args, 0).code == "music.stale");
        CHECK(levels(fader) == Levels{-6, -5, -4, -3.5});
    }
}

TEST_CASE("music revise: a finished job publishes every score or none") {
    for (const std::string change : {"mixer", "cancel", "notes", "tempo", "envelope"}) {
        CAPTURE(change);
        music_fixture::PendingJobs queued;
        ReviseRig r(queued.options());
        music_fixture::PendingJobs::Hold hold{queued};
        const auto strike = r.write(kStrike, 0), keys = r.write(kKeys, 4, 4);
        const auto before = r.read({strike, keys});
        const auto files = r.media();
        auto args = ReviseRig::writing(r.level({strike, keys}, .75));
        args["job"] = true;
        const auto job = r.ask("music.revise", args)["job"].asString();
        hold.finish();
        if (change == "mixer") r.run("track.set", R"({"track":"tr_1","volume_db":-6})");
        if (change == "cancel") REQUIRE(r.bus->jobs().cancel(job));
        if (change == "envelope")
            r.run("env.add",
                  R"({"take":"tk_1","param":"volume","points":[{"beat":0,"value":-30}]})");
        // The last score goes stale, after the first could have been attached.
        if (change == "notes") r.edit(keys, R"([{"op":"velocity","notes":[0],"velocity":33}])");
        if (change == "tempo") r.run("tempo.set", R"({"points":[{"beat":0,"bpm":117}]})");
        const auto version = r.app->head().version;
        r.bus->flushJobEvents();
        auto state = requireValue(r.bus->jobs().status(job));
        INFO(json::writeCompact(state));
        if (change == "mixer") {
            REQUIRE(state["status"] == "done");
            CHECK(state["result"]["written"] == 2);
            CHECK(state["result"]["version"] == r.app->head().version);
            CHECK(r.notes(keys) == Notes{{60, 75}, {61, 75}, {62, 75}});
            CHECK(r.get(strike)["take"] != *before[0].find("take"));
            r.run("history.undo");
            CHECK(r.read({strike, keys}) == before);
        } else {
            CHECK(state["status"] == (change == "cancel" ? "cancelled" : "failed"));
            if (change != "cancel") CHECK(state["error"]["code"] == "music.stale");
            CHECK(r.app->head().version == version);
            CHECK(r.media() == files);
        }
    }
}

TEST_CASE_FIXTURE(ReviseRig, "music revise: a merge replays the whole revision or refuses it") {
    const auto strike = write(kStrike, 0), keys = write(kKeys, 4, 4);
    const Ids both{strike, keys};
    const auto before = read(both);
    run("branch.create", R"({"name":"variation"})");  // and switch to it
    revise(level(both, .75));
    const auto onBranch = read(both);
    run("branch.switch", R"({"name":"main"})");
    REQUIRE(read(both) == before);

    SUBCASE("main moved a fader") {
        run("track.set", R"({"track":"tr_1","volume_db":-6})");
        auto merged = run("branch.merge", R"({"from":"variation"})");
        CHECK(merged["fast_forward"] == false);
        for (std::size_t i = 0; i < both.size(); ++i) {
            CAPTURE(both[i]);
            CHECK(get(both[i])["recipe"] == *onBranch[i].find("recipe"));
        }
        CHECK(notes(keys) == Notes{{60, 75}, {61, 75}, {62, 75}});
        run("history.undo");
        CHECK(read(both) == before);
    }
    SUBCASE("main changed the notes of one score") {
        edit(keys, R"([{"op":"velocity","notes":[0],"velocity":33}])");
        const auto onMain = read(both);
        const auto version = app->head().version;
        CHECK(requireError(call("branch.merge", R"({"from":"variation"})")).code ==
              "branch.conflict");
        CHECK(app->head().version == version);
        CHECK(read(both) == onMain);
        run("branch.switch", R"({"name":"variation"})");
        CHECK(read(both) == onBranch);
    }
}

TEST_CASE_FIXTURE(
    ReviseRig, "music revise: a broken last WAV restores the project, redo and the media folder") {
    const char* high = R"lua(local level = control("Level", .5, 0, 1)
play(sine(pitch) * decay(.1), 0, "E5", 1, level))lua";
    const auto low = write(kStrike, 0), keys = write(kKeys, 4, 4), last = write(high, 8);
    const Ids song{low, keys, last};
    const auto before = read(song);
    auto pathFor = [&](const auto& item) {
        auto preview =
            ask("music.preview", Value::object({{"item", item},
                                                {"preview", false},
                                                {"controls", Value::object({{"Level", .75}})}}));
        auto hash = requireValue(sha256File(preview["path"].asString()));
        return std::pair{fs::path(preview["path"].asString()),
                         app->mediaDir() / ("music-" + hash.substr(7) + ".wav")};
    };
    const auto [firstBytes, firstPath] = pathFor(low);
    const auto broken = pathFor(last).second;
    REQUIRE_FALSE(fs::exists(firstPath));
    REQUIRE_FALSE(fs::exists(broken));
    REQUIRE(firstPath != broken);
    SUBCASE("the earlier output is new") {}
    SUBCASE("the earlier output was already there") {
        REQUIRE(fs::copy_file(firstBytes, firstPath));
    }
    run("track.add", R"({"name":"Spare"})");
    run("history.undo");
    const auto tracks = app->head().tracks.size();
    const auto args = level(song, .75);
    REQUIRE(dry(args)["ready"] == true);
    REQUIRE(writeFileAtomic(broken, "preserve"));
    refused(args, 2);
    CHECK(read(song) == before);
    CHECK(requireValue(readTextFile(broken)) == "preserve");
    if (fs::exists(firstPath))
        CHECK(requireValue(sha256File(firstPath)) == requireValue(sha256File(firstBytes)));
    run("history.redo");
    CHECK(app->head().tracks.size() == tracks + 1);
    REQUIRE(fs::remove(broken));
    revise(args);
    CHECK(fs::exists(firstPath));
    CHECK(fs::exists(broken));
    run("history.undo");
    CHECK(read(song) == before);
}

TEST_CASE_FIXTURE(ReviseRig,
                  "music revise: an explicit change needs distinct, unambiguous destinations") {
    const auto item = write(kStrike, 0);
    auto empty = request({item});
    CHECK(requireError(send("music.revise", empty)).code == "music.revise");
    empty["controls"] = Value::object();
    CHECK(requireError(send("music.revise", empty)).code == "music.revise");
    auto repeat = level({item, item}, .75);
    CHECK(refused(repeat, 1).code == "music.destination");
    auto ambiguous = level({item}, .75);
    auto& ref = ambiguous["scores"].asArray()[0];
    ref["automation_item"] = "ai_1";
    CHECK(refused(ambiguous, 0).code == "music.destination");
    ref.asObject().erase("item");
    ref.asObject().erase("automation_item");
    CHECK(refused(ambiguous, 0).code == "music.destination");
    auto wrong = level({item}, .75);
    wrong["scores"].asArray()[0]["expect_midi_hash"] = get(item)["recipe_hash"];
    CHECK(refused(wrong, 0).code == "music.edits");
    auto kind = patch({item}, kStrike, "note(0,60,1)");
    CHECK(refused(kind, 0).code == "music.kind");
    CHECK(dry(kind)["ready"] == false);
    auto many = level(Ids(33, item), .75);
    CHECK(requireError(send("music.revise", many)).code == "command.invalid_args");
}

TEST_CASE_FIXTURE(
    ReviseRig,
    "music revise: a refresh means a saved part and an unchanged source outside the edit") {
    const auto keys = write(kKeys, 0, 4);
    const auto answer = ask("music.write", Value::object({{"track", "tr_1"},
                                                          {"position", 5},
                                                          {"length", 4},
                                                          {"source", "note(part())"},
                                                          {"part", keys}}))["item"]
                            .asString();
    auto change = request({answer}, true);
    auto noPart = change;
    noPart["scores"].asArray()[0].asObject().erase("expect_part_hash");
    CHECK(refused(noPart, 0).code == "music.part");
    auto noRefresh = change;
    noRefresh["refresh_part"] = false;
    noRefresh["patch"] = j(R"([{"old":"note","new":"note "}])");
    CHECK(refused(noRefresh, 0).code == "music.part");
    auto source = request({keys})["scores"].at(0);
    source["expect_part_hash"] = get(answer)["part"]["hash"];
    auto both = change;
    both["scores"].push_back(source);
    CHECK(refused(both, 0).code == "music.part");
    CHECK(dry(both)["scores"].at(1).find("error"));
    run("item.remove", R"({"item":"it_1"})");
    refused(change, 0);
    revise(patch({answer}, "note", "note "));
    CHECK(get(answer)["part"]["status"] == "missing");
}

TEST_CASE_FIXTURE(
    ReviseRig,
    "music revise: count the audio for every section at the current tempo before rendering") {
    run("tempo.set", R"({"points":[{"beat":0,"bpm":240}]})");
    Ids song;
    for (int i = 0; i < 9; ++i) song.push_back(write(kStrike, i * 40., 40));
    run("tempo.set", R"({"points":[{"beat":0,"bpm":30}]})");
    const auto change = level(song, .75);
    auto plan = dry(change);
    REQUIRE(plan["frames"].asInt() == 9 * 40 * 2 * 48000);
    CHECK(plan["ready"] == false);
    CHECK_FALSE(plan["scores"].at(7).find("error"));
    REQUIRE(plan["scores"].at(8).find("error"));
    CHECK(refused(change, 8).code == "music.limit");
    song.pop_back();
    CHECK(dry(level(song, .75))["ready"] == true);
}

TEST_CASE_FIXTURE(ReviseRig, "music revise: a frozen answer reports the status of the new source") {
    const auto keys = write(kKeys, 0, 4);
    const auto answer =
        ask("music.write", Value::object({{"track", "tr_1"},
                                          {"position", 5},
                                          {"length", 4},
                                          {"source", R"lua(local level=control("Level",.5,0,1)
for _,n in ipairs(part()) do play(sine(pitch)*decay(.1),n.beat,n.key,.5,level) end)lua"},
                                          {"part", keys}}))["item"]
            .asString();
    const auto saved = get(answer)["part"]["hash"];
    auto items = Ids{keys, answer};
    std::size_t at = 1;
    double change = .9;
    SUBCASE("source first") {}
    SUBCASE("answer first") {
        items = {answer, keys};
        at = 0;
    }
    SUBCASE("same source notes in a new take") { change = .5; }
    const auto args = level(items, change);
    auto checked = dry(args), written = revise(args);
    auto actual = get(answer)["part"];
    CHECK(actual["status"] == (change == .5 ? "current" : "changed"));
    CHECK(actual["hash"] == saved);
    REQUIRE(checked["scores"].at(at).find("part"));
    REQUIRE(written["scores"].at(at).find("part"));
    CHECK(*checked["scores"].at(at).find("part") == actual);
    CHECK(*written["scores"].at(at).find("part") == actual);
}

TEST_CASE_FIXTURE(ReviseRig,
                  "music revise: two patches cannot forget the bridge when the default passes "
                  "through its setting") {
    const auto verse = write(kTone, 0);
    const auto bridge = write(kTone, 4, 2, R"({"Tone":0.8})");
    const auto lane = run(
        "env.add", R"({"track":"tr_1","param":"volume","points":[{"beat":0,"value":-3}]})")["env"];
    const auto curve = ask("music.automate",
                           Value::object({{"env", lane},
                                          {"source", R"lua(local tone = control("Tone", .4, .1, 1)
curve(0,-10*tone) curve(1,0))lua"},
                                          {"controls", j(R"({"Tone":0.8})")}}))["automation_item"]
                           .asString();
    const Ids all{verse, bridge, curve};
    const auto original = read(all);
    revise(patch(all, ".4, .1", ".8, .1"));
    auto together = read(all);
    REQUIRE(!together[0]["recipe"]["controls"].at(0).find("retained"));
    for (int i : {1, 2}) {
        const auto& controlRow = together[static_cast<std::size_t>(i)]["recipe"]["controls"].at(0);
        REQUIRE(controlRow.find("retained"));
        CHECK(*controlRow.find("retained") == true);
    }
    auto listing = run("music.list");
    for (auto& row : listing["scores"].asArray()) {
        CHECK(row["controls"]["Tone"] == .8);
        if (row.find("item") && row["item"] == verse)
            CHECK(row["adjusted"].size() == 0);
        else
            CHECK(row["adjusted"] == j(R"(["Tone"])"));
    }
    run("history.undo");
    CHECK(read(all) == original);
    run("history.redo");
    const auto path = (dir.path / "Song" / "saved.json").string();
    ask("project.save", Value::object({{"path", path}, {"history", true}}));
    CHECK_FALSE(ask("project.open", Value::object({{"path", path}})).find("warnings"));
    CHECK(read(all) == together);
    bool reset = false;
    SUBCASE("a second patch alone") {}
    SUBCASE("regenerate before the second patch") {
        ask("music.write", ref(bridge));
        ask("music.automate", ref(curve));
    }
    SUBCASE("an explicit reset to the default returns control to the program") {
        reset = true;
        auto change = request({bridge, curve});
        change["controls"] = j(R"({"Tone":0.8})");
        revise(change);
    }
    const auto later = patch(all, ".8, .1", ".6, .1");
    for (auto result : {dry(later), revise(later)}) {
        for (std::size_t i = 0; i < all.size(); ++i)
            CHECK(control(result["scores"].at(i), "after", "Tone") == (i == 0 || reset ? .6 : .8));
    }
    auto final = read(all);
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& c = final[i]["recipe"]["controls"].at(0);
        CHECK(*c.find("value") == (i == 0 || reset ? .6 : .8));
        CHECK_FALSE(c.find("retained"));
    }
}

}  // namespace
