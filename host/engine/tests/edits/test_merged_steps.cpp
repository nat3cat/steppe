// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What becomes of a branch's steps when a merge runs them again: those of an older build,
// batches, and what was made with a file that was rendered from the branch.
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

// Takes the steps of `command` out of the history.
void forget(json::Value& value, std::string_view command) {
    if (value.isArray())
        for (json::Value& one : value.asArray()) forget(one, command);
    if (!value.isObject()) return;
    for (auto& [key, one] : value.asObject())
        if (key == "invocations")
            std::erase_if(one.asArray(), [&](const json::Value& step) {
                return step.find("command")->asString() == command;
            });
        else
            forget(one, command);
}

// Every `expected` of a commit as another build would put it.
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

TEST_CASE("a loop of an older branch is merged as it sounds there") {
    Branched h;
    std::size_t markers = 0;
    SUBCASE("of a take warped before") {
        h.warp();
        h.branch();
        h.loop(true);
        SUBCASE("") {}
        SUBCASE("and named later") { h.run("take.set", R"({"take":"tk_1","name":"Again"})"); }
        SUBCASE("until it doesn't loop any more, and is warped again") {
            h.loop(false);
            markers = 3;
        }
        SUBCASE("and copied") {
            h.run("item.paste", R"({"items":[{"item":"it_1","track":"tr_1","position":8}]})");
        }
    }
    SUBCASE("warped and looped on it") {
        h.branch();
        h.warp();
        h.loop(true);
    }
    SUBCASE("looped, then warped on it") {
        h.branch();
        h.loop(true);
        h.warp();
        SUBCASE("") {}
        SUBCASE("until it doesn't loop any more") {
            h.loop(false);
            markers = 3;
        }
    }
    SUBCASE("warped and looped before, until it doesn't loop on it") {
        h.warp();
        h.loop(true);
        h.branch();
        h.loop(false);
        markers = 3;
    }
    h.age();
    REQUIRE(h.take(1, "idea").stretchMarkers.size() == markers);
    h.merge();
    for (const auto& e : h.app->head().takes) {
        CAPTURE(e.id.str());
        CHECK(e.value->stretchMarkers == h.take(e.id.n, "idea").stretchMarkers);
    }
    CHECK(h.loops() == h.loops("idea"));
    CHECK(model::checkInvariants(h.app->head()));
}

TEST_CASE("a warp that main made is kept by an older branch that loops nothing") {
    Branched h;
    h.branch();
    h.run("take.set", R"({"take":"tk_1","name":"Again"})");
    h.run("branch.switch", R"({"name":"main"})");
    h.warp();
    h.age();
    h.merge();
    CHECK(h.take(1).name == "Again");
    CHECK(h.take(1).stretchMarkers.size() == 3);
}

TEST_CASE("a loop that this build made of a warped take is merged with its warp") {
    Branched h;
    h.warp();
    h.branch();
    h.loop(true);
    h.age(thisBuild);
    h.merge();
    CHECK(h.loops());
    CHECK(h.take(1).stretchMarkers.size() == 3);
}

TEST_CASE("a warped take that a branch cut is merged as it sounds there") {
    Branched h;
    h.warp();
    h.branch();
    h.run("item.split", R"({"item":"it_1","at":1.5})");
    const auto recording = [&](const char* branch) {
        return h.app->versions().head(branch)->media.find({Kind::Media, 1})->recording;
    };
    bool older = true;
    SUBCASE("by an older build, which stretched each part by itself") { h.age(); }
    SUBCASE("by this one") {
        h.age(thisBuild);
        older = false;
    }
    CHECK((recording("idea") == model::kRecordingUnknown) == older);
    CHECK(recording("main").empty());
    h.merge();
    CHECK(recording("main") == recording("idea"));
    // Undone, the file is what it was.
    h.run("history.undo");
    CHECK(recording("main").empty());
}

TEST_CASE("a warped take that an older branch cut and healed is one again when it is merged") {
    for (const bool cutOnMain : {false, true}) {
        CAPTURE(cutOnMain);
        Branched h;
        h.warp();
        h.branch();
        h.run("item.split", R"({"item":"it_1","at":1.5})");
        h.run("item.heal", R"({"items":["it_1","it_2"]})");
        h.run("branch.switch", R"({"name":"main"})");
        if (cutOnMain) {  // a copy, whose parts were each stretched by themselves
            h.run("item.paste", R"({"items":[{"item":"it_1","track":"tr_1","position":8}]})");
            h.run("item.split", R"({"item":"it_2","at":9.5})");
        }
        h.age();
        const auto recording = [&](const char* branch) {
            return h.app->versions().head(branch)->media.find({Kind::Media, 1})->recording;
        };
        const std::string onMain = cutOnMain ? std::string(model::kRecordingUnknown) : "";
        CHECK(recording("idea").empty());
        CHECK(recording("main") == onMain);
        h.merge();
        CHECK(recording("main") == onMain);
    }
}

TEST_CASE("a branch that split a warp bundle is merged") {
    Branched h;
    h.run("take.hits.set", R"({"take":"tk_1","positions":[0.3,0.8]})");
    h.run("track.add");
    h.run("item.paste", R"({"items":[{"item":"it_1","track":"tr_2","position":0}]})");
    h.run("audio.quantize", R"({"items":["it_1","it_2"],"grid":0.25})");
    const auto both = [&] {
        h.run("batch", R"({"steps":[{"command":"item.split","args":{"item":"it_1","at":0.75}},
                                    {"command":"item.split","args":{"item":"it_2","at":0.75}}]})");
    };
    const auto grouped = [&] {
        h.run("group.add", R"({"name":"Both","links":["edit"],"members":["tr_1","tr_2"]})");
        h.branch();
        h.run("item.split", R"({"item":"it_1","at":0.75})");
        h.run("group.set", R"({"group":"gr_1","links":[]})");
    };
    const auto bundled = [&](unsigned a, unsigned b) {
        const std::vector<Id> peers{{Kind::Take, a}, {Kind::Take, b}};
        CHECK(h.take(a).warpPeers == peers);
        CHECK(h.take(b).warpPeers == peers);
    };
    SUBCASE("in one batch") {
        h.branch();
        both();
        h.run("branch.switch", R"({"name":"main"})");
        h.run("track.set", R"({"track":"tr_1","name":"Main went on"})");
        SUBCASE("") {}
        SUBCASE("read from a file") { h.age(thisBuild); }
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
    SUBCASE("by an older build, that then moved one half alone") {
        SUBCASE("a batch") {
            h.branch();
            both();
        }
        SUBCASE("an edit group") { grouped(); }
        h.run("audio.warp.detach", R"({"items":["it_3","it_4"]})");
        h.run("item.set", R"({"item":"it_3","position":3})");
        // It had nothing to detach.
        h.age([](json::Value& song) { forget(song, "audio.warp.detach"); });
        REQUIRE(h.take(3, "idea").warpPeers.empty());
        h.merge();
        CHECK(h.app->head().items.find({Kind::Item, 3})->position == 3);
        bundled(1, 2);
        CHECK(h.take(3).warpPeers.empty());
        CHECK(h.take(4).warpPeers.empty());
    }
}

TEST_CASE("a gain that an older branch gave MIDI is merged as it sounds there: not at all") {
    Branched h;
    h.run("item.add", R"({"track":"tr_1","position":8,"notation":"1: C4:w"})");  // it_2, tk_2
    h.run("scene.add");
    h.run("clip.add", R"({"track":"tr_1","scene":"sc_1","notation":"1: C4:w"})");  // cl_1, tk_3
    h.run("item.paste", R"({"items":[{"item":"it_1","track":"tr_1","position":16}]})");
    h.run("take.add", R"({"item":"it_3"})");  // tk_5
    // MIDI beside audio, as a printed take leaves it: no short way of making it.
    h.run("project.save", R"({"path":"mixed.json"})");
    std::stringstream text;
    text << std::ifstream(h.root / "mixed.json").rdbuf();
    auto mixed = requireValue(json::parse(text.str()));
    mixed["takes"]["tk_5"]["source"] = mixed["takes"]["tk_2"]["source"];
    std::ofstream(h.root / "mixed.json") << json::writeCompact(mixed);
    h.run("project.open", R"({"path":"mixed.json"})");
    const auto gain = [&](const char* id, const char* branch = "main") {
        const auto head = h.app->versions().head(branch);
        const Id at = *Id::parse(id);
        return at.kind == Kind::Item   ? head->items.find(at)->gainDb
               : at.kind == Kind::Clip ? head->clips.find(at)->gainDb
                                       : head->takes.find(at)->gainDb;
    };
    const auto older = [](json::Value& written) { written["schema"] = "supple.project/2.32"; };
    SUBCASE("alone and with audio") {
        h.branch();
        h.run("batch", R"({"steps":[{"command":"item.set","args":{"item":"it_1","gain_db":-12}},
                                    {"command":"item.set","args":{"item":"it_2","gain_db":-12}},
                                    {"command":"item.set","args":{"item":"it_3","gain_db":-12}}]})");
        h.run("take.set", R"({"take":"tk_2","gain_db":-3})");
        h.run("clip.set", R"({"clip":"cl_1","gain_db":-6})");
        h.age(older);
        h.merge();
        CHECK(gain("it_1") == -12);
        CHECK(gain("tk_4") == -12);  // the audio take beside MIDI: its item has no gain any more
        for (const char* id : {"it_2", "it_3", "cl_1", "tk_1", "tk_2", "tk_3", "tk_5"}) {
            CAPTURE(id);
            CHECK(gain(id) == 0);
        }
        // What follows starts from there.
        h.run("item.set", R"({"item":"it_2","gain_db":-2})");
        CHECK(gain("it_2") == -2);
    }
    SUBCASE("of what the step makes") {
        h.branch();
        h.run("batch",
              R"({"steps":[{"command":"item.set","args":{"item":"it_1","gain_db":-12}},
                           {"command":"item.set","args":{"item":"it_2","gain_db":-12}},
                           {"command":"item.paste","args":{"items":[
                               {"item":"it_1","track":"tr_1","position":24},
                               {"item":"it_2","track":"tr_1","position":32}]}}]})");
        h.age(older);
        h.merge();
        CHECK(gain("it_4") == -12);
        CHECK(gain("it_5") == 0);
        CHECK(gain("it_2") == 0);
    }
    SUBCASE("set to the item once its audio is all there is") {
        h.branch();
        h.run("item.set", R"({"item":"it_3","gain_db":-12})");
        h.run("take.remove", R"({"take":"tk_5"})");
        h.run("item.set", R"({"item":"it_3","gain_db":-10})");
        h.age(older);
        h.merge();
        CHECK(gain("it_3") + gain("tk_4") == -10);
    }
    SUBCASE("but one that main has from this build stays") {
        h.branch();
        h.run("item.paste", R"({"items":[{"item":"it_2","track":"tr_1","position":24}]})");
        h.run("item.set", R"({"item":"it_1","gain_db":-12})");
        h.age(older);
        h.run("item.set", R"({"item":"it_2","gain_db":-5})");
        h.merge();
        CHECK(gain("it_2") == -5);
        CHECK(gain("it_4") == -5);  // a copy, made here again
        CHECK(gain("it_1") == -12);
    }
    SUBCASE("and one that this build gave it on the branch") {
        h.branch();
        h.run("item.set", R"({"item":"it_2","gain_db":-12})");
        h.age(thisBuild);
        h.merge();
        CHECK(gain("it_2") == -12);
    }
    CHECK(model::checkInvariants(h.app->head()));
}

namespace {
void mergeTapes(const char* build) {
    Branched h;
    const auto set = [&](const char* what) {
        h.run("take.set", std::string(R"({"take":"tk_1",)") + what + "}");
    };
    std::size_t markers = 0;
    h.warp();
    SUBCASE("") {
        h.branch();
        set(R"("preserve_pitch":false)");
        SUBCASE("") {}
        SUBCASE("and named later") { set(R"("name":"Again")"); }
        SUBCASE("and cut") { h.run("item.split", R"({"item":"it_1","at":1.5})"); }
        SUBCASE("and warped, which nobody hears") {
            h.run("take.stretch.add", R"({"take":"tk_1","item_pos":0.4})");
        }
        SUBCASE("until it keeps its pitch again") {
            set(R"("preserve_pitch":true)");
            markers = 3;
        }
        SUBCASE("until it keeps its pitch again, having had another") {
            set(R"("pitch":2)");
            set(R"("preserve_pitch":true)");
            markers = 3;
        }
    }
    SUBCASE("whose pitch comes back to where the markers would be heard") {
        set(R"("preserve_pitch":false,"pitch":2)");
        h.branch();
        set(R"("pitch":0)");
    }
    SUBCASE("in a clip") {
        h.run("scene.add");
        h.run("clip.add", R"({"track":"tr_1","scene":"sc_1","item":"it_1"})");  // tk_2
        h.branch();
        h.run("take.set", R"({"take":"tk_2","preserve_pitch":false})");
        markers = 3;
    }
    h.age([&](json::Value& song) { song["schema"] = build; });
    REQUIRE(h.take(1, "idea").stretchMarkers.size() == markers);
    h.merge();
    for (const auto& e : h.app->head().takes) {
        CAPTURE(e.id.str());
        CHECK(e.value->stretchMarkers == h.take(e.id.n, "idea").stretchMarkers);
    }
    CHECK(model::checkInvariants(h.app->head()));
}
}  // namespace

TEST_CASE("a warped take that an older branch made a tape is merged as it sounds there") {
    mergeTapes("supple.project/2.24");  // v0.7.3
}
TEST_CASE("and that of a build which already played the markers of loops") {
    mergeTapes("supple.project/2.32");
}

TEST_CASE("a tape that this build warped is merged with its warp") {
    Branched h;
    h.warp();
    h.branch();
    h.run("take.set", R"({"take":"tk_1","preserve_pitch":false})");
    h.age(thisBuild);
    h.merge();
    CHECK_FALSE(h.take(1).preservePitch);
    CHECK(h.take(1).stretchMarkers.size() == 3);
}

TEST_CASE("the automation of a take's plug-in is merged where the branch has it") {
    const auto older = [](json::Value& song) { song["schema"] = "supple.project/2.32"; };
    for (const bool then : {true, false}) {
        CAPTURE(then);
        Branched h;
        h.run("fx.add", R"({"take":"tk_1","plugin":"com.suppleaudio.test.gain"})");
        h.run(
            "env.add",
            R"({"fx":"fx_1","param":"gain","points":[{"beat":1,"value":-12},{"beat":3,"value":0}]})");
        h.branch();
        h.run("item.move", R"({"item":"it_1","position":8})");
        h.run("item.duplicate", R"({"item":"it_1","to":20})");
        h.age(then ? std::function(older) : std::function(thisBuild));
        h.merge();
        const auto start = [&](std::uint32_t env) {
            return h.app->head().envelopes.find({Kind::Envelope, env})->points.front().pos;
        };
        REQUIRE(h.app->head().envelopes.size() == 2);
        CHECK(start(1) == doctest::Approx(then ? 1 : 9));
        CHECK(start(2) == doctest::Approx(then ? 1 : 21));
        h.run("item.move", R"({"item":"it_1","position":12})");  // from here on they go along
        CHECK(start(1) == doctest::Approx(then ? 5 : 13));
    }
}

TEST_CASE("the automation of a take is merged where the branch has it") {
    const auto older = [](json::Value& song) { song["schema"] = "supple.project/2.32"; };
    for (const bool then : {true, false}) {
        CAPTURE(then);
        Branched h;
        h.run("env.add", R"({"take":"tk_1","param":"volume",
                             "points":[{"beat":1,"value":-12},{"beat":3,"value":0}]})");
        h.branch();
        h.run("take.set", R"({"take":"tk_1","start_offset":0.25})");  // half a beat
        h.age(then ? std::function(older) : std::function(thisBuild));
        h.merge();
        const auto start = [&] {
            return h.app->head().envelopes.find({Kind::Envelope, 1})->points.front().pos;
        };
        CHECK(start() == doctest::Approx(then ? 1 : .5));
        h.run("take.set", R"({"take":"tk_1","start_offset":0.5})");
        CHECK(start() == doctest::Approx(then ? .5 : 0));
    }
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
            if (made == Made::DescribedOtherwise) h.age(describeOtherwise);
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
            if (otherwise) h.age(describeOtherwise);
            const auto refused = requireError(h.call("branch.merge", R"({"from":"idea"})"));
            CAPTURE(refused.toString());
            CHECK(refused.code == "branch.conflict");
            CHECK(refused.toString().find("stale") != std::string::npos);
        }
}

TEST_CASE("an automation item that an older build made of what played is merged as it is there") {
    // As v0.7.3 read an S-shape, without it, and a level that nobody drew.
    const std::vector<model::EnvPoint> knob{{0, -33.75}, {4, -6.25}}, level{{0, 0}, {4, 0}};
    const auto points = [](const std::vector<model::EnvPoint>& list) {
        json::Value out = json::Value::array();
        for (const auto& p : list)
            out.push_back(json::Value::object({{"pos", p.pos}, {"value", p.value}}));
        return out;
    };
    const auto older = [&](json::Value& song) {
        song["schema"] = "supple.project/2.24";
        const std::function<void(json::Value&)> rewrite = [&](json::Value& value) {
            if (!value.isObject()) return;
            for (auto& [key, one] : value.asObject()) {
                // An item by its id, or by where it is in the song.
                const auto id = Id::parse(key.substr(key.rfind('/') + 1));
                if (id && id->kind == Kind::AutoItem && one.isObject())
                    one["points"] = points(id->n == 2 ? level : knob);
                rewrite(one);
            }
        };
        rewrite(song);
    };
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
    SUBCASE("") {
        h.age(older);
        REQUIRE(item(1, "idea").points == knob);
        h.merge();
        CHECK(item(1).points == knob);
        CHECK(item(2).points == level);
        CHECK(item(3).points == knob);
    }
    SUBCASE("unless main drew another curve there") {
        h.age(older);
        h.run("env.points.set", R"({"env":"en_1","points":[{"beat":0,"value":-20}]})");
        h.merge();
        for (const unsigned n : {1, 3}) {
            CAPTURE(n);
            CHECK(item(n).points.front().value == doctest::Approx(-20));
            CHECK(item(n).points.back().value == doctest::Approx(-20));
        }
        CHECK(item(2).points == level);
    }
    SUBCASE("while this build's reads what plays") {
        h.age(thisBuild);
        h.merge();
        CHECK(item(1).points == item(1, "idea").points);
        CHECK(item(1).points != knob);
        CHECK(item(2).points.front().value == doctest::Approx(-6));
    }
    CHECK(model::checkInvariants(h.app->head()));
}

TEST_CASE("a send before the effects that an older branch made is merged as it sounds there") {
    // Before 2.33 it carried what plays into the channel, but not the channel's own items.
    const auto older = [](json::Value& song) { song["schema"] = "supple.project/2.32"; };
    Branched h;
    h.run("track.add", R"({"name":"Room","type":"buss"})");
    h.run("track.add", R"({"name":"Empty"})");
    const auto send = [&](const char* branch = "main") {
        const auto* route = h.app->versions().head(branch)->routes.find({Kind::Route, 1});
        REQUIRE(route);
        return *route;
    };
    // The channel "Audio" has an item.
    const auto add = [&](const std::string& what) {
        h.run("route.add", R"({"from":"tr_1","to":"tr_2")" + what + "}");
    };
    const auto set = [&](const std::string& what) {
        h.run("route.set", R"({"route":"sd_1")" + what + "}");
    };
    bool mute = true;
    std::function<void()> main;
    SUBCASE("new") {
        h.branch();
        add(R"(,"tap":"pre_fx")");
    }
    SUBCASE("moved there") {
        add("");
        h.branch();
        set(R"(,"tap":"pre_fx")");
    }
    SUBCASE("turned down as well") {
        add(R"(,"tap":"pre_fx")");
        h.branch();
        set(R"(,"volume_db":-6)");
    }
    SUBCASE("moved behind the fader, where it is heard") {
        add(R"(,"tap":"pre_fx")");
        h.branch();
        set(R"(,"tap":"post_fader")");
        mute = false;
    }
    SUBCASE("of a channel that got its item later") {
        h.run("route.add", R"({"from":"tr_3","to":"tr_2","tap":"pre_fx"})");
        h.branch();
        h.run("item.duplicate", R"({"item":"it_1","track":"tr_3"})");
    }
    SUBCASE("of a channel that something plays into since") {
        add(R"(,"tap":"pre_fx")");
        h.branch();
        h.run("track.set", R"({"track":"tr_1","armed":true})");
        mute = false;
    }
    SUBCASE("of the channels past the pair") {
        h.branch();
        h.run("track.set", R"({"track":"tr_1","channels":4})");
        add(R"(,"tap":"pre_fx","channels":{"from":[1,3,4],"to":[1,1,2]})");
        mute = false;
    }
    SUBCASE("with a drawn mute") {
        add(R"(,"tap":"pre_fx")");
        h.branch();
        h.run("env.add", R"({"route":"sd_1","param":"mute","points":[{"beat":0,"value":0}]})");
    }
    SUBCASE("which main has let sound since") {
        add(R"(,"tap":"pre_fx")");
        h.branch();
        set(R"(,"volume_db":-6)");
        main = [&] { set(R"(,"mute":false)"); };
        mute = false;
    }
    h.age(older);
    if (main) main();
    h.merge();
    CHECK(send().mute == mute);
    CHECK(send().tap == send("idea").tap);
    CHECK(send().channels == send("idea").channels);
    CHECK(send().volumeDb == send("idea").volumeDb);
    for (const auto& e : h.app->head().envelopes) CHECK_FALSE(e.value->active);
    CHECK(model::checkInvariants(h.app->head()));
}

TEST_CASE("a send before the effects that this build made on a branch is merged as it is") {
    Branched h;
    h.run("track.add", R"({"name":"Room","type":"buss"})");
    h.branch();
    h.run("route.add", R"({"from":"tr_1","to":"tr_2","tap":"pre_fx"})");
    h.age(thisBuild);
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
