// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <algorithm>
#include <memory>
#include "music/music_fixture.h"
#include "music/music_jobs.h"
#include "supple/audio/audio_file.h"
#include "supple/model/follow.h"

namespace {
using namespace supple;
using namespace music_fixture;

TEST_CASE("music part: default placement, speed, chased note and final gate use the visible item") {
    Rig r;
    r.run(
        "music.write",
        R"x({"track":"tr_1","position":8,"length":4,"source":"note(0,67,1) note(1,60,1) note(2,72,2,35,2)"})x");
    r.run("take.set", R"({"take":"tk_1","start_offset":0.5,"playrate":2})");
    r.run("item.set", R"({"item":"it_1","length":3,"mute":true,"loop":true})");
    auto q = r.run("music.check", R"x({"part":"it_1","source":"note(part())","outline":true})x");
    CHECK(q["position"] == 8.);
    CHECK(q["length"] == 3.);
    CHECK(q["part"]["length"] == 3.);
    CHECK(q["part"]["status"] == "current");
    REQUIRE(q["outline"].size() == 6);
    const auto notes = q["outline"];
    const std::array<double, 6> starts{0, .25, .75, 1.75, 2.25, 2.75},
        gates{.25, .5, 1, .5, .5, .25};
    for (size_t i = 0; i < starts.size(); ++i) {
        CHECK(notes.at(i).find("beat")->asDouble() == starts[i]);
        CHECK(notes.at(i).find("length")->asDouble() == gates[i]);
    }
    CHECK(notes.at(5).find("channel")->asInt() == 2);
    CHECK(notes.at(5).find("velocity")->asDouble() == doctest::Approx(35. / 127));
    auto fresh = r.run("music.check",
                       R"x({"part":"it_1","source":"note(part())","length":4,"position":12})x");
    CHECK(fresh["position"] == 12.);
    CHECK(fresh["length"] == 4.);
    CHECK(fresh["part"] == q["part"]);
    r.run("item.split", R"({"item":"it_1","at":9.5})");
    auto cut = r.run("music.check", R"x({"part":"it_2","source":"note(part())","outline":true})x");
    CHECK(cut["position"] == 9.5);
    CHECK(cut["length"] == 1.5);
    REQUIRE(cut["outline"].size() == 4);
    CHECK(cut["outline"].at(0).find("beat")->asDouble() == 0.);
    CHECK(cut["outline"].at(0).find("length")->asDouble() == .25);
}

TEST_CASE("music part: the default span includes the last gate rounded to a MIDI tick") {
    Rig r;
    r.run("music.write", R"x({"track":"tr_1","source":"note(0,60,4)"})x");
    r.run("item.set", R"({"item":"it_1","length":3.99975})");
    auto q = r.run("music.check", R"x({"part":"it_1","source":"note(part())"})x");
    CHECK(q["length"] == 4.);
    CHECK(q["part"]["length"] == 4.);
}

TEST_CASE("music part: a maximum length under tempo changes is rounded in ticks") {
    Rig r;
    r.run("tempo.set",
          R"({"points":[{"beat":0,"bpm":120},{"beat":13,"bpm":87.3},{"beat":40,"bpm":171.9}]})");
    r.run("music.write",
          R"x({"track":"tr_1","position":1442.43,"length":4096,"source":"note(0,60,1)"})x");
    auto result = r.run("music.check", R"x({"part":"it_1","source":"note(part())"})x");
    CHECK(result["part"]["length"] == 4096.);
    CHECK(result["length"] == 4096.);
}

TEST_CASE("music part: starting between downbeats keeps both local and project bar positions") {
    Rig r;
    r.run(
        "music.write",
        R"x({"track":"tr_1","position":5.5,"source":"note(0,60,.25) note(2,62,.25) note(3,64,.25)"})x");
    auto check = r.run(
        "music.check",
        R"x({"part":"it_1","source":"local a=part() local b,t=song_bar(a[3].beat) assert(b==3 and t==.5 and a[3].bar==1 and a[3].beat_in_bar==3) note(a)"})x");
    CHECK(check["events"] == 3);
}

TEST_CASE("music part: only a library program marked for a part inherits its length") {
    Rig r;
    r.run("music.write", R"x({"track":"tr_1","position":2,"length":4,"source":"note(0,60,1)"})x");
    r.run("music.library.save", R"x({"name":"Fixed","length":8,"source":"note(0,60,8)"})x");
    r.run("music.library.save",
          R"x({"name":"Flexible","length":8,"uses_part":true,"source":"note(part())"})x");
    auto fixed = r.run("music.check", R"({"library":"Fixed","part":"it_1"})");
    CHECK(fixed["length"] == 8.);
    CHECK(fixed["position"] == 2.);
    CHECK(r.run("music.check", R"({"library":"Flexible","part":"it_1"})")["length"] == 4.);
    CHECK(r.run("music.check", R"({"library":"Flexible","part":"it_1","length":6})")["length"] ==
          6.);
}

TEST_CASE("music part: following changes the key from pass to pass and leaves drum channel alone") {
    Rig r;
    r.run("key.set", R"({"at":0,"tonic":"C","scale":"major"})");
    r.run("key.set", R"({"at":4,"tonic":"D","scale":"major"})");
    r.run("music.write", R"x({"track":"tr_1","source":"note(0,60,1) note(2,36,.25,95,10)"})x");
    r.run("midi.edit", R"({"item":"it_1","ops":[
        {"op":"poly_pressure.set","pitch":60,"points":[{"beat":0.5,"value":70}]},
        {"op":"poly_pressure.set","pitch":36,"channel":10,"points":[{"beat":2,"value":50}]}]})");
    r.run("take.set", R"({"take":"tk_1","context":"1: key C major ~:w","follow":"key"})");
    r.run("item.set", R"({"item":"it_1","length":8,"loop":true})");
    auto res = r.run("music.write", R"x({"part":"it_1","new_track":true,
        "source":"note(part()) midi_control(part_controls())"})x");
    auto written = r.run("midi.notes", R"({"item":"it_2","poly_pressure":true})");
    std::vector<std::int64_t> pressed;  // with the notes, pass by pass
    for (const auto& point : written["poly_pressure"].asArray())
        pressed.push_back(point.find("pitch")->asInt());
    CHECK(pressed == std::vector<std::int64_t>{60, 36, 62, 36});
    auto notes = written["notes"];
    REQUIRE(notes.size() == 4);
    for (size_t i = 0; i < 4; ++i)
        CHECK(notes.at(i).find("pitch")->asInt() == std::array<int, 4>{60, 36, 62, 36}[i]);
    auto hash = res["part"]["hash"];
    r.run("key.set", R"({"at":4,"tonic":"F"})");
    auto kept = r.run("music.check", R"({"item":"it_2","outline":true})");
    CHECK(kept["part"]["status"] == "changed");
    CHECK(kept["part"]["hash"] == hash);
    CHECK(kept["outline"].at(2).find("pitch")->asInt() == 62);
    auto now = r.run("music.check", R"({"item":"it_2","part":"it_1","outline":true})");
    CHECK(now["part"]["hash"] != hash);
    CHECK(now["outline"].at(2).find("pitch")->asInt() == 65);
}

TEST_CASE("music part: controllers unroll and the phrase answers after the pedal") {
    Rig r;
    r.run("music.write", R"x({"track":"tr_1","length":2,"source":"note(0,60,.25)"})x");
    r.run(
        "midi.edit",
        R"({"item":"it_1","ops":[{"op":"cc.set","number":64,"points":[{"beat":0.1,"value":127},{"beat":1.5,"value":0}]}]})");
    r.run("item.set", R"({"item":"it_1","length":4,"loop":true})");
    auto q = r.run(
        "music.check",
        R"x({"part":"it_1","source":"for _,n in ipairs(part()) do note(n.beat+n.ring,n.key+12,.25) end report('damper',part_controls())","outline":true})x");
    REQUIRE(q["part"]["controls"].asInt() == 4);
    REQUIRE(q["report"]["damper"].size() == 4);
    CHECK(q["report"]["damper"].at(2).find("beat")->asDouble() == doctest::Approx(2.1));
    REQUIRE(q["outline"].size() == 2);
    CHECK(q["outline"].at(0).find("beat")->asDouble() == 1.5);
    CHECK(q["outline"].at(1).find("beat")->asDouble() == 3.5);
    r.run("item.split", R"({"item":"it_1","at":0.125})");
    auto cut = r.run(
        "music.check",
        R"x({"part":"it_2","source":"for _,n in ipairs(part()) do note(n.beat,n.key,n.ring) end","outline":true})x");
    // The pedal went down before the cut, and still holds the piece's first note.
    CHECK(cut["part"]["controls"].asInt() == 4);
    CHECK(cut["outline"].at(0).find("length")->asDouble() == 1.375);
    CHECK(cut["outline"].at(1).find("length")->asDouble() == 1.5);
}

TEST_CASE("music part: exclude system-exclusive data and keep one tick for a zero gate") {
    Rig r;
    r.run("music.write", R"x({"track":"tr_1","length":1,"source":"note(.5,62,.125)"})x");
    const auto id = *r.app->head().takes.find(*model::Id::parse("tk_1"))->source;
    const auto edit = requireValue(r.app->beginTransaction(origin, "events"));
    r.app->txn().modify<model::MidiSource>(id, [](auto& src) {
        src.sequence.notes.front().length = 0;
        src.sequence.notes.front().offVelocity = 70;
        src.sequence.sysex = {{400, {0xf0, 1, 2, 0xf7}}};
    });
    REQUIRE(r.app->commitTransaction(edit));
    r.run("item.set", R"({"item":"it_1","length":3,"loop":true})");
    auto result =
        r.run("music.write", R"x({"new_track":true,"source":"note(part())","part":"it_1"})x");
    CHECK(result["part"]["ignored_sysex"] == 3);
    const auto& head = r.app->head();
    const auto* take = head.takes.find(*model::Id::parse(result["take"].asString()));
    REQUIRE(take->music->part);
    const auto& seq = take->music->part->sequence;
    CHECK(seq.sysex.empty());
    REQUIRE(seq.notes.size() == 3);
    CHECK(seq.notes[0].length == 1);
    CHECK(seq.notes[1].offVelocity == 70);
    CHECK(head.midi.find(*take->source)->sequence == seq);
}

TEST_CASE("music part: knob turns stay behind and each sounding note that had them is counted") {
    Rig r;
    r.run("music.write", R"x({"track":"tr_1","length":2,"source":"note(0,60,.5) note(1,64,.5)"})x");
    const auto id = *r.app->head().takes.find(*model::Id::parse("tk_1"))->source;
    const auto edit = [&](auto change) {
        const auto txn = requireValue(r.app->beginTransaction(origin, "turns"));
        r.app->txn().modify<model::MidiSource>(id, [&](auto& src) {
            change(src.sequence.notes);
            src.sequence.canonicalize();
        });
        REQUIRE(r.app->commitTransaction(txn));
    };
    const auto mouth = std::make_shared<const midi::Knob>(midi::Knob{"mouth", "Mouth", 0, 1});
    // Two singers on C4 with different vowels are one plain note.
    edit([&](auto& notes) {
        notes.push_back(notes.front());
        notes.front().turns = {{mouth, .25}};
        notes.back().turns = {{mouth, -.5}};
    });
    REQUIRE(r.app->head().midi.find(id)->sequence.notes.size() == 3);
    r.run("item.set", R"({"item":"it_1","length":4,"loop":true})");

    auto result =
        r.run("music.write", R"x({"new_track":true,"source":"note(part())","part":"it_1"})x");
    const auto hash = result["part"]["hash"];
    CHECK(result["part"]["status"] == "current");
    CHECK(result["part"]["notes"] == 4);
    CHECK(result["part"]["ignored_turns"] == 4);
    const auto taken = *model::Id::parse(result["take"].asString());
    {
        const auto& head = r.app->head();
        const auto* take = head.takes.find(taken);
        REQUIRE(take->music->part);
        CHECK(take->music->part->ignoredTurns == 4);
        const auto& seq = take->music->part->sequence;
        REQUIRE(seq.notes.size() == 4);
        for (std::size_t i = 0; i < seq.notes.size(); ++i) {
            CHECK(seq.notes[i].turns.empty());
            CHECK(seq.notes[i].start == static_cast<std::int64_t>(i) * 960);
            CHECK(seq.notes[i].pitch == (i % 2 ? 64 : 60));
        }
        CHECK(head.midi.find(*take->source)->sequence == seq);
        const auto& original = head.midi.find(id)->sequence.notes;
        CHECK(std::count_if(original.begin(), original.end(),
                            [](const auto& n) { return !n.turns.empty(); }) == 2);
    }

    // The saved count stays with the saved reading. A turn alone does
    // not change the plain performance, a pitch does.
    const auto kept = json::writeCompact(Value::object({{"item", result["item"]}}));
    const auto saved = [&](const char* status) {
        auto part = r.run("music.get", kept)["part"];
        CHECK(part["status"].asString() == status);
        CHECK(part["hash"] == hash);
        CHECK(part["ignored_turns"] == 4);
    };
    saved("current");
    edit([&](auto& notes) { notes.back().turns = {{mouth, .75}}; });
    saved("current");
    auto fresh = r.run("music.check", R"x({"part":"it_1","source":"note(part())"})x");
    CHECK(fresh["part"]["hash"] == hash);
    CHECK(fresh["part"]["ignored_turns"] == 6);
    edit([](auto& notes) {
        for (auto& n : notes) n.turns.clear();
    });
    saved("current");
    fresh = r.run("music.check", R"x({"part":"it_1","source":"note(part())"})x");
    CHECK(fresh["part"]["hash"] == hash);
    CHECK_FALSE(fresh["part"].find("ignored_turns"));
    auto borrowed =
        r.run("music.check", json::writeCompact(Value::object(
                                 {{"part", "saved:" + taken.str()}, {"source", "note(part())"}})));
    CHECK(borrowed["part"]["ignored_turns"] == 4);
    edit([](auto& notes) { notes.back().pitch = 65; });
    saved("changed");
}

TEST_CASE("music part: the same part drives the timbre of an exported voice and a tapped strike") {
    Rig r;
    r.run("music.write", R"x({"track":"tr_1","length":2,"source":"note(0,67,1)"})x");
    auto args =
        Value::object({{"part", "it_1"},
                       {"source",
                        "local a=part() local "
                        "v=instrument('Seed',sine(pitch)+.18*sine(hz(a[1].key))) play(v,a)"}});
    auto script = r.run("music.instrument", json::writeCompact(args));
    const auto hash = script["part"]["hash"];
    auto trace = args;
    trace["event"] = 1;
    auto path = r.run("music.trace", json::writeCompact(trace));
    CHECK(path["part"]["hash"] == hash);
    REQUIRE(path["stages"].size() > 0);
    trace["preview"] = false;
    trace["include_audio"] = false;
    auto note = r.run("music.preview", json::writeCompact(trace));
    CHECK(note["part"]["hash"] == hash);
    CHECK(note["peak"].asDouble() > .05);
    args["expect_part_hash"] = hash;
    r.run("midi.edit", R"({"item":"it_1","ops":[{"op":"move","notes":[0],"semitones":2}]})");
    CHECK(requireError(r.call("music.instrument", json::writeCompact(args))).code == "music.stale");
    args["part"] = "none";
    CHECK(requireError(r.call("music.check", json::writeCompact(args))).code == "music.stale");
}

TEST_CASE("music part: bound type, references and repeated passes are checked before writing") {
    Rig r;
    r.run("music.write", R"x({"track":"tr_1","source":"emit(sine(240),0,1)"})x");
    auto req = Value::object({{"part", "it_1"}, {"source", "note(part())"}, {"new_track", true}});
    auto version = r.app->head().version;
    for (auto label :
         {"it_1", "it_999", "tr_1", "saved:it_1", "saved:tk_1", "../notes.mid", "none"}) {
        req["part"] = label;
        auto error = requireError(r.call("music.write", json::writeCompact(req)));
        CHECK(error.code == "music.part");
        CHECK_FALSE(error.hint.empty());
        CHECK(r.app->head().version == version);
    }
    r.run("music.write", R"x({"track":"tr_1","source":"note(0,60,.125)","length":0.25})x");
    r.run("item.set", R"({"item":"it_2","length":1024.25,"loop":true})");
    auto tooMany =
        requireError(r.call("music.check", R"x({"source":"note(part())","part":"it_2"})x"));
    CHECK(tooMany.code == "music.part");
    CHECK(tooMany.message.find("4096") != std::string::npos);
    r.run("item.set", R"({"item":"it_2","length":1024})");
    auto edge = r.run("music.check", R"x({"source":"note(part())","part":"it_2"})x");
    CHECK(edge["events"] == 4096);
}

TEST_CASE("music part: only a request for a fresh reading depends on later item changes") {
    for (const bool fresh : {false, true}) {
        music_fixture::PendingJobs queued;
        Rig r(queued.options());
        music_fixture::PendingJobs::Hold hold{queued};
        r.run("music.write", R"x({"track":"tr_1","source":"note(0,66,.5)"})x");
        r.run("music.write", R"x({"new_track":true,"part":"it_1","source":"note(part())"})x");
        auto args = Value::object({{"item", "it_2"}, {"job", true}});
        if (fresh) args["part"] = "it_1";
        auto j = r.run("music.write", json::writeCompact(args));
        hold.finish();
        r.run("midi.edit", R"({"item":"it_1","ops":[{"op":"move","notes":[0],"semitones":1}]})");
        const auto before = r.app->head().version;
        auto result = r.run("job.wait", json::writeCompact(j));
        if (fresh) {
            CHECK(result["status"] == "failed");
            CHECK(result["error"]["code"] == "music.stale");
            CHECK(r.app->head().version == before);
        } else {
            CHECK(result["status"] == "done");
            auto reply = r.run("music.get", R"({"item":"it_2"})");
            CHECK(reply["part"]["status"] == "changed");
            CHECK(r.run("midi.notes", R"({"item":"it_2"})")["notes"].at(0).find("pitch")->asInt() ==
                  66);
        }
    }
}
}  // namespace
