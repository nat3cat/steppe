// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// music.list is music.get for a whole song: the same facts with the program named by hashes
// instead of quoted. It reads the project alone, so it changes nothing and needs no recording.
#include <concepts>
#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "music/music_fixture.h"
#include "supple/base/sha256.h"
#include "supple/engine/music.h"
#include "supple/model/schemas.h"

namespace {
using namespace supple;
using namespace music_fixture;
namespace fs = std::filesystem;
using Ids = std::vector<std::string>;

std::string digest(std::string_view text) { return "sha256:" + sha256Hex(text); }

struct ListRig : Rig {
    using Rig::run;
    // Constrained, or a JSON literal could mean either overload.
    template <std::same_as<Value> Built>
    Value run(const std::string& command, const Built& args) {
        INFO(command);
        return requireValue(bus->execute({command, args, origin}));
    }

    // Every listing in this file is also a check that nothing moved.
    Value list(std::string_view args = "{}") {
        const auto version = app->head().version;
        auto result = run("music.list", args);
        CHECK(app->head().version == version);
        return result;
    }
    std::string write(std::string_view args) { return run("music.write", args)["item"].asString(); }
    // A lane with one flat point, so a drawing never has to ask for `cover`.
    std::string lane(const char* kind, const std::string& owner) {
        auto args =
            requireValue(json::parse(R"({"param":"volume","points":[{"beat":0,"value":-3}]})"));
        args[kind] = owner;
        return run("env.add", args)["env"].asString();
    }
    std::string draw(const std::string& env, double position) {
        return run("music.automate",
                   Value::object({{"env", env},
                                  {"position", position},
                                  {"length", 4},
                                  {"source",
                                   "local d=control('Depth',6,0,12) curve(0,-3) "
                                   "curve(2,-3-d) curve(beats,-3)"}}))["automation_item"]
            .asString();
    }

    static model::Id id(const std::string& text) {
        const auto parsed = model::Id::parse(text);
        REQUIRE_MESSAGE(parsed.has_value(), text);
        return *parsed;
    }
    static Value ref(const std::string& target) {
        return Value::object({{target.starts_with("ai_") ? "automation_item" : "item", target}});
    }
    Value get(const std::string& target) { return run("music.get", ref(target)); }

    // The whole row, derived from music.get and the saved recipe. Without a part or functions.
    Value expected(const std::string& target) {
        auto row = get(target);
        row.asObject().erase("recipe");
        const auto& head = app->head();
        const auto owner = id(target);
        const model::MusicRecipe* recipe = nullptr;
        if (owner.kind == model::Kind::AutoItem) {
            const auto& drawing = *head.autoItems.find(owner);
            const auto& aim = head.envelopes.find(drawing.envelope)->target;
            row["target"] = aim.object.str();
            row["param"] = aim.param;
            if (aim.object.kind == model::Kind::Track) row["track"] = aim.object.str();
            recipe = &*drawing.music;
        } else {
            recipe = &*head.takes.find(*head.items.find(owner)->activeTake)->music;
        }
        if (const auto* track = row.find("track")) {
            const auto name = head.tracks.find(id(track->asString()))->name;
            row["track_name"] = name;
        }
        row["source_hash"] = digest(recipe->source);
        row["seed"] = recipe->seed;
        row["controls"] = Value::object();
        row["adjusted"] = Value::array();
        for (const auto& control : recipe->controls) {
            row["controls"][control.name] = control.value;
            if (control.adjusted()) row["adjusted"].push_back(control.name);
        }
        // get and list include the same saved input and its current status.
        return row;
    }
};

std::string name(const Value& row) {
    const auto* drawing = row.find("automation_item");
    return (drawing ? drawing : row.find("item"))->asString();
}
Ids names(const Value& list) {
    Ids out;
    for (const auto& row : list.find("scores")->asArray()) out.push_back(name(row));
    return out;
}
Value row(const Value& list, const std::string& target) {
    for (const auto& item : list.find("scores")->asArray())
        if (name(item) == target) return item;
    FAIL("no score " << target);
    return {};
}

TEST_CASE_FIXTURE(ListRig, "music list: each kind of score has the facts of music.get, unquoted") {
    const auto strike = write(R"x({"track":"tr_1","name":"Strike","length":4,
        "source":"emit(.3,0,4,1)"})x");
    const auto echo = write(R"x({"track":"tr_1","position":4,"length":2,"input":"it_1",
        "source":"emit(sample(t),0,2,1)"})x");
    // Gate is supplied, but with the value it starts from.
    const auto line = write(R"x({"track":"tr_1","position":8,"seed":7,
        "source":"local up=math.floor(control('Up',12,0,24)) note(0,48+up,control('Gate',.5,.1,1))",
        "controls":{"Up":7,"Gate":0.5}})x");
    const auto send = run("route.add", R"({"from":"tr_1","to":"tr_0"})")["id"].asString();
    const auto fader = draw(lane("track", "tr_1"), 12);
    const auto sent = draw(lane("route", send), 16);

    const auto overview = run("session.describe", "{}")["text"].asString();
    CHECK(overview.find("music-") == std::string::npos);
    CHECK(overview.find("Music Code tk_1") != std::string::npos);
    CHECK(overview.find("Music Code tk_3") != std::string::npos);
    CHECK(overview.find("Music Code automation " + fader) != std::string::npos);
    CHECK(overview.find(send + ".volume") != std::string::npos);
    CHECK(overview.find("emit(.3") == std::string::npos);
    CHECK(overview.find("control('Depth'") == std::string::npos);
    const auto all = list();
    CHECK(all.find("total")->asInt() == 5);
    CHECK(all.find("first")->asInt() == 1);
    CHECK_FALSE(all.find("next"));
    REQUIRE(names(all) == Ids{strike, echo, line, fader, sent});
    for (const auto& target : {strike, echo, line, fader, sent}) {
        CAPTURE(target);
        CHECK(row(all, target) == expected(target));
    }

    auto made = row(all, line);
    CHECK(made["kind"] == "midi");
    CHECK(made["track_name"] == "Bells");
    CHECK(made["seed"].asInt() == 7);
    CHECK(made["controls"] == requireValue(json::parse(R"({"Up":7.0,"Gate":0.5})")));
    CHECK(made["adjusted"] == requireValue(json::parse(R"(["Up"])")));
    CHECK_FALSE(made["modified"].asBool());
    for (const char* absent : {"recipe", "input", "part", "functions_hash"})
        CHECK_MESSAGE(!made.find(absent), absent);
    CHECK(row(all, echo).find("input"));
    CHECK(row(all, fader).find("track")->asString() == "tr_1");
    CHECK(row(all, sent).find("target")->asString() == send);
    CHECK_FALSE(row(all, sent).find("track"));
    CHECK_FALSE(row(all, sent).find("track_name"));

    // Neither recording is opened.
    std::vector<fs::path> files;
    for (const auto& file : fs::recursive_directory_iterator(app->mediaDir()))
        if (file.is_regular_file()) files.push_back(file.path());
    REQUIRE_FALSE(files.empty());
    for (const auto& file : files) REQUIRE(fs::remove(file));
    CHECK(list() == all);
    for (const auto& file : files) CHECK_FALSE(fs::exists(file));
}

TEST_CASE_FIXTURE(ListRig, "music list: hand edits show, and only code that plays is listed") {
    const auto line = write(R"x({"track":"tr_1","source":"note(0,60,1)"})x");
    const auto env = lane("track", "tr_1");
    const auto fader = draw(env, 0);
    const auto before = list();

    run("midi.edit", R"({"item":"it_1","ops":[{"op":"move","notes":[0],"semitones":2}]})");
    auto redraw = requireValue(json::parse(R"({"points":[{"beat":0,"value":-9}]})"));
    redraw["item"] = fader;
    run("autoitem.set", redraw);
    run("item.set", R"({"item":"it_1","position":2,"length":3,"mute":true})");
    const auto after = list();
    for (const auto& target : {line, fader}) {
        CAPTURE(target);
        const auto was = row(before, target), now = row(after, target);
        CHECK(now == expected(target));
        CHECK_FALSE(was.find("modified")->asBool());
        CHECK(now.find("modified")->asBool());
        for (const char* key : {"source_hash", "recipe_hash", "seed", "controls", "adjusted"})
            CHECK_MESSAGE(*now.find(key) == *was.find(key), key);
    }
    CHECK(row(after, line).find("midi_hash")->asString() !=
          row(before, line).find("midi_hash")->asString());
    CHECK(row(after, line).find("position")->asDouble() == 2);
    CHECK(row(after, line).find("length")->asDouble() == 3);

    // Played material has no code, and a second take is not a second score.
    run("item.add", R"({"track":"tr_1","position":8,"notation":"voice v; 1: C4:w"})");
    run("autoitem.add", Value::object({{"env", env}, {"position", 8}, {"length", 2}}));
    const auto first = app->head().items.find(id(line))->activeTake->str();
    run("music.write", R"x({"item":"it_1","source":"note(0,72,1)"})x");
    auto now = list();
    CHECK(names(now) == Ids{fader, line});
    CHECK(row(now, line) == expected(line));
    CHECK(row(now, line).find("source_hash")->asString() == digest("note(0,72,1)"));

    // The code of an inactive take does not stand for the one that plays.
    run("music.detach", ref(line));
    CHECK(names(list()) == Ids{fader});
    run("take.activate", Value::object({{"item", line}, {"take", first}}));
    now = list();
    CHECK(names(now) == Ids{fader, line});
    CHECK(row(now, line).find("source_hash")->asString() == digest("note(0,60,1)"));
    run("music.detach", ref(fader));
    CHECK(names(list()) == Ids{line});
}

TEST_CASE_FIXTURE(ListRig,
                  "music list: song order follows the visible start, and filters combine") {
    run("tempo.set", R"({"points":[{"beat":0,"bpm":120}]})");
    run("track.add", R"({"name":"Pad"})");
    run("track.add", R"({"name":"Empty"})");
    const auto late = write(R"x({"track":"tr_1","position":8,"source":"note(0,60,1)"})x");
    const auto pad = write(R"x({"track":"tr_2","position":4,"source":"emit(.1,0,1)"})x");
    const auto fader = draw(lane("track", "tr_1"), 4);
    const auto bell = write(R"x({"track":"tr_1","position":4,"source":"note(0,62,1)"})x");
    const auto send = run("route.add", R"({"from":"tr_1","to":"tr_0"})")["id"].asString();
    const auto sent = draw(lane("route", send), 0);
    REQUIRE(id(pad) < id(bell));
    REQUIRE(id(bell) < id(fader));
    CHECK(names(list()) == Ids{sent, pad, bell, fader, late});

    // The send belongs to tr_1, but its curve is not on that track.
    CHECK(names(list(R"({"track":"tr_1"})")) == Ids{bell, fader, late});
    CHECK(names(list(R"({"kind":"audio"})")) == Ids{pad});
    CHECK(names(list(R"({"kind":"midi"})")) == Ids{bell, late});
    CHECK(names(list(R"({"kind":"automation"})")) == Ids{sent, fader});
    auto both = list(R"({"track":"tr_1","kind":"automation"})");
    CHECK(names(both) == Ids{fader});
    CHECK(both["total"].asInt() == 1);
    auto none = list(R"({"track":"tr_3"})");
    CHECK(none["total"].asInt() == 0);
    CHECK(none["scores"].size() == 0);
    CHECK_FALSE(none.find("next"));

    // Four seconds in, whatever beat that is.
    run("item.set", Value::object({{"item", late}, {"timebase", "time"}}));
    CHECK(names(list()) == Ids{sent, pad, bell, fader, late});
    run("tempo.set", R"({"points":[{"beat":0,"bpm":60}]})");
    const auto slow = list();
    CHECK(row(slow, late).find("position")->asDouble() == 4);
    CHECK(names(slow) == Ids{sent, late, pad, bell, fader});
}

TEST_CASE_FIXTURE(ListRig, "music list: pages join up and count the whole filtered song") {
    const auto original = write(R"x({"track":"tr_1","source":"note(0,60,1)"})x");
    Ids all{original};
    for (int i = 0; i < 32; ++i)  // at one beat, so it_10 has to follow it_9
        all.push_back(run("item.duplicate", R"({"item":"it_1","to":0})")["id"].asString());

    auto page = list();
    CHECK(page["total"].asInt() == 33);
    CHECK(page["first"].asInt() == 1);
    CHECK(page["scores"].size() == 32);
    REQUIRE(page.find("next"));
    CHECK(page["next"].asInt() == 33);
    auto whole = list(R"({"limit":128})");
    CHECK(names(whole) == all);
    CHECK_FALSE(whole.find("next"));
    CHECK_FALSE(list(R"({"limit":33})").find("next"));

    Ids read;
    auto args = requireValue(json::parse(R"({"track":"tr_1","kind":"midi","limit":10})"));
    for (int pages = 1;; ++pages) {
        REQUIRE(pages <= 4);
        page = list(json::writeCompact(args));
        CHECK(page["total"].asInt() == 33);
        CHECK(page["first"].asInt() == static_cast<int>(read.size()) + 1);
        for (const auto& target : names(page)) read.push_back(target);
        const auto* next = page.find("next");
        if (!next) break;
        CHECK(next->asInt() == static_cast<int>(read.size()) + 1);
        args["first"] = *next;
    }
    CHECK(read == all);

    auto past = list(R"({"first":34})");
    CHECK(past["total"].asInt() == 33);
    CHECK(past["first"].asInt() == 34);
    CHECK(past["scores"].size() == 0);
    CHECK_FALSE(past.find("next"));
    for (const char* bad : {R"({"first":0})", R"({"limit":0})", R"({"limit":129})",
                            R"({"kind":"video"})", R"({"track":"it_1"})", R"({"part":"tr_1"})"}) {
        CAPTURE(bad);
        requireError(call("music.list", bad));
    }
}

TEST_CASE_FIXTURE(ListRig, "music list: functions_hash names the text the library would share") {
    const std::string voice = "local function hit(k) note(0,k,1) end\n";
    const std::string crlf = "local function hit(k) note(0,k,1) end\r\n\r\n";
    const std::string quoted = "local s=[[\n-- @example\n]]\n";
    struct Case {
        std::string functions, rest;  // no functions: the marker in `rest` is not one
    };
    const std::vector<Case> cases{{voice, "-- @example\nhit(60)"},
                                  {voice, "-- @example\nhit(67)"},
                                  {crlf, "  -- @example \t\r\nhit(60)"},
                                  {quoted, "-- @example\nnote(0,60,1)"},
                                  {"", quoted + "note(0,60,1)"},
                                  {"", "--[[\n-- @example\n]]\nnote(0,60,1)"},
                                  {"", "note(0,60,1) -- @example"},
                                  {"", voice + "-- @examples\nhit(60)"},
                                  {"", " \n\t\n-- @example\nnote(0,60,1)"},
                                  {"", "note(0,60,1)"}};
    write(R"x({"track":"tr_1","source":"note(0,60,1)"})x");
    std::vector<Value> rows;
    for (std::size_t i = 0; i < cases.size(); ++i) {
        CAPTURE(i);
        const auto& [functions, rest] = cases[i];
        const auto source = functions + rest;
        run("music.write", Value::object({{"item", "it_1"}, {"source", source}}));
        rows.push_back(row(list(), "it_1"));
        const auto* hash = rows.back().find("functions_hash");
        CHECK(rows.back().find("source_hash")->asString() == digest(source));
        CHECK((hash != nullptr) == !functions.empty());

        const auto title = "Case" + std::to_string(i);
        run("music.library.save", Value::object({{"name", title}, {"source", source}}));
        auto kept = run("music.library.get", Value::object({{"name", title}}));
        CHECK(kept["has_functions"].asBool() == (hash != nullptr));
        if (!hash) continue;
        CHECK(hash->asString() == digest(functions));
        kept = run("music.library.get", Value::object({{"name", title}, {"part", "functions"}}));
        CHECK(hash->asString() == digest(kept["source"].asString()));
    }
    // One voice, two phrases.
    CHECK(*rows[0].find("functions_hash") == *rows[1].find("functions_hash"));
    CHECK_FALSE(*rows[0].find("source_hash") == *rows[1].find("source_hash"));
}

TEST_CASE_FIXTURE(ListRig, "music list: every score that heard an item is found, even without it") {
    const auto source = write(R"x({"track":"tr_1","source":"note(0,60,1) note(2,64,1)"})x");
    const auto made =
        run("music.write", R"x({"new_track":true,"part":"it_1","source":"note(part())"})x");
    const auto reply = made.find("item")->asString();
    const auto borrowed =
        run("music.write", Value::object({{"new_track", true},
                                          {"position", 8},
                                          {"part", "saved:" + made.find("take")->asString()},
                                          {"source", "note(part(),{transpose=12})"}}))["item"]
            .asString();
    const auto follow =
        run("music.automate",
            Value::object(
                {{"env", lane("track", "tr_1")},
                 {"part", source},
                 {"source",
                  "for _,n in ipairs(part()) do curve(n.beat,-n.key/10) end"}}))["automation_item"]
            .asString();
    // Hears the reply, not the player.
    auto args = Value::object({{"new_track", true}, {"part", reply}, {"source", "note(part())"}});
    const auto answer = run("music.write", args)["item"].asString();

    const auto heard = [&](const char* filter = R"({"part":"it_1"})") { return list(filter); };
    const auto check = [&](const char* status, const std::string& current) {
        const auto found = heard();
        const auto readers = engine::music_code::readers(app->head(), id(source));
        CHECK(readers.total == 3);
        CHECK(readers.changed == (std::string_view(status) == "changed" ? 3 : 0));
        CHECK(readers.available == !current.empty());
        CHECK(found.find("total")->asInt() == 3);
        CHECK(names(found) == Ids{reply, follow, borrowed});
        for (const auto& target : {reply, follow, borrowed}) {
            CAPTURE(target);
            auto want = expected(target);
            CHECK(want["part"]["item"].asString() == source);
            CHECK(want["part"]["status"].asString() == status);
            if (!current.empty()) want["part"]["current_hash"] = current;
            CHECK(row(found, target) == want);
        }
    };
    const auto reading = [&] {
        return run("music.check", R"x({"part":"it_1","source":"note(part())"})x")["part"]["hash"]
            .asString();
    };
    const auto original = reading();
    CHECK(get(reply)["part"]["hash"].asString() == original);
    check("current", original);
    CHECK_FALSE(row(list(), source).find("part"));

    run("midi.edit", R"({"item":"it_1","ops":[{"op":"move","notes":[0],"semitones":1}]})");
    const auto edited = reading();
    REQUIRE(edited != original);
    check("changed", edited);
    run("music.write", R"x({"item":"it_1","source":"emit(sine(240),0,1)"})x");
    check("unavailable", "");
    run("item.remove", ref(source));
    check("missing", "");

    CHECK(names(heard(R"({"part":"it_1","kind":"automation"})")) == Ids{follow});
    CHECK(names(heard(R"({"part":"it_1","track":"tr_2"})")) == Ids{reply});
    const auto own = heard(R"({"part":"it_2"})");
    REQUIRE(names(own) == Ids{answer});
    const auto part = *row(own, answer).find("part");
    CHECK(part.find("status")->asString() == "current");
    CHECK(*part.find("current_hash") == *part.find("hash"));
}
}  // namespace
