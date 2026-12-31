// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What becomes of a branch's steps when a merge runs them again: batches, and what was made with a
// file that was rendered from the branch.
#include <algorithm>
#include <fstream>
#include <iterator>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "edits/branched_host.h"

using namespace warp_test;

namespace {

// Every `expected` of a commit as another state would put it.
void describeOtherwise(json::Value& value) {
    if (value.isArray())
        for (json::Value& one : value.asArray()) describeOtherwise(one);
    if (!value.isObject()) return;
    for (auto& [key, one] : value.asObject())
        if (key == "expected")
            one = "sha256:another";
        else
            describeOtherwise(one);
}

struct Print {
    const char* command;
    const char* args;  // of it_2 on tr_2
};
constexpr Print kPrints[] = {{"item.consolidate", R"({"items":["it_2"]})"},
                             {"item.render-fx", R"({"items":["it_2"]})"},
                             {"item.mix-to-track", R"({"items":["it_2"]})"},
                             {"track.freeze", R"({"track":"tr_2","job":true})"}};

}  // namespace

TEST_CASE("a loop that a branch made of a warped take is merged with its warp") {
    Branched h;
    h.warp();
    h.branch();
    h.loop(true);
    h.goOn();
    h.merge();
    CHECK(h.loops());
    CHECK(h.take(1).stretchMarkers.size() == 3);
}

TEST_CASE("a branch that split a warp bundle is merged") {
    Branched h;
    h.run("take.hits.set", R"({"take":"tk_1","positions":[0.3,0.8]})");
    h.run("track.add");
    h.run("item.paste", R"({"items":[{"item":"it_1","track":"tr_2","position":0}]})");
    h.run("audio.quantize", R"({"items":["it_1","it_2"],"grid":0.25})");
    const auto bundled = [&](unsigned a, unsigned b) {
        const std::vector<Id> peers{{Kind::Take, a}, {Kind::Take, b}};
        CHECK(h.take(a).warpPeers == peers);
        CHECK(h.take(b).warpPeers == peers);
    };
    SUBCASE("in one batch") {
        h.branch();
        h.run("batch", R"({"steps":[{"command":"item.split","args":{"item":"it_1","at":0.75}},
                                    {"command":"item.split","args":{"item":"it_2","at":0.75}}]})");
        h.run("branch.switch", R"({"name":"main"})");
        h.run("track.set", R"({"track":"tr_1","name":"Main went on"})");
        SUBCASE("") {}
        SUBCASE("read from a file") { h.goOn(); }
        h.merge();
        bundled(1, 2);
        bundled(3, 4);
    }
    SUBCASE("in one batch, whose later steps edit what it made") {
        // Main made items of its own: those of the branch are called otherwise there.
        h.branch();
        h.run("batch", R"({"steps":[{"command":"item.split","args":{"item":"it_1","at":0.75}},
                                    {"command":"item.split","args":{"item":"it_2","at":0.75}},
                                    {"command":"item.set","args":{"item":"it_3","position":3}},
                                    {"command":"item.set","args":{"item":"it_4","position":3}}]})");
        h.run("branch.switch", R"({"name":"main"})");
        h.run("track.add");
        h.run("item.paste", R"({"items":[{"item":"it_1","track":"tr_3","position":8}]})");
        h.merge();
        bundled(4, 5);
        CHECK(h.app->head().items.find({Kind::Item, 3})->position == 8);
        for (const unsigned n : {4, 5})
            CHECK(h.app->head().items.find({Kind::Item, n})->position == 3);
    }
}

TEST_CASE("a tape that is warped is merged with its warp") {
    Branched h;
    h.warp();
    h.branch();
    h.run("take.set", R"({"take":"tk_1","preserve_pitch":false})");
    h.goOn();
    h.merge();
    CHECK_FALSE(h.take(1).preservePitch);
    CHECK(h.take(1).stretchMarkers.size() == 3);
}

TEST_CASE("the automation of a take's plug-in is merged where the branch has it") {
    Branched h;
    h.run("fx.add", R"({"take":"tk_1","plugin":"com.suppleaudio.test.gain"})");
    h.run("env.add",
          R"({"fx":"fx_1","param":"gain","points":[{"beat":1,"value":-12},{"beat":3,"value":0}]})");
    h.branch();
    h.run("item.move", R"({"item":"it_1","position":8})");
    h.run("item.duplicate", R"({"item":"it_1","to":20})");
    h.goOn();
    h.merge();
    const auto start = [&](std::uint32_t env) {
        return h.app->head().envelopes.find({Kind::Envelope, env})->points.front().pos;
    };
    REQUIRE(h.app->head().envelopes.size() == 2);
    CHECK(start(1) == doctest::Approx(9));
    CHECK(start(2) == doctest::Approx(21));
    h.run("item.move", R"({"item":"it_1","position":12})");
    CHECK(start(1) == doctest::Approx(13));
}

TEST_CASE("the automation of a take is merged where the branch has it") {
    Branched h;
    h.run("env.add", R"({"take":"tk_1","param":"volume",
                         "points":[{"beat":1,"value":-12},{"beat":3,"value":0}]})");
    h.branch();
    h.run("take.set", R"({"take":"tk_1","start_offset":0.25})");  // half a beat
    h.goOn();
    h.merge();
    const auto start = [&] {
        return h.app->head().envelopes.find({Kind::Envelope, 1})->points.front().pos;
    };
    CHECK(start() == doctest::Approx(.5));
    h.run("take.set", R"({"take":"tk_1","start_offset":0.5})");
    CHECK(start() == doctest::Approx(0));
}

TEST_CASE("a file that a branch rendered is merged with it") {
    enum class Made { OfWhatBothHave, DescribedOtherwise, CalledOtherwise };
    for (const Print& print : kPrints)
        for (const Made made :
             {Made::OfWhatBothHave, Made::DescribedOtherwise, Made::CalledOtherwise}) {
            CAPTURE(print.command);
            CAPTURE(int(made));
            Branched h;
            const auto copy = [&](int position) {
                h.run("track.add");
                h.run("item.paste", R"({"items":[{"item":"it_1","track":"tr_2","position":)" +
                                        std::to_string(position) + "}]}");
            };
            const auto rendered = [&] {
                return std::ranges::count_if(h.app->head().media, [](const auto& e) {
                    return e.id.n > 1;  // the song's own
                });
            };
            if (made == Made::CalledOtherwise) {
                // Main made a track and an item too.
                h.branch();
                h.run("branch.switch", R"({"name":"main"})");
                copy(4);
                h.run("branch.switch", R"({"name":"idea"})");
                copy(8);
            } else {
                copy(8);
                h.branch();
            }
            h.finish(print.command, *json::parse(print.args));
            h.run("branch.switch", R"({"name":"main"})");
            h.run("track.set", R"({"track":"tr_1","volume_db":-3})");
            if (made == Made::DescribedOtherwise) h.goOn(describeOtherwise);
            CHECK(rendered() == 0);
            const auto merged = h.call("branch.merge", R"({"from":"idea"})");
            CHECK_MESSAGE(merged, (merged ? "" : merged.error().toString()));
            CHECK(rendered() == 1);
            CHECK(model::checkInvariants(h.app->head()));
        }
}

TEST_CASE("a branch that merged main goes back into main, which went on") {
    Branched h;
    const auto named = [&](const char* branch) {
        std::map<std::string, Id> out;
        for (const auto& track : h.app->versions().head(branch)->tracks)
            CHECK(out.emplace(track.value->name, track.id).second);
        return out;
    };
    const auto position = [&](const char* branch, const char* track) {
        const auto& s = *h.app->versions().head(branch);
        const Id on = named(branch).at(track);
        for (const auto& item : s.items)
            if (item.value->track == on) return item.value->position;
        FAIL("no item on " << track);
        return 0.0;
    };
    const auto on = [&](const char* branch) {
        h.run("branch.switch", std::string(R"({"name":")") + branch + "\"}");
    };
    const auto add = [&](const char* name, double at) {
        const auto track = h.run("track.add", std::string(R"({"name":")") + name + "\"}");
        h.run("item.paste", R"({"items":[{"item":"it_1","track":")" +
                                track.find("track")->asString() + R"(","position":)" +
                                std::to_string(at) + "}]}");
    };
    h.branch();
    add("Idea", 8);
    on("main");
    add("Main", 4);
    // The branch's item was put where it is before the tempo changed, which moves it on.
    SUBCASE("the tempo as it was") {}
    SUBCASE("in another tempo") { h.run("tempo.set", R"({"points":[{"beat":0,"bpm":90}]})"); }
    SUBCASE("in a tempo that main sets later") {
        h.run("branch.merge", R"({"from":"main","into":"idea"})");
        h.run("tempo.set", R"({"points":[{"beat":0,"bpm":90}]})");
    }
    h.run("branch.merge", R"({"from":"main","into":"idea"})");
    on("idea");
    const std::string mains = named("idea").at("Main").str();
    h.run("track.set", R"({"track":")" + mains + R"(","volume_db":-7})");
    const double there = position("idea", "Idea");
    on("main");
    add("Later", 12);
    const auto ids = named("main");
    const auto merged = h.run("branch.merge", R"({"from":"idea"})");
    CAPTURE(json::writeCompact(merged));
    const auto after = named("main");
    CHECK(after.size() == ids.size() + 1);
    CHECK(position("main", "Idea") == doctest::Approx(there));
    CHECK(h.app->head().tracks.find(after.at("Main"))->volumeDb == -7);
    CHECK(model::checkInvariants(h.app->head()));
    CHECK_FALSE(merged.find("fast_forward")->asBool());
    for (const auto& [name, id] : ids) CHECK(after.at(name) == id);
    CHECK_FALSE(named("idea").contains("Later"));
    h.run("branch.merge", R"({"from":"main","into":"idea"})");
    CHECK(named("idea").contains("Later"));
}

TEST_CASE("a file that a branch rendered is not merged once main changed what it was made of") {
    for (const Print& print : kPrints)
        for (const bool otherwise : {false, true}) {
            CAPTURE(print.command);
            CAPTURE(otherwise);
            Branched h;
            h.run("track.add");
            h.run("item.paste", R"({"items":[{"item":"it_1","track":"tr_2","position":8}]})");
            h.branch();
            h.finish(print.command, *json::parse(print.args));
            h.run("branch.switch", R"({"name":"main"})");
            h.run("tempo.set", R"({"points":[{"beat":0,"bpm":90}]})");
            if (otherwise) h.goOn(describeOtherwise);
            const auto refused = requireError(h.call("branch.merge", R"({"from":"idea"})"));
            CAPTURE(refused.toString());
            CHECK(refused.code == "branch.conflict");
            CHECK(refused.toString().find("stale") != std::string::npos);
        }
}

TEST_CASE("an automation item that a branch made of what played is merged as it is there") {
    Branched h;
    h.run("track.set", R"({"track":"tr_1","volume_db":-6})");
    h.run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.gain"})");
    h.run("env.add", R"({"fx":"fx_1","param":"gain",
                         "points":[{"beat":0,"value":-40,"shape":"slow"},{"beat":8,"value":0}]})");
    h.run("env.add", R"({"track":"tr_1","param":"volume","points":[]})");
    const auto item = [&](unsigned n, const char* branch = "main") {
        return *h.app->versions().head(branch)->autoItems.find({Kind::AutoItem, n});
    };
    h.branch();
    h.run("autoitem.add", R"({"env":"en_1","position":2,"length":4})");
    h.run("autoitem.add", R"({"env":"en_2","position":2,"length":4})");
    h.run("autoitem.duplicate", R"({"item":"ai_1","position":12})");
    h.goOn();
    SUBCASE("") {
        h.merge();
        for (const unsigned n : {1, 2, 3}) {
            CAPTURE(n);
            CHECK(item(n).points == item(n, "idea").points);
        }
        CHECK(item(2).points.front().value == doctest::Approx(-6));
    }
    SUBCASE("unless main drew another curve there") {
        h.run("env.points.set", R"({"env":"en_1","points":[{"beat":0,"value":-20}]})");
        h.merge();
        for (const unsigned n : {1, 3}) {
            CAPTURE(n);
            CHECK(item(n).points.front().value == doctest::Approx(-20));
            CHECK(item(n).points.back().value == doctest::Approx(-20));
        }
    }
    CHECK(model::checkInvariants(h.app->head()));
}

TEST_CASE("a send before the effects that a branch made is merged as it is") {
    Branched h;
    h.run("track.add", R"({"name":"Room","type":"buss"})");
    h.branch();
    h.run("route.add", R"({"from":"tr_1","to":"tr_2","tap":"pre_fx"})");
    h.goOn();
    h.merge();
    REQUIRE(h.app->head().routes.size() == 1);
    CHECK_FALSE(h.app->head().routes.begin()->value->mute);
}

namespace {
// One history step of several commands.
struct Batches : Branched {
    void batch(const std::string& steps) { run("batch", R"({"steps":[)" + steps + "]}"); }
    // What main lacks of the branch, or has otherwise.
    std::string lacks(const char* branch, const char* into = "main") const {
        std::string out;
        const auto& versions = app->versions();
        for (const auto& d : model::diff(*versions.head(branch), *versions.head(into)))
            if (d.id.kind != Kind::Marker) out += d.id.str() + " ";
        return out;
    }
    // Main, which has gone on with a marker, gets the branch, and a third one gets it from main.
    void mergeOn() {
        for (const char* branch : {"late", "main"}) {
            on(branch);
            run("marker.add", R"({"pos":4})");
        }
        merge();
        CHECK(lacks("idea") == "");
        merge("main", "late");
        CHECK(lacks("idea", "late") == "");
    }
};
}  // namespace

TEST_CASE("takes that one batch takes out of several items go where they are on the branch") {
    const std::string only = R"({"command":"take.extract","args":{"take":"tk_1","position":8}})",
                      one = R"({"command":"take.extract","args":{"take":"tk_3","position":16}})";
    for (const bool onlyFirst : {true, false})
        for (const bool reopened : {false, true}) {
            CAPTURE(onlyFirst);
            CAPTURE(reopened);
            Batches h;
            h.all({{"item.add", R"({"track":"tr_1","position":4,"length":4})"},
                   {"take.add", R"({"item":"it_2"})"},
                   {"branch.create", R"({"name":"late","switch":false})"}});
            h.branch();
            h.batch(onlyFirst ? only + "," + one : one + "," + only);
            // The item that the batch made.
            h.run("item.set", R"({"item":"it_3","gain_db":-3})");
            const auto& idea = h.app->head();
            REQUIRE(idea.items.size() == 3);
            REQUIRE(idea.items.find({Kind::Item, 3})->takes == std::vector<Id>{{Kind::Take, 3}});
            if (reopened) h.reopen();
            h.mergeOn();
        }
}

TEST_CASE(
    "a batch takes out the same as on its branch where main has more takes in one item and fewer "
    "in another") {
    for (const bool onlyFirst : {true, false}) {
        CAPTURE(onlyFirst);
        const std::string only =
                              R"({"command":"take.extract","args":{"take":"tk_1","position":8}})",
                          one =
                              R"({"command":"take.extract","args":{"take":"tk_3","position":16}})";
        Batches h;
        h.all({{"item.add", R"({"track":"tr_1","position":4,"length":4})"},
               {"take.add", R"({"item":"it_2"})"},
               {"branch.create", R"({"name":"late","switch":false})"}});
        h.branch();
        h.batch(onlyFirst ? only + "," + one : one + "," + only);
        h.run("item.set", R"({"item":"it_3","gain_db":-3})");
        h.on("main");
        h.all({{"take.add", R"({"item":"it_1","from":"tk_1"})"},
               {"take.remove", R"({"take":"tk_2"})"}});
        h.merge();
        const auto& items = h.app->head().items;
        REQUIRE(items.size() == 2);
        const auto* moved = items.find({Kind::Item, 1});
        REQUIRE(moved);  // the only take that the branch knew took its item along
        CHECK(moved->position == 8);
        CHECK(moved->takes == std::vector<Id>{{Kind::Take, 1}, {Kind::Take, 4}});
        const auto* made = items.find({Kind::Item, 3});
        REQUIRE(made);
        CHECK(made->position == 16);
        CHECK(made->gainDb == -3);
        CHECK(made->takes == std::vector<Id>{{Kind::Take, 3}});
        // It is the same step where main is merged further.
        h.on("late");
        h.run("marker.add", R"({"pos":4})");
        h.merge("main", "late");
        CHECK(h.lacks("main", "late") == "");
    }
}

TEST_CASE("a take that moves its item and leaves it later in the same batch is merged") {
    for (const bool reopened : {false, true}) {
        CAPTURE(reopened);
        Batches h;
        h.all({{"item.add", R"({"track":"tr_1","position":4,"length":4})"},
               {"take.add", R"({"item":"it_2"})"},
               {"branch.create", R"({"name":"late","switch":false})"}});
        h.branch();
        h.batch(R"({"command":"take.extract","args":{"take":"tk_1","position":8}},
                   {"command":"take.extract","args":{"take":"tk_3","position":16}},
                   {"command":"take.add","args":{"item":"it_1"}},
                   {"command":"take.extract","args":{"take":"tk_1","position":24}})");
        REQUIRE(h.app->head().items.size() == 4);
        if (reopened) h.reopen();
        h.mergeOn();
    }
}

TEST_CASE("a batch that names the tempo as it is and then sets another is merged") {
    const char* const same = R"({"command":"tempo.set","args":{"points":[{"beat":0,"bpm":120}]}})";
    const char* const other = R"({"command":"tempo.set","args":{"points":[{"beat":0,"bpm":90}]}})";
    for (const bool twice : {false, true}) {
        CAPTURE(twice);
        Batches h;
        h.run("branch.create", R"({"name":"late","switch":false})");
        h.branch();
        h.batch(twice ? std::string(other) + "," + other : std::string(same) + "," + other);
        h.mergeOn();
        CHECK(h.app->head().timeMap->bpmAt(0) == 90);
    }
}

TEST_CASE("batches of any commands come out on main as on their branch") {
    int count = 0;
    for (unsigned seed = 1; seed <= 60; ++seed) {
        std::minstd_rand random(seed * 7919);
        const auto pick = [&](std::size_t below) { return random() / 7 % below; };
        Batches h;
        h.all({{"track.add", "{}"},
               {"item.add", R"({"track":"tr_1","position":4,"length":4})"},
               {"take.add", R"({"item":"it_1","from":"tk_1"})"},
               {"take.add", R"({"item":"it_2"})"},
               {"take.add", R"({"item":"it_2"})"},
               {"branch.create", R"({"name":"late","switch":false})"}});
        h.branch();
        std::string log;
        for (int step = 0; step < 4; ++step) {
            const auto& s = h.app->head();
            // One that is there, or that the batch may have made by then.
            const auto some = [&](const auto& all) {
                if (all.empty()) return std::string("1");
                auto n = std::next(all.begin(), static_cast<int>(pick(all.size())))->id.n;
                if (pick(6) == 0)
                    for (const auto& e : all) n = std::max(n, e.id.n + 1);
                return std::to_string(n);
            };
            std::string steps;
            for (std::size_t k = 0, calls = 2 + pick(4); k < calls; ++k) {
                const std::string item = R"("item":"it_)" + some(s.items) + "\"",
                                  take = R"("take":"tk_)" + some(s.takes) + "\"",
                                  at = std::to_string(4 * pick(12));
                const auto call = [&](const char* command, const std::string& args) {
                    steps += (steps.empty() ? "" : ",") + std::string(R"({"command":")") + command +
                             R"(","args":{)" + args + "}}";
                };
                switch (pick(10)) {
                    case 0:
                    case 1:
                    case 2:
                    case 3:
                        call("take.extract", take + R"(,"position":)" + at);
                        break;
                    case 4:
                    case 5:
                        call("tempo.set", R"("points":[{"beat":0,"bpm":)" +
                                              std::string(pick(2) ? "120" : "90") + "}]");
                        break;
                    case 6:
                        call("take.add", item);
                        break;
                    case 7:
                        call("item.move", item + R"(,"track":"tr_2","position":)" + at);
                        break;
                    case 8:
                        call("item.explode-takes", item);
                        break;
                    default:
                        call("take.remove", take);
                }
            }
            // One that names what is not there is refused as a whole.
            const bool ran(h.call("batch", R"({"steps":[)" + steps + "]}"));
            count += ran;
            log += (ran ? "ran " : "refused ") + steps + "\n";
        }
        CAPTURE(seed);
        CAPTURE(log);
        h.mergeOn();
    }
    CHECK(count > 100);
}
