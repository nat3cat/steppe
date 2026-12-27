// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What a branch removed takes along what was on it, but nothing that main has put there since. What
// main has removed too is no conflict.
#include <algorithm>
#include <string>
#include <vector>

#include "edits/branched_host.h"
#include "engine_fixture.h"

using engine_fixture::EngineRegistry;
using namespace warp_test;

namespace {

struct Case {
    Calls both, main;
    Call removal;
    const char* lost;  // what main put there
};

const std::vector<Case> kCases = {
    {{},
     {{"item.add", R"({"track":"tr_1","position":8,"length":4})"}},
     {"track.remove", R"({"track":"tr_1"})"},
     "it_2"},
    {{{"item.move", R"({"item":"it_1","track":"tr_2"})"}},
     {{"item.move", R"({"item":"it_1","track":"tr_1"})"}},
     {"track.remove", R"({"track":"tr_1"})"},
     "it_1"},
    {{{"track.add", R"({"type":"buss"})"}},
     {{"route.add", R"({"from":"tr_1","to":"tr_3"})"}},
     {"track.remove", R"({"track":"tr_3"})"},
     "sd_1"},
    {{}, {{"rack.add", R"({"track":"tr_1"})"}}, {"track.remove", R"({"track":"tr_1"})"}, "tr_1"},
    {{},
     {{"env.add", R"({"track":"tr_1","param":"volume","points":[{"beat":0,"value":-6}]})"}},
     {"track.remove", R"({"track":"tr_1"})"},
     "en_1"},
    {{{"scene.add", "{}"}},
     {{"clip.add", R"({"track":"tr_1","scene":"sc_1"})"}},
     {"track.remove", R"({"track":"tr_1"})"},
     "cl_1"},
    {{{"scene.add", "{}"}},
     {{"clip.add", R"({"track":"tr_1","scene":"sc_1"})"}},
     {"scene.remove", R"({"scene":"sc_1"})"},
     "cl_1"},
    {{{"fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.gain"})"}},
     {{"env.add", R"({"fx":"fx_1","param":"gain","points":[{"beat":0,"value":-6}]})"}},
     {"fx.remove", R"({"fx":"fx_1"})"},
     "en_1"},
    {{},
     {{"fx.add", R"({"take":"tk_1","plugin":"com.suppleaudio.test.gain"})"}},
     {"item.remove", R"({"item":"it_1"})"},
     "tk_1"},
    {{{"rack.add", R"({"track":"tr_1"})"}, {"module.add", R"({"rack":"rk_1","type":"in"})"}},
     {{"cable.add", R"({"from":"mo_2.l","to":"mo_1.l"})"}},
     {"module.remove", R"({"module":"mo_2"})"},
     "cb_1"},
    {{{"rack.add", R"({"track":"tr_1"})"}},
     {{"module.add", R"({"rack":"rk_1","type":"in"})"}},
     {"rack.remove", R"({"rack":"rk_1"})"},
     "mo_2"},
};

const Call kNoItem{"item.remove", R"({"item":"it_1"})"};
const Call kNoTrack{"track.remove", R"({"track":"tr_1"})"};
const Call kAnotherTake{"take.add", R"({"item":"it_1","from":"tk_1"})"};
const Call kBuss{"track.add", R"({"type":"buss"})"};
const Call kGain{"fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.gain"})"};
const Call kGainLane{"env.add", R"({"fx":"fx_1","param":"gain","points":[{"beat":0,"value":-6}]})"};
const Call kSecondItem{"item.add", R"({"track":"tr_1","position":8,"length":4})"};
const Call kThirdItem{"item.add", R"({"track":"tr_1","position":16,"length":4})"};

// Both sides removed something. The branch's steps make of main what `rest` does there.
struct Agreed {
    const char* what;
    Calls both, main, idea, rest;
};
const std::vector<Agreed> kAgreed = {
    {"a track with all that is on it",
     {kGain, kGainLane, kAnotherTake, kBuss, {"route.add", R"({"from":"tr_1","to":"tr_3"})"}},
     {kNoTrack},
     {kNoTrack},
     {}},
    {"an item", {}, {kNoItem}, {kNoItem}, {}},
    {"a plug-in with its automation",
     {kGain, kGainLane},
     {{"fx.remove", R"({"fx":"fx_1"})"}},
     {{"fx.remove", R"({"fx":"fx_1"})"}},
     {}},
    {"the take that is heard",
     {kAnotherTake, kAnotherTake},
     {{"take.remove", R"({"take":"tk_1"})"}},
     {{"take.remove", R"({"take":"tk_1"})"}},
     {}},
    {"the take that is heard, after which main chose another",
     {kAnotherTake, kAnotherTake},
     {{"take.remove", R"({"take":"tk_1"})"}, {"take.activate", R"({"item":"it_1","take":"tk_3"})"}},
     {{"take.remove", R"({"take":"tk_1"})"}},
     {}},
    {"a marker and a region",
     {{"marker.add", R"({"pos":4})"}, {"region.add", R"({"start":0,"end":4})"}},
     {{"region.remove", R"({"id":"rg_1"})"}, {"marker.remove", R"({"id":"mk_1"})"}},
     {{"marker.remove", R"({"id":"mk_1"})"}, {"region.remove", R"({"id":"rg_1"})"}},
     {}},
    {"a cable, and the module it goes to",
     {{"rack.add", R"({"track":"tr_1"})"},
      {"module.add", R"({"rack":"rk_1","type":"vca"})"},
      {"module.add", R"({"rack":"rk_1","type":"lfo"})"},
      {"cable.add", R"({"from":"mo_3.out","to":"mo_2.level"})"}},
     {{"module.remove", R"({"module":"mo_2"})"}},
     {{"cable.remove", R"({"cable":"cb_1"})"}, {"module.remove", R"({"module":"mo_2"})"}},
     {}},
    {"a modulation, and the plug-in that it moves",
     {kGain, {"modulate", R"({"target":{"fx":"fx_1","param":"gain"},"source":"lfo"})"}},
     {{"modulation.remove", R"({"modulation":"mr_1"})"}},
     {{"fx.remove", R"({"fx":"fx_1"})"}},
     {{"fx.remove", R"({"fx":"fx_1"})"}}},
    {"what no command names by its id, and main has put another there",
     {{"timesig.set", R"({"bar":5,"meter":"3/4"})"}, {"chord.set", R"({"at":4,"symbol":"Cm7"})"}},
     {{"timesig.remove", R"({"bar":5})"},
      {"chord.remove", R"({"at":4})"},
      {"chord.set", R"({"at":4,"symbol":"Bb"})"}},
     {{"timesig.remove", R"({"bar":5})"}, {"chord.remove", R"({"at":4})"}},
     {}},
    {"an item of a track that main has removed", {}, {kNoTrack}, {kNoItem}, {}},
    {"a track with an item that main has removed", {}, {kNoItem}, {kNoTrack}, {kNoTrack}},
    {"an item with a take that main has removed",
     {kAnotherTake},
     {{"take.remove", R"({"take":"tk_2"})"}},
     {kNoItem},
     {kNoItem}},
    {"a track with a plug-in that main has removed",
     {kGain, kGainLane},
     {{"fx.remove", R"({"fx":"fx_1"})"}},
     {kNoTrack},
     {kNoTrack}},
    {"several items in one step, of which main has removed one",
     {kSecondItem, kThirdItem},
     {{"item.remove", R"({"item":"it_2"})"}},
     {{"batch", R"({"steps":[{"command":"item.remove","args":{"item":"it_1"}},
                               {"command":"item.remove","args":{"item":"it_2"}},
                               {"command":"item.remove","args":{"item":"it_3"}}]})"}},
     {kNoItem, {"item.remove", R"({"item":"it_3"})"}}},
    {"an item in a step that does more",
     {},
     {kNoItem},
     {{"batch", R"({"steps":[
         {"command":"item.remove","args":{"item":"it_1"}},
         {"command":"track.add","args":{"name":"New","color":"red"}},
         {"command":"item.add","args":{"track":"tr_3","position":4,"length":2}},
         {"command":"track.set","args":{"track":"tr_2","mute":true}}]})"}},
     {{"track.add", R"({"name":"New","color":"red"})"},
      {"item.add", R"({"track":"tr_3","position":4,"length":2})"},
      {"track.set", R"({"track":"tr_2","mute":true})"}}},
    {"an item in a step that made another, which went later but for its half",
     {},
     {kNoItem},
     {{"batch", R"({"steps":[{"command":"item.remove","args":{"item":"it_1"}},
                               {"command":"item.add","args":{"track":"tr_1","position":8,"length":4}}]})"},
      {"item.split", R"({"item":"it_2","at":10})"},
      {"item.remove", R"({"item":"it_2"})"}},
     {kSecondItem,
      {"item.split", R"({"item":"it_2","at":10})"},
      {"item.remove", R"({"item":"it_2"})"}}},
    {"an item with those linked to it, of which main has removed the one",
     {{"item.add", R"({"track":"tr_2","position":0,"length":4})"},
      {"group.add", R"({"name":"Edit","members":["tr_1","tr_2"],"links":["edit"]})"}},
     {{"item.remove", R"({"item":"it_1","bypass_groups":true})"}},
     {kNoItem},
     {{"item.remove", R"({"item":"it_2","bypass_groups":true})"}}},
    {"a track of a group, of which the branch removed another as well",
     {{"track.add", "{}"},
      {"group.add", R"({"name":"G","members":["tr_1","tr_2","tr_3"],"links":["volume"]})"}},
     {kNoTrack},
     {{"batch", R"({"steps":[{"command":"track.remove","args":{"track":"tr_1"}},
                               {"command":"track.remove","args":{"track":"tr_2"}}]})"}},
     {{"track.remove", R"({"track":"tr_2"})"}}},
    {"a track whose rack another one hears",
     {{"rack.add", R"({"track":"tr_1"})"},
      {"track.set", R"({"track":"tr_2","record_rack":"mo_1"})"}},
     {kNoTrack},
     {kNoTrack},
     {}},
    {"an item that each has changed before",
     {},
     {{"item.set", R"({"item":"it_1","mute":true})"}, kNoItem},
     {{"item.set", R"({"item":"it_1","gain_db":-3})"},
      kAnotherTake,
      {"item.split", R"({"item":"it_1","at":2})"},
      kNoItem,
      {"item.remove", R"({"item":"it_2"})"}},
     {}},
    {"a track that the branch has filled before",
     {kBuss},
     {kNoTrack},
     {kSecondItem,
      kGain,
      kGainLane,
      {"rack.add", R"({"track":"tr_1"})"},
      {"route.add", R"({"from":"tr_1","to":"tr_3"})"},
      kNoTrack},
     {}},
};

}  // namespace

TEST_CASE("a removal on a branch does not take away what main has put on it since") {
    for (std::size_t k = 0; k < kCases.size(); ++k)
        for (const bool turned : {false, true}) {
            const Case& c = kCases[k];
            CAPTURE(k);
            CAPTURE(turned);
            Branched h;
            h.run("track.add");
            h.all(c.both);
            h.run("branch.create", R"({"name":"idea"})");
            h.run(c.removal.command, c.removal.args);
            h.on("main");
            h.all(c.main);
            const auto before = h.app->versions().headVersion("main");
            // The other way it is refused as well: there it has nothing to be on.
            const auto refused = h.bus->execute(
                {"branch.merge",
                 json::parse(turned ? R"({"from":"main","into":"idea"})" : R"({"from":"idea"})")
                     .value(),
                 {cmd::Origin::Type::Test, "warp", {}}});
            REQUIRE_FALSE(refused);
            CAPTURE(refused.error().toString());
            CHECK(refused.error().code == "branch.conflict");
            if (turned) continue;
            REQUIRE(refused.error().details.size() == 1);
            const auto& why = refused.error().details[0];
            CHECK(why.code == "merge.concurrent_edit");
            CHECK(why.message.starts_with(std::string(c.lost) + " "));
            CHECK(h.app->versions().headVersion("main") == before);
        }
}

TEST_CASE("what both sides have removed is no conflict") {
    for (const Agreed& c : kAgreed) {
        CAPTURE(std::string(c.what));
        Branched merged, direct;
        for (Branched* h : {&merged, &direct}) {
            h->run("track.add");
            h->all(c.both);
        }
        merged.branch();
        merged.all(c.idea);
        // It goes on, with objects of its own.
        merged.all(
            {{"track.add", R"({"name":"Later","color":"red"})"}, {"marker.add", R"({"pos":9})"}});
        merged.on("main");
        merged.all(c.main);
        merged.merge();
        direct.all(c.main);
        direct.all(c.rest);
        direct.all(
            {{"track.add", R"({"name":"Later","color":"red"})"}, {"marker.add", R"({"pos":9})"}});
        CHECK(merged.differs(direct) == "");
    }
}

TEST_CASE("what one side removed and the other goes on using is a conflict") {
    struct Used {
        const char* what;
        Calls main, idea;
        const char* why;
    };
    const std::vector<Used> cases = {
        {"half of an item that main has removed",
         {kNoItem},
         {{"item.split", R"({"item":"it_1","at":2})"}, kNoItem},
         "it_1 was removed on main"},
        {"an item that the branch took off the track before it removed that",
         {kNoTrack},
         {{"item.move", R"({"item":"it_1","track":"tr_2"})"}, kNoTrack},
         "it_1 was removed on main"},
        {"an item that main has moved",
         {{"item.move", R"({"item":"it_1","position":8})"}},
         {kNoTrack},
         "it_1 was changed on main"},
    };
    for (const Used& c : cases) {
        CAPTURE(std::string(c.what));
        Branched h;
        h.run("track.add");
        h.branch();
        h.all(c.idea);
        h.on("main");
        h.all(c.main);
        const auto before = h.app->versions().headVersion("main");
        const Error error = requireError(h.call("branch.merge", R"({"from":"idea"})"));
        CAPTURE(error.toString());
        CHECK(error.code == "branch.conflict");
        CHECK(std::ranges::any_of(error.details, [&](const Error& e) {
            return e.code == "merge.concurrent_edit" && e.message.starts_with(c.why);
        }));
        CHECK(h.app->versions().headVersion("main") == before);
    }
}

TEST_CASE("a take taken out of an item leaves none there when main has removed the other") {
    Branched h;
    h.all({kAnotherTake});
    h.branch();
    h.all({{"take.extract", R"({"take":"tk_2","position":8})"},
           {"item.set", R"({"item":"it_2","gain_db":-3})"}});
    h.on("main");
    h.run("take.remove", R"({"take":"tk_1"})");
    h.merge();
    REQUIRE(h.app->head().items.size() == 1);
    const auto& item = *h.app->head().items.begin();
    CHECK(item.id == Id{Kind::Item, 2});
    CHECK(item.value->position == 8);
    CHECK(item.value->gainDb == -3);
    CHECK(item.value->takes == std::vector<Id>{{Kind::Take, 2}});
}

TEST_CASE("removals that both sides have made go through further merges, undo and a file") {
    for (const bool reopened : {false, true}) {
        CAPTURE(reopened);
        Branched h;
        h.all({{"track.add", "{}"},
               {"item.add", R"({"track":"tr_2","position":0,"length":4})"},
               {"group.add", R"({"name":"Edit","members":["tr_1","tr_2"],"links":["edit"]})"},
               {"marker.add", R"({"pos":4})"},
               {"branch.create", R"({"name":"late","switch":false})"}});
        h.branch();
        // The one takes the linked one along, which stays on main.
        h.all({kNoItem, {"marker.remove", R"({"id":"mk_1"})"}, {"marker.add", R"({"pos":9})"}});
        h.on("main");
        h.all({{"item.remove", R"({"item":"it_1","bypass_groups":true})"},
               {"marker.remove", R"({"id":"mk_1"})"}});
        const auto before = h.app->head();
        h.merge();
        CHECK(h.app->head().items.empty());
        CHECK(h.app->head().markers.size() == 1);
        h.all({{"history.undo", "{}"}, {"history.undo", "{}"}, {"history.undo", "{}"}});
        CHECK(model::diff(before, h.app->head()).empty());
        h.all({{"history.redo", "{}"}, {"history.redo", "{}"}, {"history.redo", "{}"}});
        CHECK(h.app->head().items.empty());
        if (reopened) h.reopen();
        // A third branch gets both removals from main, and the branch nothing that it has.
        h.on("late");
        h.run("track.set", R"({"track":"tr_1","mute":true})");
        h.merge("main", "late");
        CHECK(h.app->head().items.empty());
        CHECK(h.app->head().markers.size() == 1);
        h.on("idea");
        h.run("track.set", R"({"track":"tr_1","name":"Went on"})");
        h.merge("late", "idea");
        h.merge();
        CHECK(h.app->head().items.empty());
        CHECK(h.app->head().markers.size() == 1);
        CHECK(h.app->head().tracks.find({Kind::Track, 1})->name == "Went on");
        CHECK(h.app->head().tracks.find({Kind::Track, 1})->mute);
    }
}

TEST_CASE("a removed copy that main never had goes where another branch has it") {
    enum class Saved : std::uint8_t { No, WithHistory, Without };
    for (const Saved saved : {Saved::No, Saved::WithHistory, Saved::Without})
        for (const bool used : {false, true}) {
            CAPTURE(static_cast<int>(saved));
            CAPTURE(used);
            Branched h;
            h.all({kAnotherTake});
            h.branch();
            h.all({{"item.split", R"({"item":"it_1","at":2})"},
                   {"branch.create", R"({"name":"late","switch":false})"},
                   {"take.remove", R"({"take":"tk_4"})"}});
            h.on("main");
            h.run("take.remove", R"({"take":"tk_2"})");
            h.merge();
            const Id half{Kind::Item, 2}, copy{Kind::Take, 4};
            CHECK(h.app->head().items.find(half)->takes.size() == 1);
            h.on("late");
            h.run(used ? "take.set" : "track.set",
                  used ? R"({"take":"tk_4","gain_db":-3})" : R"({"track":"tr_1","mute":true})");
            if (saved != Saved::No) h.reopen(saved == Saved::WithHistory);
            REQUIRE(h.app->head().takes.contains(copy));
            if (used) {
                const Error error =
                    requireError(h.call("branch.merge", R"({"from":"main","into":"late"})"));
                CAPTURE(error.toString());
                REQUIRE(error.details.size() == 1);
                CHECK(error.details[0].message.starts_with("tk_4 was changed on late"));
                CHECK(h.app->head().takes.contains(copy));
                continue;
            }
            h.merge("main", "late");
            CHECK_FALSE(h.app->head().takes.contains(copy));
            CHECK(h.app->head().items.find(half)->takes == std::vector<Id>{{Kind::Take, 3}});
        }
}
