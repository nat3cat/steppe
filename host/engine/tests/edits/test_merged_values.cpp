// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Steps of a branch that name values which were so there already, on a main that has changed them:
// what a merge makes of the values, and of what would follow from them.
#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "edits/branched_host.h"
#include "engine_fixture.h"

using engine_fixture::EngineRegistry;
using namespace warp_test;

namespace {

struct Values : Branched {
    void on(const char* branch) {
        run("branch.switch", std::string(R"({"name":")") + branch + "\"}");
    }
    void fork(const char* branch) {
        run("branch.create", std::string(R"({"name":")") + branch + "\"}");
    }
    json::Value into(const char* from, const char* into) {
        return run("branch.merge",
                   std::string(R"({"from":")") + from + R"(","into":")" + into + "\"}");
    }
    const model::Session& at(const char* branch = "main") const {
        return *app->versions().head(branch);
    }
    const model::Track& track(unsigned n, const char* branch = "main") const {
        return *at(branch).tracks.find({Kind::Track, n});
    }
    const model::Item& item(unsigned n, const char* branch = "main") const {
        return *at(branch).items.find({Kind::Item, n});
    }
    double start(unsigned n, const char* branch = "main") const {
        return model::itemSpan(at(branch), item(n, branch)).startBeat;
    }
    double firstPoint(unsigned env) const {
        return at().envelopes.find({Kind::Envelope, env})->points.front().pos;
    }
    // The plug-ins of a chain by their labels.
    std::vector<std::string> chain(unsigned track, const char* branch = "main",
                                   bool input = false) const {
        std::vector<std::string> out;
        const auto& t = this->track(track, branch);
        for (const Id id : input ? t.inputChain : t.chain)
            out.push_back(at(branch).fx.find(id)->label);
        return out;
    }
    std::string add(const char* label, const std::string& place) {
        const auto made = run("fx.add", R"({"plugin":"com.suppleaudio.test.gain",)" + place + "}");
        const std::string id = made.find("fx")->asString();
        run("fx.set", R"({"fx":")" + id + R"(","label":")" + label + "\"}");
        return id;
    }
};

constexpr const char* kLinkedVolume =
    R"({"name":"Pair","members":["tr_1","tr_2"],"links":["volume"]})";

}  // namespace

TEST_CASE(
    "an item that a branch moved to another track takes its automation from where main has it") {
    // The window sends the place with the track.
    for (const bool before : {false, true}) {
        CAPTURE(before);
        Values h;
        h.run("track.add");
        h.run("fx.add", R"({"take":"tk_1","plugin":"com.suppleaudio.test.gain"})");
        h.run("item.move", R"({"item":"it_1","position":4})");
        const char* drawn = R"({"fx":"fx_1","param":"gain",
            "points":[{"beat":4,"value":-12},{"beat":7,"value":0}]})";
        if (before) h.run("env.add", drawn);
        h.branch();
        h.run("item.move", R"({"item":"it_1","position":4,"track":"tr_2"})");
        h.on("main");
        if (!before) h.run("env.add", drawn);
        h.run("item.move", R"({"item":"it_1","position":8})");
        if (before)  // so that both have changed it
            h.run("env.points.set",
                  R"({"env":"en_1","points":[{"beat":8,"value":-6},{"beat":9,"value":0}]})");
        h.merge();
        CHECK(h.item(1).track == Id{Kind::Track, 2});
        CHECK(h.start(1) == 8);
        CHECK(h.firstPoint(1) == doctest::Approx(8));
    }
}

TEST_CASE("a level that a branch named as it was does not turn main's other tracks up") {
    Values h;
    h.run("track.add");
    h.branch();
    h.run("track.set", R"({"track":"tr_1","volume_db":0,"mute":true})");
    h.on("main");
    h.run("track.set", R"({"track":"tr_1","volume_db":-6})");
    h.run("track.set", R"({"track":"tr_2","volume_db":-10})");
    h.run("group.add", kLinkedVolume);
    h.merge();
    CHECK(h.track(1).mute);
    CHECK(h.track(1).volumeDb == -6);
    CHECK(h.track(2).volumeDb == -10);
}

TEST_CASE("a timebase that a branch named as it was does not move main's items") {
    Values h;
    h.run("item.move", R"({"item":"it_1","position":8})");
    h.run("track.set", R"({"track":"tr_1","timebase":"beats"})");
    h.branch();
    h.run("track.set", R"({"track":"tr_1","timebase":"beats","pan":20})");
    h.on("main");
    h.run("track.set", R"({"track":"tr_1","timebase":"time"})");
    const double place = h.item(1).position;
    h.merge();
    CHECK(h.track(1).pan == 20);
    CHECK(h.item(1).position == place);
    CHECK(h.start(1) == doctest::Approx(8));
}

TEST_CASE("a tempo that a branch set as it was leaves main's") {
    Values h;
    h.run("tempo.set", R"({"points":[{"beat":0,"bpm":100},{"beat":16,"bpm":140,"ramp":true}]})");
    h.branch();
    h.run("tempo.set", R"({"points":[{"beat":0,"bpm":100},{"beat":16,"bpm":140,"ramp":true}]})");
    h.run("track.add", R"({"name":"Idea"})");
    h.on("main");
    h.run("tempo.set", R"({"points":[{"beat":0,"bpm":90}]})");
    h.merge();
    CHECK(h.at().timeMap->bpmAt(0) == 90);
    CHECK(h.at().tempo.size() == 1);
    CHECK(h.track(2).name == "Idea");
}

TEST_CASE("the take that a branch chose by its number is the one that main plays") {
    Values h;
    h.run("take.add", R"({"item":"it_1"})");
    h.run("take.add", R"({"item":"it_1"})");
    h.run("take.activate", R"({"item":"it_1","index":2})");
    h.branch();
    h.run("take.activate", R"({"item":"it_1","index":1})");
    const auto chosen = h.item(1, "idea").activeTake;
    h.on("main");
    h.run("take.remove", R"({"take":"tk_1"})");
    h.merge();
    CHECK(h.item(1).activeTake == chosen);
}

TEST_CASE("a comp that a branch made by the numbers of takes plays the same takes on main") {
    // The window names them so. Both have added one, main's first.
    Values h;
    h.branch();
    const auto add = [&](const char* branch, const char* name) {
        h.on(branch);
        h.run("take.add", R"({"item":"it_1","from":"tk_1"})");
        h.run("take.set", R"({"take":")" + h.item(1, branch).takes.back().str() + R"(","name":")" +
                              name + "\"}");
    };
    add("idea", "Idea");
    const double beats = model::itemLengthBeats(h.at("idea"), h.item(1, "idea"));
    h.run("take.comp", json::writeCompact(json::Value::object(
                           {{"item", "it_1"},
                            {"spans", json::Value(json::Array{json::Value::object(
                                          {{"from", 0}, {"to", beats}, {"index", 1}})})}})));
    REQUIRE(h.at("idea").items.size() == 1);
    REQUIRE(h.at("idea").takes.find(*h.item(1, "idea").activeTake)->name == "Idea");
    add("main", "Main");
    h.merge();
    CHECK(h.at().takes.find(*h.item(1).activeTake)->name == "Idea");
}

TEST_CASE("what a merge may leave out of a step has been looked through") {
    // Each of these arguments sets one thing to what it says, and leaves it as it is if it isn't
    // given. A command that is new here has to do the same: an argument that says which object or
    // place another one means belongs to CommandMetadata::details.
    const std::map<std::string, std::string> values{
        {"autoitem.set", "amplitude baseline length loop name points position source_length"},
        {"cable.set", "amount color"},
        {"chord.set", "symbol to"},
        {"clip.move", "scene track"},
        {"clip.set",
         "color context context_at fade_in fade_in_shape fade_out fade_out_shape "
         "follow gain_db length loop mode mute name quantize"},
        {"env.set", "active mode visible"},
        {"fx.set",
         "auto_bypass_on_silence bypass isolation label midi_output offline oversampling "
         "parallel pdc pins wet"},
        {"group.set", "active color links name"},
        {"item.move", "bar position track"},
        {"item.set",
         "bar color fade_in fade_in_shape fade_out fade_out_shape gain_db length "
         "locked loop mute name position timebase"},
        {"key.set", "scale to tonic"},
        {"marker.set", "color name pos"},
        {"modulation.set", "depth enabled lane source target"},
        {"module.set", "bypass device label params preset source source_sends x y"},
        {"project.set",
         "author console9 console_decode console_encode history_budget_bytes name "
         "notes pan_law render timebase timecode title"},
        {"rack.set", "align name track"},
        {"region.set", "color end name section start"},
        {"route.set", "channels from fx midi mono mute pan phase_invert tap to to_midi volume_db"},
        {"scene.set", "color name"},
        {"take.set",
         "channel_mode context follow gain_db name pan pitch pitch_mode playrate "
         "preserve_pitch rebase_seconds start_offset"},
        {"track.set",
         "armed chain_midi channels collapsed color hw_output lane_mute midi_channel "
         "monitor mono mute name notes pan pan_law pan_left pan_mode pan_right "
         "parent_send phase_invert record_input record_midi record_mode record_rack "
         "solo timebase type volume_db width"},
        {"transport.playrate.set", "preserve_pitch rate"},
        {"vca.members.set", "tracks vcas"},
        {"vca.set", "followers mute solo volume_db"},
    };
    // These say one thing with all of their arguments. Where nothing came of it on the branch, a
    // merge leaves the command out.
    const std::set<std::string> whole{
        "context.write",     "env.points.set",    "fx.learn.set", "fx.move",
        "fx.param.set",      "fx.patch.merge",    "fx.patch.set", "fx.preset.load",
        "group.members.set", "midi.edit",         "midi.write",   "module.learn.set",
        "rack.arrange",      "route.learn.set",   "scene.move",   "take.activate",
        "take.hits.set",     "take.stretch.move", "tempo.set",    "timesig.set",
        "track.learn.set",   "track.move",        "vca.learn.set"};
    std::map<std::string, std::string> found;
    std::set<std::string> together;
    EngineRegistry registry;
    for (const cmd::CommandInfo* info : registry.all()) {
        if (info->sets != cmd::Sets::Nothing) CHECK(info->kind == cmd::Kind::Edit);
        if (info->sets == cmd::Sets::Together) together.insert(info->name);
        if (info->sets != cmd::Sets::Values) continue;
        auto names = info->values();
        std::ranges::sort(names);
        std::string& line = found[info->name];
        for (const std::string_view name : names)
            line += (line.empty() ? "" : " ") + std::string(name);
    }
    CHECK(together == whole);
    CHECK(found == values);
}

TEST_CASE("a step is merged alike whichever way it takes") {
    // Straight from the branch it was made on, or through another that has had it.
    for (const bool through : {false, true}) {
        CAPTURE(through);
        Values h;
        h.run("track.add");
        h.run("item.paste", R"({"items":[{"item":"it_1","track":"tr_2","position":0}]})");
        for (const char* branch : {"x", "idea"}) h.fork(branch);
        h.on("main");
        h.run("group.add",
              R"({"name":"Pair","members":["tr_1","tr_2"],"links":["volume","edit"]})");
        h.on("x");
        h.run("track.set", R"({"track":"tr_1","volume_db":-6})");
        h.run("item.move", R"({"item":"it_1","position":8})");
        h.on("idea");
        h.run("track.add", R"({"name":"Idea"})");
        if (through) {
            h.into("x", "idea");
            CHECK(h.track(2, "idea").volumeDb == 0);
            CHECK(h.start(2, "idea") == 0);
        }
        h.on("main");
        h.into(through ? "idea" : "x", "main");
        CHECK(h.track(1).volumeDb == -6);
        CHECK(h.track(2).volumeDb == -6);
        CHECK(h.start(1) == 8);
        CHECK(h.start(2) == 8);
    }
}

TEST_CASE(
    "main gets the levels that a branch has, though a group that it took over came first on main") {
    Values h;
    h.run("track.add");
    h.branch();
    h.run("track.set", R"({"track":"tr_1","volume_db":-6})");
    h.on("main");
    h.run("group.add", kLinkedVolume);
    h.into("main", "idea");
    REQUIRE(h.track(2, "idea").volumeDb == 0);
    h.run("track.set", R"({"track":"tr_2","name":"Main went on"})");
    h.merge();
    CHECK(h.track(1).volumeDb == -6);
    CHECK(h.track(2).volumeDb == 0);
    CHECK(h.track(2).name == "Main went on");
}

TEST_CASE("main plays a chain in the order in which its branch does") {
    // As the window adds them, at the end; or both at the start.
    for (const bool input : {false, true})
        for (const bool first : {false, true}) {
            CAPTURE(input);
            CAPTURE(first);
            Values h;
            std::string place = R"("track":"tr_1")";
            if (input) place += R"(,"chain":"input")";
            if (first) place += R"(,"index":0)";
            h.branch();
            h.add("Idea", place);
            h.on("main");
            h.add("Main", place);
            h.into("main", "idea");
            const auto heard = h.chain(1, "idea", input);
            CHECK(heard == (first ? std::vector<std::string>{"Main", "Idea"}
                                  : std::vector<std::string>{"Idea", "Main"}));
            h.run("track.set", R"({"track":"tr_1","name":"Main went on"})");
            h.merge();
            CHECK(h.chain(1, "main", input) == heard);
            CHECK(h.track(1).name == "Main went on");
        }
}

TEST_CASE("a plug-in goes between the same others as on its branch") {
    // By its number alone it would be elsewhere: main has one more at the start.
    for (const bool input : {false, true}) {
        CAPTURE(input);
        Values h;
        const std::string place = input ? R"("track":"tr_1","chain":"input")" : R"("track":"tr_1")";
        h.add("First", place);
        const auto last = h.add("Last", place);
        h.branch();
        h.add("New", place + R"(,"index":1)");
        h.on("main");
        h.add("Main", place + R"(,"index":0)");
        h.merge();
        CHECK(h.chain(1, "main", input) ==
              std::vector<std::string>{"Main", "First", "New", "Last"});
        h.on("idea");
        h.run("fx.move", R"({"fx":")" + last + R"(","index":1})");
        CHECK(h.chain(1, "idea", input) == std::vector<std::string>{"First", "Last", "New"});
        h.merge();
        CHECK(h.chain(1, "main", input) ==
              std::vector<std::string>{"Main", "First", "Last", "New"});
    }
}

TEST_CASE("a plug-in is put in or moved also where main has fewer in the chain by then") {
    for (const bool moved : {false, true}) {
        CAPTURE(moved);
        Values h;
        const auto first = h.add("First", R"("track":"tr_1")");
        const auto last = h.add("Last", R"("track":"tr_1")");
        if (moved) h.add("New", R"("track":"tr_1","index":0)");
        h.branch();
        if (moved)
            h.run("fx.move", R"({"fx":")" + h.track(1).chain.front().str() + R"(","index":2})");
        else
            h.add("New", R"("track":"tr_1","index":2)");
        h.on("main");
        h.run("fx.remove", R"({"fx":")" + last + "\"}");
        h.merge();
        CHECK(h.chain(1) == std::vector<std::string>{"First", "New"});
        CHECK(h.track(1).chain.front().str() == first);
    }
}

TEST_CASE("a merge leaves main's own plug-ins in their order") {
    // Main goes over to the branch's line, since both had touched the level, and its own steps come
    // last there.
    Values h;
    h.branch();
    h.add("Idea", R"("track":"tr_1")");
    h.on("main");
    h.fork("other");
    h.run("track.set", R"({"track":"tr_1","volume_db":-3})");
    h.run("track.set", R"({"track":"tr_1","volume_db":0})");
    h.on("main");
    h.run("track.set", R"({"track":"tr_1","volume_db":-6})");
    h.add("Main", R"("track":"tr_1")");
    h.into("idea", "main");
    h.into("idea", "other");
    const auto heard = h.chain(1);
    CHECK(heard == std::vector<std::string>{"Main", "Idea"});
    const auto merged = h.into("other", "main");
    CHECK(merged.find("fast_forward")->asBool());
    CHECK(h.chain(1) == heard);
    CHECK(h.track(1).volumeDb == -6);
}
