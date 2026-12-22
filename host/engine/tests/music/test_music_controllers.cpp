// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Pedals and other controllers written by a score, through the dispatcher: what a take holds, a
// player's changes to a lane carried to the next take, undo, saved history, merges, overdubs and
// captured parts. Parsing and the corner cases of the merge belong to the library's tests.
#include <algorithm>
#include <cmath>
#include <optional>
#include <source_location>
#include <string>
#include <utility>
#include <vector>

#include "music/music_fixture.h"
#include "supple/audio/audio_file.h"
#include "supple/base/sha256.h"
#include "supple/engine/realtime.h"
#include "supple/model/schemas.h"

namespace {
using namespace supple;
using music_fixture::origin;
using music_fixture::Value;

using Points = std::vector<std::pair<std::int64_t, int>>;  // tick at 960 PPQ, value

// Three notes over a pedal and a swell, each with its own control.
constexpr const char* kScore = R"lua(local touch = math.floor(control("Touch", 90, 1, 127))
local reach = control("Reach", 2, 1, 4)
local swell = math.floor(control("Swell", 101, 90, 127))
note(0, 60, 1, touch) note(1, 64, .5, touch) note(2, 67, 1, touch)
pedal(0, reach)
cc('expression', {{0, 32}, {2, swell, 'lin'}}))lua";

// A player's changes: one point inside the swell, a half pedal, no pedal at all, a softer G.
constexpr const char* kDip = R"([{"op":"cc.set","number":11,"points":[{"beat":1,"value":10}]}])";
constexpr const char* kHalf = R"([{"op":"cc.set","number":64,"points":[{"beat":1,"value":50}]}])";
constexpr const char* kNoPedal = R"([{"op":"cc.clear","number":64}])";
constexpr const char* kSoften = R"([{"op":"velocity","notes":[2],"velocity":40}])";

Points pedalTo(std::int64_t lift) { return {{0, 127}, {lift, 0}}; }
const Points kHalfPedal{{0, 127}, {960, 50}, {1920, 0}};

// The swell as notation draws a `lin` segment: a point each sixteenth of a beat.
Points swellTo(int top) {
    Points out;
    for (int step = 0; step <= 32; ++step)
        out.emplace_back(step * 60, static_cast<int>(std::lround(32 + (top - 32) * step / 32.)));
    return out;
}
Points dipped() {
    auto out = swellTo(101);
    out[16].second = 10;
    return out;
}

Value j(const char* text) { return requireValue(json::parse(text)); }

struct Lane {
    const char* id;
    const char* owner;
    int events;
    std::optional<bool> changed = {};
};

// Exactly these lanes, in any order, and their total.
void checkLanes(const Value& result, const std::vector<Lane>& expected,
                std::source_location at = std::source_location::current()) {
    INFO("line ", at.line());
    const auto* lanes = result.find("midi_lanes");
    const auto* total = result.find("midi_controls");
    REQUIRE(lanes);
    REQUIRE(total);
    INFO(json::writeCompact(*lanes));
    REQUIRE(lanes->size() == expected.size());
    int sum = 0;
    for (const auto& want : expected) {
        CAPTURE(want.id);
        const Value* lane = nullptr;
        for (std::size_t i = 0; i < lanes->size(); ++i)
            if (lanes->at(i).find("id")->asString() == want.id) lane = &lanes->at(i);
        REQUIRE(lane);
        for (const char* key : {"owner", "events", "code_changed"})
            REQUIRE_MESSAGE(lane->find(key), key);
        CHECK(lane->find("owner")->asString() == want.owner);
        CHECK(lane->find("events")->asInt() == want.events);
        if (want.changed) CHECK(lane->find("code_changed")->asBool() == *want.changed);
        sum += want.events;
    }
    CHECK(total->asInt() == sum);
}

struct ControllerRig : music_fixture::Rig {
    Value send(const std::string& command, Value args = Value::object(),
               std::source_location at = std::source_location::current()) {
        INFO(command);
        return requireValue(bus->execute({command, std::move(args), origin}), at);
    }
    // A refusal leaves the session exactly as it was.
    Error refused(const std::string& command, Value args,
                  std::source_location at = std::source_location::current()) {
        INFO(command);
        const auto before = app->head().version;
        auto error = requireError(bus->execute({command, std::move(args), origin}), at);
        CHECK(app->head().version == before);
        return error;
    }

    // --- commands ---------------------------------------------------------------------------
    Value write(const char* source, const char* name = "Keys") {  // on a track of its own
        const auto track = send("track.add", Value::object({{"name", name}}))["track"];
        return send(
            "music.write",
            Value::object({{"track", track}, {"position", 0}, {"length", 4}, {"source", source}}));
    }
    std::string phrase(const char* name = "Keys") { return write(kScore, name)["item"].asString(); }
    void edit(const std::string& item, const char* ops) {
        send("midi.edit", Value::object({{"item", item}, {"ops", j(ops)}}));
    }
    static Value ref(const std::string& item) { return Value::object({{"item", item}}); }
    static Value change(const std::string& item, const char* controls, const char* edits = "keep") {
        auto args = Value::object({{"item", item}, {"controls", j(controls)}});
        if (edits) args["edits"] = edits;
        return args;
    }
    static Value toCode(Value args, const char* lanes) {
        args["code_lanes"] = j(lanes);
        return args;
    }
    Value get(const std::string& item) { return send("music.get", ref(item)); }
    void reopen(bool history) {
        const auto path = (dir.path / "song" / "song.json").string();
        send("project.save", Value::object({{"path", path}, {"history", history}}));
        CHECK_FALSE(send("project.open", Value::object({{"path", path}})).find("warnings"));
    }
    void createBranch() { send("branch.create", j(R"({"name":"variation"})")); }
    void switchBranch(const char* name) { send("branch.switch", Value::object({{"name", name}})); }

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
    // One CC of an item's active take.
    Points cc(const std::string& item, int number, int channel = 1) const {
        Points out;
        for (const auto& c : midi(active(item)).sequence.controls)
            if (c.kind == midi::ControlKind::CC && c.number == number && c.channel == channel - 1)
                out.emplace_back(c.tick, c.value);
        return out;
    }
    std::vector<int> velocities(const std::string& item) const {
        std::vector<int> out;
        for (const auto& n : midi(active(item)).sequence.notes) out.push_back(n.velocity);
        return out;
    }
    // A take and all its MIDI source holds, the code's own performance included.
    std::string material(const std::string& text) const {
        return json::writeCompact(model::toJson(take(text))) +
               json::writeCompact(model::toJson(midi(text)));
    }
    // The active take against the code's own performance, which must stay verifiable.
    void checkTake(const std::string& item, bool modified,
                   std::source_location at = std::source_location::current()) {
        INFO("line ", at.line());
        const auto got = get(item);
        CHECK(got.find("modified")->asBool() == modified);
        CHECK(got.find("can_keep_edits")->asBool());
        const auto source = midi(active(item));
        REQUIRE(source.musicBase.has_value() == modified);
        model::MidiSource code;
        code.sequence = modified ? *source.musicBase : source.sequence;
        CHECK("sha256:" + sha256Hex(json::writeCompact(model::toJson(code))) ==
              take(active(item)).music->outputHash);
    }
    // The loudest sample of the reference sound between two times.
    double level(Value args, double from, double to) {
        args["preview"] = false;
        args["include_audio"] = false;
        auto made = send("music.preview", std::move(args));
        CHECK(made["reference_voice"].asBool());
        const auto sound = requireValue(audio::readAudio(made["path"].asString()));
        const auto first = static_cast<std::size_t>(from * sound.sampleRate),
                   last = static_cast<std::size_t>(to * sound.sampleRate);
        REQUIRE(sound.frames() >= last);
        double peak = 0;
        for (auto i = first; i < last; ++i)
            peak = std::max(peak, std::abs(static_cast<double>(sound.channels[0][i])));
        return peak;
    }
};

}  // namespace

TEST_CASE_FIXTURE(ControllerRig, "music controllers: shape one finger of a held chord") {
    auto it = write(R"(
local force = math.floor(control("Force",70,0,127))
note(0,62,3,90)
note(0,65,3,90)
note(0,65,3,{velocity=90,channel=2})
cc(65,.5,112)
midi_control({kind="pressure",beat=.5,value=91})
midi_control({kind="poly",number=62,beat=.5,value=11})
midi_control({kind="poly",number=65,beat=.5,value=force})
midi_control({kind="poly",number=65,beat=2,value=0})
midi_control({kind="poly",number=65,channel=2,beat=.5,value=41})
)")["item"]
                  .asString();
    const auto points = [&]() {
        return send("midi.notes",
                    Value::object({{"item", it}, {"poly_pressure", true}}))["poly_pressure"];
    };
    const auto concise = send("midi.notes", ref(it));
    CHECK_FALSE(concise.find("poly_pressure"));
    CHECK(*concise.find("poly_pressure_count") == 4);
    const auto start = points();
    const auto original = midi(active(it)).sequence;
    checkTake(it, false);
    edit(it, R"([
        {"op":"poly_pressure.clear","pitch":65,"from":0.5,"to":2},
        {"op":"poly_pressure.set","pitch":65,"points":[{"beat":1.00001,"value":10},{"beat":0.75,"value":35},{"beat":1,"value":100}]}
    ])");
    // Only channel 1 on F, from inclusive to exclusive. The two
    // points at tick 960 become one, with the last given value.
    const auto shaped = j(R"([
        {"pitch":62,"beat":0.5,"value":11},
        {"pitch":65,"beat":0.5,"value":41,"channel":2},
        {"pitch":65,"beat":0.75,"value":35},
        {"pitch":65,"beat":1,"value":100},
        {"pitch":65,"beat":2,"value":0}
    ])");
    CHECK(points() == shaped);
    const auto played = midi(active(it)).sequence;
    CHECK(played.notes == original.notes);
    REQUIRE(played.controls.size() == 7);
    CHECK(played.controls[0] == original.controls[0]);  // CC 65
    CHECK(played.controls[1] == original.controls[1]);  // channel pressure
    checkTake(it, true);
    reopen(true);
    CHECK(points() == shaped);
    send("history.undo");
    CHECK(points() == start);
    checkTake(it, false);
    send("history.redo");
    CHECK(points() == shaped);
    send("music.write", change(it, R"({"Force":78})"));
    CHECK(points() == shaped);
    send("music.write", toCode(change(it, R"({"Force":70})"), R"(["ch1:poly65"])"));
    CHECK(points() == start);
    checkTake(it, false);
    edit(it, R"([{"op":"poly_pressure.clear","channel":2,"pitch":65}])");
    CHECK(points().asArray().size() == 3);
    send("history.undo");
    CHECK(points() == start);
}

TEST_CASE_FIXTURE(ControllerRig, "music controllers: pressure points need one clear destination") {
    const auto it = phrase();
    const auto before = material(active(it));
    for (const auto* op :
         {R"({"op":"poly_pressure.set","pitch":62})", R"({"op":"poly_pressure.clear"})",
          R"({"op":"poly_pressure.clear","number":60})",
          R"({"op":"poly_pressure.clear","pitch":62,"notes":[0]})",
          R"({"op":"poly_pressure.set","pitch":62,"points":[{"beat":-0.5,"value":33}]})",
          R"({"op":"poly_pressure.set","pitch":62,"points":[{"beat":1,"value":131}]})",
          R"({"op":"poly_pressure.set","pitch":62,"from":1,"points":[]})",
          R"({"op":"poly_pressure.clear","pitch":62,"points":[]})",
          R"({"op":"poly_pressure.clear","pitch":128})"}) {
        CAPTURE(op);
        auto ops = j(kDip);
        ops.push_back(j(op));
        auto why = refused("midi.edit", Value::object({{"item", it}, {"ops", ops}}));
        CHECK_FALSE(why.hint.empty());
        CHECK(material(active(it)) == before);
    }
}

TEST_CASE_FIXTURE(ControllerRig,
                  "music controllers: a clip shares key pressure and replays it after a merge") {
    const auto it = phrase();
    const auto track = app->head().items.find(id(it))->track;
    send("scene.add", j(R"({"name":"Breath"})"));
    const auto clip = send("clip.add", Value::object({{"track", track.str()},
                                                      {"item", it},
                                                      {"scene", "sc_1"},
                                                      {"pooled", true}}))["clip"]
                          .asString();
    auto pressure = [&](const std::string& who) {
        auto args = ref(who);
        args["poly_pressure"] = true;
        return send("midi.notes", args)["poly_pressure"];
    };
    CHECK(pressure(clip).size() == 0);
    createBranch();
    edit(
        clip,
        R"([{"op":"poly_pressure.set","pitch":60,"channel":3,"points":[{"beat":0.25,"value":80}]}])");
    const auto played = pressure(clip);
    CHECK(played == j(R"([{"beat":0.25,"pitch":60,"channel":3,"value":80}])"));
    CHECK(pressure(it) == played);
    switchBranch("main");
    send("track.set", Value::object({{"track", track.str()}, {"name", "Left"}}));
    CHECK(pressure(it).size() == 0);
    reopen(true);
    send("branch.merge", j(R"({"from":"variation"})"));
    CHECK(pressure(clip) == played);
    CHECK(pressure(it) == played);
    send("history.undo");
    CHECK(pressure(it).size() == 0);
    send("history.redo");
    CHECK(pressure(it) == played);
}

TEST_CASE_FIXTURE(ControllerRig, "music controllers: a score's pedal and ramps are its take's") {
    const auto it = phrase();
    CHECK(cc(it, 64) == pedalTo(1920));
    CHECK(cc(it, 11) == swellTo(101));
    CHECK(cc(it, 11)[16].second == 67);  // 66.5, half away from zero as in notation
    CHECK(midi(active(it)).sequence.controls.size() == 35);
    checkTake(it, false);

    // Lanes are told apart by channel, and a 14-bit pair is one lane.
    const char* source = R"lua(note(0, 60, 1)
pedal(3, 1, {channel = 2, depth = 100})
cc(11, 1, 90)
cc(43, 1, 5)
cc(11, 2, 70, {channel = 2}))lua";
    const std::vector<Lane> lanes{
        {"ch1:cc11", "code", 2}, {"ch2:cc11", "code", 1}, {"ch2:cc64", "code", 2}};
    auto draft = Value::object({{"source", source}, {"length", 4}});
    checkLanes(send("music.check", draft), lanes);
    draft["preview"] = false;
    draft["include_audio"] = false;
    checkLanes(send("music.preview", draft), lanes);
    const auto made = write(source, "Pair");
    checkLanes(made, lanes);
    const auto pair = made.find("item")->asString();
    CHECK(cc(pair, 64, 2) == Points{{2880, 100}, {3839, 0}});  // the lift stays inside the item
    CHECK(cc(pair, 11) == Points{{960, 90}});
    CHECK(cc(pair, 43) == Points{{960, 5}});
    CHECK(cc(pair, 11, 2) == Points{{1920, 70}});
}

TEST_CASE_FIXTURE(ControllerRig,
                  "music controllers: the outline and the reference sound follow the pedal") {
    // At 120 BPM the finger lifts after 0.25 s and the pedal after 1.5 s.
    const auto it = write("note(0, 60, .5)\npedal(0, 3)")["item"].asString();
    auto args = change(it, "{}");
    auto outlined = args;
    outlined["outline"] = true;
    const auto heard = send("music.check", outlined)["outline"].at(0);
    CHECK(heard.find("length")->asDouble() == .5);
    REQUIRE(heard.find("ring"));
    CHECK(heard.find("ring")->asDouble() == 3);
    CHECK(level(args, .6, 1.4) > .01);
    CHECK(level(Value::object({{"source", "note(0, 60, .5)"}}), .6, 1.4) < 1e-4);

    // A player who takes the pedal away hears the finger's gate.
    edit(it, kNoPedal);
    const auto dry = send("music.check", outlined)["outline"].at(0);
    CHECK(dry.find("length")->asDouble() == .5);
    CHECK_FALSE(dry.find("ring"));
    CHECK(level(args, .6, 1.4) < 1e-4);
}

TEST_CASE_FIXTURE(ControllerRig,
                  "music controllers: a touched lane stays played and the others follow the code") {
    const auto it = phrase(), first = active(it);
    edit(it, kDip);
    checkTake(it, true);
    REQUIRE(cc(it, 11) == dipped());
    const auto byHand = material(first);

    // New code for the pedal alone, then for the lane the player touched too.
    const char* controls = R"({"Reach":3})";
    bool swell = false;
    SUBCASE("the code changes the pedal") {}
    SUBCASE("the code changes both") {
        controls = R"({"Reach":3,"Swell":121})";
        swell = true;
    }
    const std::vector<Lane> lanes{{"ch1:cc11", "played", 33, swell}, {"ch1:cc64", "code", 2, true}};
    const auto args = change(it, controls);
    const auto version = app->head().version;
    const auto checked = send("music.check", args);
    auto quiet = args;
    quiet["preview"] = false;
    quiet["include_audio"] = false;
    const auto previewed = send("music.preview", quiet);
    CHECK(app->head().version == version);
    const auto made = send("music.write", args);
    CHECK(app->head().version == version + 1);
    for (const auto* result : {&checked, &previewed, &made}) {
        checkLanes(*result, lanes);
        CHECK(result->find("edits")->find("controls")->asInt() == 35);
        CHECK_FALSE(result->find("edits")->find("unchanged")->asBool());
    }
    REQUIRE(active(it) != first);
    CHECK(cc(it, 11) == dipped());
    CHECK(cc(it, 64) == pedalTo(2880));
    checkTake(it, true);
    CHECK(material(first) == byHand);
}

TEST_CASE_FIXTURE(ControllerRig, "music controllers: edits are left behind unless asked") {
    const auto it = phrase(), first = active(it);
    edit(it, kDip);
    edit(it, kNoPedal);
    const auto byHand = material(first);
    const auto made = send("music.write", change(it, R"({"Reach":3})", nullptr));
    CHECK_FALSE(made.find("edits"));
    checkLanes(made, {{"ch1:cc11", "code", 33}, {"ch1:cc64", "code", 2}});
    CHECK(cc(it, 11) == swellTo(101));
    CHECK(cc(it, 64) == pedalTo(2880));
    checkTake(it, false);
    CHECK(material(first) == byHand);
}

TEST_CASE_FIXTURE(ControllerRig, "music controllers: a cleared pedal stays cleared") {
    const auto it = phrase();
    edit(it, kNoPedal);
    auto made = send("music.write", change(it, R"({"Reach":3})"));
    checkLanes(made, {{"ch1:cc11", "code", 33, false}, {"ch1:cc64", "cleared", 0, true}});
    CHECK(made["edits"]["controls"].asInt() == 33);
    CHECK(cc(it, 64).empty());
    checkTake(it, true);
    // Again, from a take whose pedal was already missing.
    made = send("music.write", change(it, R"({"Swell":121})"));
    checkLanes(made, {{"ch1:cc11", "code", 33, true}, {"ch1:cc64", "cleared", 0, false}});
    CHECK(cc(it, 11) == swellTo(121));
    CHECK(cc(it, 64).empty());
    checkTake(it, true);
}

TEST_CASE_FIXTURE(ControllerRig, "music controllers: a player's lane outlives the code's own") {
    const auto it = phrase();
    auto args = change(it, "{}");
    SUBCASE("a lane the new program no longer writes") {
        edit(it, kDip);
        args["source"] = "note(0, 60, 1)\npedal(0, 2)";
        args.asObject().erase("controls");
        checkLanes(send("music.write", args),
                   {{"ch1:cc11", "played", 33, true}, {"ch1:cc64", "code", 2, false}});
        CHECK(cc(it, 11) == dipped());
    }
    SUBCASE("a lane only the player has, until the program writes one too") {
        edit(it, R"([{"op":"cc.set","number":1,"points":[{"beat":1,"value":64}]}])");
        checkLanes(send("music.write", args), {{"ch1:cc1", "played", 1, false},
                                               {"ch1:cc11", "code", 33, false},
                                               {"ch1:cc64", "code", 2, false}});
        args["source"] = "note(0, 60, 1)\ncc('mod', 0, 20)\ncc('mod', 2, 30)";
        args.asObject().erase("controls");
        send("music.write", args);
        CHECK(cc(it, 1) == Points{{960, 64}});
        send("music.write", toCode(change(it, "{}"), R"(["ch1:cc1"])"));
        CHECK(cc(it, 1) == Points{{0, 20}, {1920, 30}});
    }
}

TEST_CASE_FIXTURE(ControllerRig, "music controllers: one lane goes back to the code by name") {
    const auto it = phrase(), first = active(it);
    edit(it, kDip);
    SUBCASE("an edited pedal, beside a played note and swell") {
        edit(it, kHalf);
        edit(it, kSoften);
        REQUIRE(cc(it, 64) == kHalfPedal);
    }
    SUBCASE("a cleared pedal, beside a played note and swell") {
        edit(it, kNoPedal);
        edit(it, kSoften);
    }
    const auto byHand = material(first);
    auto args = toCode(change(it, R"({"Reach":3,"Touch":50})"), R"(["ch1:cc64"])");
    const std::vector<Lane> lanes{{"ch1:cc11", "played", 33, false}, {"ch1:cc64", "code", 2, true}};
    checkLanes(send("music.check", args), lanes);
    const auto made = send("music.write", args);
    checkLanes(made, lanes);
    CHECK(made.find("edits")->find("controls")->asInt() == 35);
    CHECK(cc(it, 64) == pedalTo(2880));
    CHECK(cc(it, 11) == dipped());
    CHECK(velocities(it) == std::vector<int>{50, 50, 40});
    checkTake(it, true);
    CHECK(material(first) == byHand);

    // It belongs to the code from here on, without being named again.
    send("music.write", change(it, R"({"Reach":1})"));
    CHECK(cc(it, 64) == pedalTo(960));
    CHECK(cc(it, 11) == dipped());
    // Only the note is still the player's once the swell goes back too.
    send("music.write", toCode(change(it, "{}"), R"(["ch1:cc11"])"));
    CHECK(cc(it, 11) == swellTo(101));
    CHECK(velocities(it) == std::vector<int>{50, 50, 40});
    checkTake(it, true);
}

TEST_CASE_FIXTURE(ControllerRig, "music controllers: returning every edit leaves a plain take") {
    const auto it = phrase();
    edit(it, kDip);
    edit(it, kNoPedal);
    auto made = send("music.write", toCode(change(it, "{}"), R"(["ch1:cc64","ch1:cc11"])"));
    checkLanes(made, {{"ch1:cc11", "code", 33, false}, {"ch1:cc64", "code", 2, false}});
    CHECK(cc(it, 11) == swellTo(101));
    CHECK(cc(it, 64) == pedalTo(1920));
    checkTake(it, false);
}

TEST_CASE_FIXTURE(ControllerRig, "music controllers: each regeneration starts from the last take") {
    const auto it = phrase(), first = active(it);
    edit(it, kDip);
    const auto one = material(first);
    checkLanes(send("music.write", change(it, R"({"Swell":121})")),
               {{"ch1:cc11", "played", 33, true}, {"ch1:cc64", "code", 2, false}});
    const auto second = active(it);
    // The code's swell is the second take's now, so nothing about it is new.
    edit(it, kHalf);
    const auto two = material(second);
    checkLanes(send("music.write", change(it, R"({"Reach":3})")),
               {{"ch1:cc11", "played", 33, false}, {"ch1:cc64", "played", 3, true}});
    const auto third = active(it), three = material(third);
    auto same = send("music.check", change(it, "{}"));
    CHECK(same["edits"]["unchanged"].asBool());
    checkLanes(same, {{"ch1:cc11", "played", 33, false}, {"ch1:cc64", "played", 3, false}});
    send("music.write", change(it, R"({"Touch":50})"));
    CHECK(cc(it, 11) == dipped());
    CHECK(cc(it, 64) == kHalfPedal);
    CHECK(velocities(it) == std::vector<int>{50, 50, 50});
    checkTake(it, true);

    // The first take is still a place to start from, with its own pedal.
    send("take.activate", Value::object({{"item", it}, {"take", first}}));
    send("music.write", change(it, R"({"Reach":4})"));
    CHECK(cc(it, 11) == dipped());
    CHECK(cc(it, 64) == pedalTo(3839));
    CHECK(material(first) == one);
    CHECK(material(second) == two);
    CHECK(material(third) == three);
}

TEST_CASE_FIXTURE(ControllerRig, "music controllers: lanes that cannot go back are refused") {
    const auto it = phrase(), first = active(it);
    edit(it, kHalf);
    const auto byHand = material(first);
    for (const char* command : {"music.check", "music.preview", "music.write"}) {
        CAPTURE(std::string(command));
        for (const char* lanes : {R"(["ch1:cc74"])", R"(["ch2:cc64"])", R"(["ch17:cc64"])",
                                  R"(["sustain"])", R"(["ch1:cc64","ch1:cc74"])"}) {
            CAPTURE(std::string(lanes));
            const auto error = refused(command, toCode(change(it, R"({"Reach":3})"), lanes));
            CHECK(error.path == "/args/code_lanes");
            CHECK_FALSE(error.hint.empty());
        }
        // A lane can only be given back while the other edits are kept.
        for (const char* mode : {static_cast<const char*>(nullptr), "leave"})
            refused(command, toCode(change(it, "{}", mode), R"(["ch1:cc64"])"));
    }
    CHECK(active(it) == first);
    CHECK(material(first) == byHand);
    // Controllers alone are no phrase.
    refused("music.write",
            Value::object({{"track", "tr_1"}, {"source", "pedal(0, 2)\ncc(11, 0, 90)"}}));
}

TEST_CASE_FIXTURE(ControllerRig,
                  "music controllers: carried lanes undo, redo and reopen with the history") {
    bool saveDone = false, saveUndone = false;
    SUBCASE("live") {}
    SUBCASE("saved and reopened before the undo") { saveDone = true; }
    SUBCASE("undone, then saved and reopened before the redo") { saveUndone = true; }
    const auto it = phrase(), first = active(it);
    const auto generated = material(first);
    edit(it, kDip);
    edit(it, kNoPedal);
    const auto byHand = material(first);
    const auto edited = get(it);
    send("music.write", change(it, R"({"Reach":3})"));
    const auto second = active(it), carried = material(second);
    const auto made = get(it);
    if (saveDone) reopen(true);

    send("history.undo");
    CHECK(get(it) == edited);
    CHECK(material(first) == byHand);
    CHECK_FALSE(app->head().takes.contains(id(second)));
    send("history.undo");
    send("history.undo");
    CHECK(material(first) == generated);
    checkTake(it, false);
    if (saveUndone) reopen(true);
    for (int i = 0; i < 3; ++i) send("history.redo");
    CHECK(get(it) == made);
    CHECK(material(first) == byHand);
    CHECK(material(second) == carried);

    // The project file alone, without its history, is enough to carry or return them.
    reopen(false);
    CHECK(get(it) == made);
    checkLanes(send("music.check", change(it, "{}")),
               {{"ch1:cc11", "played", 33, false}, {"ch1:cc64", "cleared", 0, false}});
    send("music.write", toCode(change(it, "{}"), R"(["ch1:cc64"])"));
    CHECK(cc(it, 11) == dipped());
    CHECK(cc(it, 64) == pedalTo(2880));
    CHECK(material(first) == byHand);
    CHECK(material(second) == carried);
}

TEST_CASE_FIXTURE(ControllerRig,
                  "music controllers: a merge refuses a take made from a pedal main changed") {
    const auto it = phrase(), first = active(it);
    const char* mode = "keep";
    SUBCASE("kept") {}
    SUBCASE("left") { mode = "leave"; }
    edit(it, kDip);
    createBranch();
    send("music.write", change(it, R"({"Reach":3})", mode));
    const auto second = active(it), onBranch = material(second);
    switchBranch("main");
    edit(it, kHalf);
    const auto onMain = material(first);

    CHECK(refused("branch.merge", j(R"({"from":"variation"})")).code == "branch.conflict");
    CHECK(active(it) == first);
    CHECK(material(first) == onMain);
    switchBranch("variation");
    CHECK(active(it) == second);
    CHECK(material(second) == onBranch);
}

TEST_CASE_FIXTURE(ControllerRig, "music controllers: an overdubbed pedal is carried whole") {
    const auto it = phrase(), first = active(it);
    const auto before = material(first);
    const auto track = app->head().items.find(id(it))->track;
    send("track.set", Value::object({{"track", track.str()}, {"record_mode", "midi_overdub"}}));
    // At 120 BPM: the pedal from beat 3 to 3.5, with an E5 under it.
    engine::RecordedTake pass;
    pass.track = track;
    pass.isMidi = true;
    pass.sampleRate = 48000;
    pass.frames = 96000;
    pass.segments = {{0, 0}};
    pass.midi = {{72000, 0, {0xB0, 64, 127}},
                 {72000, 0, {0x90, 76, 100}},
                 {84000, 0, {0x80, 76, 0}},
                 {84000, 0, {0xB0, 64, 0}}};
    REQUIRE(requireValue(app->commitTakes({pass})).size() == 1);
    const auto second = active(it);
    REQUIRE(second != first);
    const Points layered{{0, 127}, {1920, 0}, {2880, 127}, {3360, 0}};
    REQUIRE(cc(it, 64) == layered);
    checkTake(it, true);
    const auto overdub = material(second);

    const auto made = send("music.write", change(it, R"({"Reach":3,"Swell":121,"Touch":50})"));
    checkLanes(made, {{"ch1:cc11", "code", 33, true}, {"ch1:cc64", "played", 4, true}});
    CHECK(cc(it, 64) == layered);
    CHECK(cc(it, 11) == swellTo(121));
    CHECK(velocities(it) == std::vector<int>{50, 50, 50, 100});
    checkTake(it, true);
    CHECK(material(first) == before);
    CHECK(material(second) == overdub);
}

TEST_CASE_FIXTURE(ControllerRig,
                  "music controllers: a reply keeps the captured pedal until it is refreshed") {
    const auto source =
        send("item.add", Value::object({{"track", "tr_1"}, {"position", 0}, {"notation", R"(voice v
1: C4:q D4:q E4:q F4:q

lane cc sustain ch 1
1.1 127
1.2 80
1.2+480t 63
1.4 0

lane bend ch 1
1.1 0
1.3 2000
)"}}))["item"]
            .asString();
    auto played = midi(active(source)).sequence.controls;
    REQUIRE(played.size() == 6);
    const auto it =
        send("music.write",
             Value::object({{"part", source},
                            {"new_track", true},
                            {"source", "note(part())\nmidi_control(part_controls())"}}))["item"]
            .asString();
    CHECK(midi(active(it)).sequence.controls == played);  // the half pedals and the bend included
    auto outlined = ref(it);
    outlined["outline"] = true;
    auto outline = send("music.check", outlined)["outline"];
    REQUIRE(outline.size() == 4);
    CHECK(outline.at(0).find("length")->asDouble() == 1);
    REQUIRE(outline.at(0).find("ring"));
    CHECK(outline.at(0).find("ring")->asDouble() == 1.5);  // 80 holds the C, 63 lets it go
    CHECK_FALSE(outline.at(1).find("ring"));

    edit(source, R"([{"op":"cc.set","number":64,"points":[{"beat":1.5,"value":100}]}])");
    CHECK(get(it)["part"]["status"].asString() == "changed");
    const auto first = active(it);
    send("music.write", ref(it));
    REQUIRE(active(it) != first);
    CHECK(midi(active(it)).sequence.controls == played);
    CHECK(get(it)["part"]["status"].asString() == "changed");

    auto refresh = ref(it);
    refresh["part"] = source;
    send("music.write", refresh);
    CHECK(get(it)["part"]["status"].asString() == "current");
    CHECK(cc(it, 64) == Points{{0, 127}, {960, 80}, {1440, 100}, {2880, 0}});
    outline = send("music.check", outlined)["outline"];
    REQUIRE(outline.at(0).find("ring"));
    CHECK(outline.at(0).find("ring")->asDouble() == 3);
    CHECK(midi(first).sequence.controls == played);
}
