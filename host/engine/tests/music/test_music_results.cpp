// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// music.check, music.preview and music.trace encode through one typed schema
// each. These tests read real replies back through it: every member the
// engine writes is described, optional members stay optional, and a reply
// missing a required member is refused by name instead of dereferenced.
#include <supple/engine/music_results.h>
#include <supple/test/result.h>
#include <cmath>
#include <limits>
#include "music/music_fixture.h"

using namespace supple;
using namespace engine_fixture;
namespace {
using Value = json::Value;
using namespace music_fixture;
namespace mr = engine::music_results;

constexpr auto kVoices =
    R"json({"length":2,"source":"local x = knob('Ring',.2,.05,.8)\nlocal g = instrument('Glass',sine(pitch)*decay(x),{words={oh={Ring=.1}}})\nlocal k = instrument('Kit',sine(by_key({C2=110,D2=340}))*decay(.05))\nplay(g, phrase('1: C4:q(oh) E4:q r:h'))\nplay(k,1,'C2',1)\nreport('Answer', 42)"})json";

template <class T>
Value roundTrip(const schema::Schema<T>& s, const Value& reply) {
    auto typed = s.decode(reply);
    INFO(json::writeCompact(reply));
    REQUIRE(typed);
    return s.encode(*typed);
}

Value with(Value args, const char* key, Value value) {
    args[key] = std::move(value);
    return args;
}
}  // namespace

TEST_CASE("music results: a full check decodes and encodes back to the same reply") {
    Rig r;
    auto args = requireValue(json::parse(kVoices));
    args["outline"] = true;
    args["at"] = .25;
    args["include_source"] = true;
    const auto reply = requireValue(r.bus->execute({"music.check", args, origin}));
    // Strict decoding: every member the engine wrote is in the schema.
    CHECK(roundTrip(mr::checkSchema(), reply) == reply);
    auto check = requireValue(mr::readCheck(reply));
    CHECK(check.kind == "audio");
    CHECK(check.events == 3);
    REQUIRE(check.outline);
    REQUIRE(check.outline->size() == 3);
    CHECK(check.outline->front().word == std::optional<std::string>("oh"));
    REQUIRE(check.outline->front().turn);
    CHECK(check.outline->front().turn->at("Ring").amount == doctest::Approx(.1));
    CHECK_FALSE(check.outline->at(1).word);
    REQUIRE(check.active);
    CHECK(check.activeCount == 1);
    REQUIRE(check.sourceBeat);
    REQUIRE(check.instrumentKeyboard);
    CHECK(check.instrumentKeyboard->at("Glass").voices > 0);
    REQUIRE(check.instrumentWords);
    CHECK(check.instrumentWords->at("Glass").contains("oh"));
    REQUIRE(check.instrumentKeys);
    CHECK(check.instrumentKeys->at("Kit") == std::vector<int>{36, 38});
    REQUIRE(check.report);
    CHECK((*check.report)["Answer"] == 42);
    CHECK(check.source == args["source"].asString());
    CHECK(check.instrumentNodes.at("Glass") > 0);
    CHECK(check.renderable);
    CHECK_FALSE(check.voiceCosts.empty());
    REQUIRE(check.controls.size() == 1);
    CHECK(check.controls[0].name == "Ring");
    // Members of other requests stay absent rather than empty.
    CHECK_FALSE(check.midiOutline);
    CHECK_FALSE(check.lane);
    CHECK_FALSE(check.buffers);
    CHECK_FALSE(reply.find("midi_outline"));
}

TEST_CASE("music results: a minimal check leaves every optional member out") {
    Rig r;
    const auto reply = r.run("music.check", R"json({"source":"emit(0,0,1)"})json");
    CHECK(roundTrip(mr::checkSchema(), reply) == reply);
    auto check = requireValue(mr::readCheck(reply));
    CHECK_FALSE(check.outline);
    CHECK_FALSE(check.active);
    CHECK_FALSE(check.sourceBeat);
    CHECK_FALSE(check.report);
    CHECK_FALSE(check.instrumentKeyboard);
    CHECK_FALSE(check.input);
    CHECK_FALSE(check.part);
    CHECK_FALSE(check.recipeHash);
    for (const char* member : {"outline", "active", "report", "instrument_words", "part"})
        CHECK_FALSE(reply.find(member));
}

TEST_CASE("music results: MIDI and a drawing carry their own members") {
    Rig r;
    const auto midi =
        r.run("music.check", R"json({"outline":true,"source":"note(0,'C4',1) pedal(0,1)"})json");
    CHECK(roundTrip(mr::checkSchema(), midi) == midi);
    auto notes = requireValue(mr::readCheck(midi));
    CHECK(notes.kind == "midi");
    REQUIRE(notes.midiOutline);
    CHECK_FALSE(notes.midiOutline->empty());
    CHECK(notes.midiControls == static_cast<std::int64_t>(notes.midiOutline->size()));
    REQUIRE(notes.midiLanes);
    CHECK(notes.midiLanes->front().id == "ch1:cc64");

    r.run("env.add", R"({"track":"tr_1","param":"volume","points":[{"beat":0,"value":0}]})");
    const auto lane = r.run(
        "music.check",
        R"json({"env":"en_1","length":4,"at":1,"outline":true,"source":"curve(0,-6) curve(4,0)"})json");
    CHECK(roundTrip(mr::checkSchema(), lane) == lane);
    auto drawing = requireValue(mr::readCheck(lane));
    CHECK(drawing.kind == "automation");
    CHECK(drawing.env == std::optional<std::string>("en_1"));
    REQUIRE(drawing.lane);
    REQUIRE(drawing.lane->profile);
    CHECK(drawing.lane->profile->size() == 257);
    REQUIRE(drawing.points);
    CHECK(drawing.points->size() == 2);
    REQUIRE(drawing.at);
    CHECK(drawing.at->value == doctest::Approx(-4.5));
}

TEST_CASE("music results: a missing or mistyped member is refused by name") {
    Rig r;
    auto reply = r.run("music.check", R"json({"source":"emit(0,0,1)","outline":true})json");
    auto missing = reply;
    missing.asObject().erase("events");
    auto refused = mr::readCheck(missing);
    REQUIRE_FALSE(refused);
    CHECK(refused.error().code == "schema.required");
    CHECK(refused.error().path == "/events");

    auto mistyped = reply;
    mistyped["outline"].asArray().front()["pitch"] = "C4";
    refused = mr::readCheck(mistyped);
    REQUIRE_FALSE(refused);
    CHECK(refused.error().code == "schema.type");
    CHECK(refused.error().path == "/outline/0/pitch");

    // A reader ignores what a newer engine adds. The registered schema does
    // not: the engine itself may only write described members.
    auto newer = reply;
    newer["later"] = true;
    CHECK(mr::readCheck(newer));
    CHECK_FALSE(mr::checkReply().validate(newer));
    CHECK(mr::checkReply().validate(reply));
}

TEST_CASE("music results: a job reply and its finished result use the same schemas") {
    Rig r;
    auto args = requireValue(json::parse(kVoices));
    args["job"] = true;
    const auto ticket = requireValue(r.bus->execute({"music.check", args, origin}));
    CHECK(mr::checkReply().validate(ticket));
    CHECK_FALSE(mr::readCheck(ticket));
    auto finished = r.run("job.wait", json::writeCompact(ticket));
    REQUIRE(finished["status"] == "done");
    const auto& result = finished["result"];
    CHECK(roundTrip(mr::checkSchema(), result) == result);

    args.asObject().erase("job");
    auto trace = with(args, "event", 1);
    trace["job"] = true;
    const auto job = requireValue(r.bus->execute({"music.trace", trace, origin}));
    CHECK(mr::traceReply().validate(job));
    auto traced = r.run("job.wait", json::writeCompact(job));
    REQUIRE(traced["status"] == "done");
    CHECK(roundTrip(mr::traceSchema(), traced["result"]) == traced["result"]);
}

TEST_CASE("music results: previews of a score, an event and a key") {
    Rig r;
    auto args = requireValue(json::parse(kVoices));
    args["preview"] = false;
    const auto score = requireValue(r.bus->execute({"music.preview", args, origin}));
    CHECK(roundTrip(mr::previewSchema(), score) == score);
    auto full = requireValue(mr::readPreview(score));
    REQUIRE(full.path);
    CHECK(full.format == std::optional<std::string>("wav"));
    REQUIRE(full.inlineAudio);
    CHECK(full.inlineAudio->size() == 1);
    CHECK_FALSE(full.solo);
    CHECK_FALSE(full.key);
    CHECK(full.peak > 0);

    const auto solo = requireValue(
        r.bus->execute({"music.preview", with(with(args, "event", 1), "word", ""), origin}));
    CHECK(roundTrip(mr::previewSchema(), solo) == solo);
    auto event = requireValue(mr::readPreview(solo));
    REQUIRE(event.solo);
    CHECK(event.solo->event == 1);
    REQUIRE(event.wordEdit);

    auto keyArgs = with(with(args, "key", 38), "instrument", "Kit");
    keyArgs["hold"] = .05;
    const auto key = requireValue(r.bus->execute({"music.preview", keyArgs, origin}));
    CHECK(roundTrip(mr::previewSchema(), key) == key);
    auto struck = requireValue(mr::readPreview(key));
    CHECK(struck.key == 38);
    CHECK(struck.instrument == std::optional<std::string>("Kit"));
    REQUIRE(struck.keyboard);
    CHECK(struck.kind == "audio");
}

TEST_CASE("music results: a connected trace page with waveforms") {
    Rig r;
    auto args = requireValue(json::parse(kVoices));
    args["event"] = 1;
    args["bins"] = 8;
    args["connections"] = true;
    args["detail"] = true;
    args["limit"] = 3;
    const auto reply = requireValue(r.bus->execute({"music.trace", args, origin}));
    CHECK(roundTrip(mr::traceSchema(), reply) == reply);
    auto trace = requireValue(mr::readTrace(reply));
    CHECK(trace.instrument == "Glass");
    REQUIRE(trace.solo);
    CHECK_FALSE(trace.key);
    CHECK(trace.stages.size() == 3);
    CHECK(trace.next == 4);
    CHECK_FALSE(trace.lines.empty());
    for (const auto& stage : trace.stages) {
        REQUIRE(stage.step);
        REQUIRE(stage.feeds);
        REQUIRE(stage.bins);
        CHECK(stage.bins->size() == 8);
    }

    auto key = args;
    key.asObject().erase("event");
    key["key"] = 36;
    key["instrument"] = "Kit";
    const auto struck = requireValue(r.bus->execute({"music.trace", key, origin}));
    CHECK(roundTrip(mr::traceSchema(), struck) == struck);
    auto keyed = requireValue(mr::readTrace(struck));
    CHECK(keyed.kind == std::optional<std::string>("audio"));
    CHECK(keyed.key == 36);
    CHECK_FALSE(keyed.solo);
}

TEST_CASE("music results: a reading that is not finite is null on the wire") {
    CHECK_FALSE(mr::reading(std::numeric_limits<double>::quiet_NaN()).value);
    CHECK(mr::reading(.5).value == .5);
    mr::TraceHarmonic h{1, 0, mr::reading(std::numeric_limits<double>::infinity())};
    mr::Trace trace;
    trace.instrument = "Glass";
    trace.stages.emplace_back().harmonics = std::vector<mr::TraceHarmonic>{h};
    auto encoded = mr::traceSchema().encode(trace);
    REQUIRE(encoded.find("stages"));
    const auto* bins = encoded.find("stages")->at(0).find("harmonics");
    REQUIRE(bins);
    REQUIRE(bins->at(0).find("level"));
    CHECK(bins->at(0).find("level")->isNull());
    auto back = requireValue(mr::readTrace(encoded));
    CHECK_FALSE(back.stages.at(0).harmonics->at(0).level.value);
}

TEST_CASE("music results: operation names come from the operation table") {
    CHECK(mr::operationName("add") == "Sum");
    CHECK(mr::operationName("lowpass") == "Low-pass");
    CHECK(mr::operationName("by_key") == "Key map");
    CHECK(mr::operationName("t") == "Time");
    // No display name: the GUI falls back to the stage label.
    for (const char* op : {"offset", "knob", "sin", "component", "buffer", "unknown", ""})
        CHECK(mr::operationName(op).empty());
}

TEST_CASE("music results: the reference documents each result and its job form") {
    EngineRegistry registry;
    for (const char* name : {"music.check", "music.preview", "music.trace"}) {
        INFO(name);
        const auto* info = registry.find(name);
        REQUIRE(info);
        const auto* variants = info->resultSchema.find("oneOf");
        REQUIRE(variants);
        REQUIRE(variants->size() == 2);
        const auto& typed = variants->at(0);
        const auto* properties = typed.find("properties");
        REQUIRE(properties);
        CHECK(properties->size() > 10);
        for (const auto& member : properties->asObject()) {
            if (member.key == "warnings") continue;  // the bus describes its own
            INFO(member.key);
            const auto* description = member.value.find("description");
            CHECK((description && !description->asString().empty()));
        }
        CHECK(variants->at(1).find("properties")->find("job"));
    }
}
