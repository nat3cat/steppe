// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Steps of a branch that copy what is there: a split copies the takes of its item, with all that
// is on them. By the time they are merged, main may have more there, or less.
#include <string>
#include <vector>

#include "edits/branched_host.h"

using namespace warp_test;

namespace {

struct Copies : Branched {
    // The items of a branch, with where they are and the gain of each of their takes.
    std::string song(const char* branch) const {
        std::string out;
        const auto& s = *app->versions().head(branch);
        for (const auto& item : s.items) {
            out += std::to_string(static_cast<int>(item.value->position)) + ":";
            for (const Id take : item.value->takes)
                out += " " + std::to_string(static_cast<int>(s.takes.find(take)->gainDb));
            out += "\n";
        }
        return out;
    }
};

struct Case {
    const char* what;
    Calls both, main, step;
    Calls later;      // of the branch, by its names
    Calls laterHere;  // the same by those that main has for its objects
};

const Call kAnotherTake{"take.add", R"({"item":"it_1","from":"tk_1"})"};
const Call kSplit{"item.split", R"({"item":"it_1","at":2})"};
const Call kGain{"fx.add", R"({"take":"tk_1","plugin":"com.suppleaudio.test.gain"})"};
const Call kGainLane{"env.add", R"({"fx":"fx_1","param":"gain","points":[{"beat":0,"value":-6}]})"};
const Call kLane{"env.add", R"({"take":"tk_1","param":"volume",
                                "points":[{"beat":0,"value":-6},{"beat":3,"value":0}]})"};

const std::vector<Case> kCases = {
    {"a split, and another take on main",
     {},
     {kAnotherTake},
     {kSplit},
     {{"item.set", R"({"item":"it_2","mute":true})"},
      {"take.set", R"({"take":"tk_2","gain_db":-3})"}},
     {{"item.set", R"({"item":"it_2","mute":true})"},
      {"take.set", R"({"take":"tk_3","gain_db":-3})"}}},
    {"a split, and a take less on main",
     {kAnotherTake, kAnotherTake},
     {{"take.remove", R"({"take":"tk_2"})"}},
     {kSplit},
     {{"take.set", R"({"take":"tk_6","gain_db":-3})"}},
     {{"take.set", R"({"take":"tk_5","gain_db":-3})"}}},
    {"a split, and another take instead of one on main",
     {kAnotherTake},
     {{"take.remove", R"({"take":"tk_1"})"}, {"take.add", R"({"item":"it_1","from":"tk_2"})"}},
     {kSplit},
     {{"take.set", R"({"take":"tk_4","gain_db":-3})"}},
     {{"take.set", R"({"take":"tk_4","gain_db":-3})"}}},
    {"a split, and automation of the take on main",
     {},
     {kLane},
     {kSplit},
     {{"take.set", R"({"take":"tk_2","gain_db":-3})"}},
     {{"take.set", R"({"take":"tk_2","gain_db":-3})"}}},
    {"a split, and automation less on main",
     {kLane},
     {{"env.remove", R"({"env":"en_1"})"}},
     {kSplit},
     {{"take.set", R"({"take":"tk_2","gain_db":-3})"}},
     {{"take.set", R"({"take":"tk_2","gain_db":-3})"}}},
    {"a split, and a plug-in on the take on main",
     {},
     {kGain, kGainLane},
     {kSplit},
     {{"take.set", R"({"take":"tk_2","gain_db":-3})"},
      {"fx.add", R"({"take":"tk_2","plugin":"com.suppleaudio.test.gain"})"},
      {"fx.set", R"({"fx":"fx_1","label":"Second"})"}},
     {{"take.set", R"({"take":"tk_2","gain_db":-3})"},
      {"fx.add", R"({"take":"tk_2","plugin":"com.suppleaudio.test.gain"})"},
      {"fx.set", R"({"fx":"fx_3","label":"Second"})"}}},
    {"a comp, and another take on main",
     {kAnotherTake},
     {kAnotherTake},
     {{"take.comp", R"({"item":"it_1","spans":[{"from":1,"to":2,"index":1}]})"}},
     {{"item.set", R"({"item":"it_3","mute":true})"}},
     {{"item.set", R"({"item":"it_3","mute":true})"}}},
    {"slices, and another take on main",
     {{"take.hits.set", R"({"take":"tk_1","positions":[0.3,0.8]})"}},
     {kAnotherTake, kLane},
     {{"audio.quantize", R"({"items":["it_1"],"grid":1,"mode":"slice"})"}},
     {},
     {}},
    {"copies of an item, and more on it on main",
     {},
     {kAnotherTake, kLane, kGain, kGainLane},
     {{"item.duplicate", R"({"item":"it_1","to":20})"},
      {"item.paste", R"({"items":[{"item":"it_1","track":"tr_2","position":0},
                                  {"item":"it_1","track":"tr_2","position":8}]})"}},
     {{"item.move", R"({"item":"it_4","position":12})"},
      {"take.set", R"({"take":"tk_3","gain_db":-3})"}},
     {{"item.move", R"({"item":"it_4","position":12})"},
      {"take.set", R"({"take":"tk_5","gain_db":-3})"}}},
    {"the takes of an item apart, and another on main",
     {kAnotherTake},
     {kAnotherTake},
     {{"item.explode-takes", R"({"item":"it_1"})"}},
     {{"track.set", R"({"track":"tr_3","mute":true})"},
      {"item.set", R"({"item":"it_2","mute":true})"}},
     {{"track.set", R"({"track":"tr_3","mute":true})"},
      {"item.set", R"({"item":"it_2","mute":true})"}}},
    {"a copy of a track, and more on it on main",
     {kAnotherTake,
      {"track.add", R"({"type":"buss"})"},
      {"rack.add", R"({"track":"tr_1"})"},
      {"module.add", R"({"rack":"rk_1","type":"vca"})"}},
     {{"take.remove", R"({"take":"tk_2"})"},
      kGain,
      {"fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.gain"})"},
      {"route.add", R"({"from":"tr_1","to":"tr_3"})"},
      {"env.add", R"({"track":"tr_1","param":"volume","points":[{"beat":0,"value":-6}]})"},
      {"module.add", R"({"rack":"rk_1","type":"lfo"})"},
      {"cable.add", R"({"from":"mo_3.out","to":"mo_2.level"})"},
      {"item.add", R"({"track":"tr_1","position":8,"length":4})"}},
     {{"track.duplicate", R"({"tracks":["tr_1"]})"}},
     {{"item.set", R"({"item":"it_2","mute":true})"},
      {"module.set", R"({"module":"mo_4","params":{"level":-6}})"}},
     {{"item.set", R"({"item":"it_3","mute":true})"},
      {"module.set", R"({"module":"mo_5","params":{"level":-6}})"}}},
    {"copies of modules, and a cable between them on main",
     {{"rack.add", R"({"track":"tr_1"})"},
      {"module.add", R"({"rack":"rk_1","type":"vca"})"},
      {"module.add", R"({"rack":"rk_1","type":"lfo"})"}},
     {{"cable.add", R"({"from":"mo_3.out","to":"mo_2.level","amount":3})"}},
     {{"module.duplicate", R"({"modules":["mo_2","mo_3"]})"}},
     {{"cable.add", R"({"from":"mo_5.out","to":"mo_2.level","amount":2})"}},
     {{"cable.add", R"({"from":"mo_5.out","to":"mo_2.level","amount":2})"}}},
    {"a copy of a stretch of automation, and more in it on main",
     {{"env.add", R"({"track":"tr_1","param":"volume","points":[{"beat":0,"value":-6}]})"},
      {"autoitem.add", R"({"env":"en_1","position":4,"length":1})"}},
     {{"autoitem.add", R"({"env":"en_1","position":2,"length":1})"},
      {"env.add", R"({"track":"tr_1","param":"pan","points":[{"beat":1,"value":0.5}]})"}},
     {{"env.move",
       R"({"stretches":[{"track":"tr_1","from":0,"to":6,"at":16,"to_track":"tr_2"}],
           "copy":true})"}},
     {{"env.set", R"({"env":"en_2","active":false})"}},
     {{"env.set", R"({"env":"en_3","active":false})"}}},
    {"automation that moves to another track, which got such a lane on main",
     {{"env.add", R"({"track":"tr_1","param":"volume",
                      "points":[{"beat":0,"value":-6},{"beat":2,"value":-3}]})"}},
     {{"env.add", R"({"track":"tr_2","param":"volume","points":[{"beat":9,"value":-1}]})"}},
     {{"env.move", R"({"stretches":[{"track":"tr_1","from":0,"to":3,"at":4,"to_track":"tr_2"}]})"}},
     {{"env.set", R"({"env":"en_2","active":false})"}},
     {{"env.set", R"({"env":"en_2","active":false})"}}},
    {"a scene of a section, and more in the section on main",
     {{"region.add", R"({"start":0,"end":4,"name":"Verse"})"}},
     {kAnotherTake, {"item.add", R"({"track":"tr_2","position":0,"length":4})"}},
     {{"scene.capture", R"({"region":"rg_1"})"}},
     {{"clip.set", R"({"clip":"cl_1","gain_db":-3})"}},
     {{"clip.set", R"({"clip":"cl_1","gain_db":-3})"}}},
    {"a scene on the timeline, and more in it on main",
     {{"scene.add", "{}"}, {"clip.add", R"({"item":"it_1","track":"tr_1","scene":"sc_1"})"}},
     {{"clip.add", R"({"track":"tr_2","scene":"sc_1"})"},
      {"take.add", R"({"item":"cl_1","from":"tk_2"})"}},
     {{"scene.insert", R"({"scene":"sc_1","bar":9,"bars":4})"}},
     {{"item.set", R"({"item":"it_2","mute":true})"}},
     {{"item.set", R"({"item":"it_2","mute":true})"}}},
};

}  // namespace

TEST_CASE("what a branch copied is merged as if it had been copied on main") {
    for (const Case& c : kCases) {
        CAPTURE(std::string(c.what));
        Copies merged, direct;
        for (Copies* h : {&merged, &direct}) {
            h->run("track.add");
            h->all(c.both);
        }
        merged.branch();
        merged.all(c.step);
        merged.all(c.later);
        merged.on("main");
        merged.all(c.main);
        merged.merge();
        direct.all(c.main);
        direct.all(c.step);
        direct.all(c.laterHere);
        CHECK(merged.differs(direct) == "");
    }
}

TEST_CASE("both sides go on from a split that found more takes on main, and merge again") {
    for (const bool reopened : {false, true}) {
        CAPTURE(reopened);
        Copies h;
        h.run("branch.create", R"({"name":"late"})");
        h.branch();
        h.run("item.split", R"({"item":"it_1","at":2})");
        h.on("main");
        h.run("take.add", R"({"item":"it_1","from":"tk_1"})");
        h.run("take.set", R"({"take":"tk_2","gain_db":-2})");
        h.merge();
        CHECK(h.song("main") == "0: 0 -2\n2: 0 -2\n");
        if (reopened) h.reopen();
        // Each names a take of the right half by its own name.
        h.on("idea");
        h.run("take.set", R"({"take":"tk_2","gain_db":-5})");
        h.on("main");
        h.run("take.set", R"({"take":"tk_4","gain_db":-7})");
        h.merge();
        CHECK(h.song("main") == "0: 0 -2\n2: -5 -7\n");
        // The branch gets the take that main has recorded, and its copy.
        if (reopened) h.reopen();
        h.merge("main", "idea");
        CHECK(h.song("idea") == h.song("main"));
        // So does a third, and has nothing twice.
        h.on("late");
        h.run("track.add");
        h.merge("main", "late");
        CHECK(h.song("late") == h.song("main"));
        h.merge("idea", "late");
        h.merge("late", "main");
        CHECK(h.song("late") == h.song("main"));
        CHECK(h.song("main") == "0: 0 -2\n2: -5 -7\n");
    }
}

TEST_CASE("a third branch gets the split first and then the other take with its copy") {
    Copies h;
    h.run("branch.create", R"({"name":"late"})");
    h.branch();
    h.run("item.split", R"({"item":"it_1","at":2})");
    h.on("late");
    h.run("track.add");
    h.merge("idea", "late");
    CHECK(h.song("late") == "0: 0\n2: 0\n");
    h.on("main");
    h.run("take.add", R"({"item":"it_1","from":"tk_1"})");
    h.merge();
    h.run("take.set", R"({"take":"tk_4","gain_db":-7})");
    h.merge("main", "late");
    CHECK(h.song("late") == "0: 0 0\n2: 0 -7\n");
    CHECK(h.app->versions().head("late")->tracks.size() ==
          h.app->versions().head("main")->tracks.size() + 1);
}

TEST_CASE("a merge that would lose a copy one way and lacks one the other way is a conflict") {
    struct Used {
        Call by;
        const char* after;
    };
    // The copy is changed, and only named.
    for (const Used& used :
         {Used{{"take.set", R"({"take":"tk_4","gain_db":-7})"}, "0: 0 0 0\n2: 0 -7\n"},
          Used{{"env.add", R"({"take":"tk_4","param":"volume","points":[{"beat":0,"value":-6}]})"},
               "0: 0 0 0\n2: 0 0\n"}}) {
        CAPTURE(std::string(used.by.command));
        // Each got the split after it had recorded a take of its own.
        Copies h;
        h.run("branch.create", R"({"name":"late"})");
        h.branch();
        h.all({kSplit});
        for (const char* branch : {"main", "late"}) {
            h.on(branch);
            h.all({kAnotherTake});
            h.merge("idea", branch);
            CHECK(h.song(branch) == "0: 0 0\n2: 0 0\n");
        }
        h.on("main");
        h.all({used.by});
        const Error error =
            requireError(h.call("branch.merge", R"({"from":"main","into":"late"})"));
        CHECK(error.code == "branch.conflict");
        CHECK(h.song("late") == "0: 0 0\n2: 0 0\n");
        // Main gets the take, on the half that it was recorded on.
        h.merge("late", "main");
        CHECK(h.song("main") == used.after);
    }
}

TEST_CASE("a merged split is undone with the copies that only main has") {
    Copies h;
    h.branch();
    h.run("item.split", R"({"item":"it_1","at":2})");
    h.run("take.set", R"({"take":"tk_2","gain_db":-5})");
    h.on("main");
    h.run("take.add", R"({"item":"it_1","from":"tk_1"})");
    const auto before = h.app->head();
    h.merge();
    CHECK(h.song("main") == "0: 0 0\n2: -5 0\n");
    h.run("history.undo");
    CHECK(h.song("main") == "0: 0 0\n2: 0 0\n");
    h.run("history.undo");
    CHECK(model::diff(before, h.app->head()).empty());
    h.run("history.redo");
    h.run("history.redo");
    CHECK(h.song("main") == "0: 0 0\n2: -5 0\n");
}

TEST_CASE("a split of an older build finds more takes on main") {
    Copies h;
    h.branch();
    h.run("item.split", R"({"item":"it_1","at":2})");
    h.run("take.set", R"({"take":"tk_2","gain_db":-5})");
    h.on("main");
    h.run("take.add", R"({"item":"it_1","from":"tk_1"})");
    h.age();
    h.merge();
    CHECK(h.song("main") == "0: 0 0\n2: -5 0\n");
}

TEST_CASE("the takes of an item are laid apart on a branch, and main has removed all but one") {
    Copies h;
    h.run("take.add", R"({"item":"it_1","from":"tk_1"})");
    h.run("take.set", R"({"take":"tk_2","gain_db":-2})");
    h.branch();
    h.run("item.explode-takes", R"({"item":"it_1"})");
    h.run("track.add", R"({"name":"Later"})");
    h.on("main");
    h.run("take.remove", R"({"take":"tk_1"})");
    h.merge();
    CHECK(h.song("main") == "0: -2\n");
    CHECK(h.app->head().tracks.size() == 3);  // the master, its own and the later one
}

TEST_CASE("a branch passes a split on with a copy that it lacks itself") {
    Branched h;
    h.all({{"take.add", R"({"item":"it_1","from":"tk_1"})"},
           {"branch.create", R"({"name":"idea","switch":false})"},
           {"item.split", R"({"item":"it_1","at":2})"},
           {"branch.create", R"({"name":"late","switch":false})"},
           {"item.split", R"({"item":"it_2","at":3})"}});
    h.on("idea");
    h.run("take.remove", R"({"take":"tk_2"})");
    h.merge("main", "idea");
    const Id last{Kind::Item, 3};
    CHECK(h.app->head().items.find(last)->takes.size() == 1);
    // The copy of a copy that was never on the idea.
    h.on("late");
    h.run("track.set", R"({"track":"tr_1","mute":true})");
    h.merge("idea", "late");
    REQUIRE(h.app->head().items.find(last)->takes.size() == 2);
    h.on("main");
    h.all({{"take.set", R"({"take":"tk_6","gain_db":-3})"}});
    h.on("late");
    h.merge("main", "late");
    const auto& takes = h.app->head().items.find(last)->takes;
    REQUIRE(takes.size() == 2);
    CHECK(h.app->head().takes.find(takes[0])->gainDb == 0);
    CHECK(h.app->head().takes.find(takes[1])->gainDb == -3);
    h.on("main");
    h.run("take.remove", R"({"take":"tk_6"})");
    h.on("late");
    h.merge("main", "late");
    CHECK(h.app->head().items.find(last)->takes == std::vector<Id>{takes[0]});
}
