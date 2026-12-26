// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// track.duplicate: the copy plays by itself what the original does.
#include <doctest/doctest.h>
#include <supple/engine/app.h>
#include <supple/test/result.h>

#include <algorithm>
#include <string>
#include <vector>

#include "rack/rack_app.h"
#include "supple/base/files.h"
#include "supple/model/groups.h"
#include "supple/model/project_file.h"
#include "supple/model/schemas.h"

using namespace supple;
using namespace supple::engine;
using namespace engine_fixture;
using namespace app_test;

namespace {

struct Copies : RackApp {
    static model::Id id(const std::string& text) { return *model::Id::parse(text); }
    const model::Session& s() const { return app->head(); }

    std::vector<model::Id> duplicate(const char* tracks, std::string_view more = "") {
        std::vector<model::Id> made;
        const auto r =
            run("track.duplicate", std::string(R"({"tracks":)") + tracks + std::string(more) + "}");
        for (const auto& t : r.find("tracks")->asArray()) made.push_back(id(t.asString()));
        return made;
    }
    // Two seconds of the left output with only `track` heard.
    std::vector<float> alone(model::Id track) {
        run("track.set", R"({"track":")" + track.str() + R"(","solo":"on"})");
        auto heard = render(s(), 2).audio.channels[0];
        run("history.undo");
        return heard;
    }
    // Opens `project` as a file that some other program wrote.
    void reopen(const std::string& project) {
        const auto file = dir / "edited.json";
        REQUIRE(writeFileAtomic(file, project));
        REQUIRE(app->open(file));
    }
    template <class T, class Pred>
    std::vector<model::Id> which(const model::IdMap<T>& map, Pred&& pred) const {
        std::vector<model::Id> out;
        for (const auto& e : map)
            if (pred(*e.value)) out.push_back(e.id);
        return out;
    }
    std::vector<model::Id> itemsOn(model::Id track) const {
        return which(s().items, [&](const model::Item& i) { return i.track == track; });
    }
    std::vector<model::Id> racksOn(model::Id track) const {
        return which(s().racks, [&](const model::Rack& r) { return r.track == track; });
    }

    // tr_1 "Lead": rk_1 plays its notes, mo_1 its Out, an envelope on the oscillator's pitch and a
    // plug-in in the patch.
    void synth() {
        run("track.add", R"({"name":"Lead"})");
        run("rack.add", R"({"track":"tr_1","name":"Voice"})");
        const auto made = run("rack.patch", R"({"rack":"rk_1","modules":{
            "keys":{"type":"notes"},"osc":{"type":"vco"},"env":{"type":"adsr"},
            "amp":{"type":"vca"},"level":{"plugin":"com.suppleaudio.test.gain"}},
            "cables":[["keys.pitch","osc.pitch"],["keys.gate","env.gate"],["osc.saw","amp.in"],
            ["env.envelope","amp.cv"],["amp.out","level.in_l"],["level.out_l","mo_1.l"]]})");
        run("env.add", R"({"module":")" + made.find("modules")->find("amp")->asString() +
                           R"(","param":"level","points":[{"beat":0,"value":-20},
                              {"beat":4,"value":0}]})");
        run("item.add", R"({"track":"tr_1","bar":1,"notation":"voice v; 1: C4:q E4:q G4:h"})");
    }
};

double loudest(const std::vector<float>& signal) {
    double most = 0;
    for (const float v : signal) most = std::max(most, std::fabs(double(v)));
    return most;
}

}  // namespace

TEST_CASE_FIXTURE(Copies, "track.duplicate: a channel's rack is copied and plays the copy alone") {
    synth();
    const std::string before = model::serializeProject(s());
    const auto original = alone(id("tr_1"));
    REQUIRE(loudest(original) > 0.01);
    const model::Id copy = duplicate(R"(["tr_1"])").front();

    const auto racks = racksOn(copy);
    REQUIRE(racks.size() == 1);
    CHECK(s().racks.find(racks[0])->name == "Voice");
    CHECK(s().modules.size() == 12);
    CHECK(s().cables.size() == 12);
    REQUIRE(s().tracks.find(copy)->record.input);
    const auto* input = s().routes.find(*s().tracks.find(copy)->record.input);
    REQUIRE(input->from.module);
    CHECK(s().modules.find(*input->from.module)->rack == racks[0]);
    CHECK(alone(copy) == original);
    CHECK(alone(id("tr_1")) == original);

    // Another part on the copy is a second voice, and leaves the first as it was.
    const auto item = itemsOn(copy).at(0);
    run("midi.edit",
        R"({"item":")" + item.str() + R"(","ops":[{"op":"move","notes":[0,1,2],"semitones":12}]})");
    CHECK(alone(id("tr_1")) == original);
    CHECK(worst(alone(copy), original) > 0.01);

    CHECK(model::parseProject(model::serializeProject(s())));
    run("history.undo");
    run("history.undo");
    model::Session undone = s();
    undone.next = requireValue(model::parseProject(before)).next;  // ids are not given out again
    CHECK(model::serializeProject(undone) == before);
}

TEST_CASE_FIXTURE(Copies, "track.duplicate: what a rack sends, hears and modulates goes along") {
    synth();                                               // tr_1, rk_1, mo_1 its Out
    run("track.add", R"({"name":"Verb","type":"buss"})");  // tr_2
    run("track.add", R"({"name":"Other"})");               // tr_3
    run("track.add", R"({"name":"Feed"})");                // tr_4
    const auto module = [&](const char* type) {
        const auto made =
            run("module.add", std::string(R"({"rack":"rk_1","type":")") + type + "\"}");
        return made.find("module")->asString();
    };
    const std::string out = module("out"), in = module("in"), mod = module("mod_out");
    run("route.add", R"({"from":{"module":"mo_1"},"to":"tr_2","volume_db":-9})");
    run("route.add", R"({"from":"tr_4","to":{"module":")" + in + "\"}}");
    run("track.set", R"({"track":"tr_3","record_rack":")" + out + "\"}");
    const auto modulate = [&](const char* target) {
        run("modulation.add", R"({"source":{"module":")" + mod + R"(","input":"in_1"},"target":)" +
                                  target + R"(,"depth":-6})");
    };
    modulate(R"({"track":"tr_1","param":"volume"})");
    modulate(R"({"track":"tr_3","param":"volume"})");

    const auto made = requireValue(call("track.duplicate", j(R"({"tracks":["tr_1"]})")));
    const model::Id copy = id(made.find("tracks")->at(0).asString());
    const model::Id rack = racksOn(copy).at(0);
    const auto in_rack = [&](const std::optional<model::Id>& m) {
        return m && s().modules.find(*m)->rack == rack;
    };
    const auto sends = which(s().routes, [&](const model::Route& r) {
        return in_rack(r.from.module) && r.to.track == id("tr_2");
    });
    REQUIRE(sends.size() == 1);
    CHECK(s().routes.find(sends[0])->volumeDb == -9);
    CHECK(which(s().routes, [&](const model::Route& r) {
              return r.from.track == id("tr_4") && in_rack(r.to.module);
          }).size() == 1);
    // A track has one input, and the other track's stays.
    CHECK(which(s().routes, [&](const model::Route& r) {
              return r.to.track == id("tr_3");
          }).size() == 1);
    const auto* warnings = made.find("warnings");
    REQUIRE(warnings);
    REQUIRE(warnings->size() == 1);
    CHECK(warnings->at(0).find("code")->asString() == "track.not_copied");
    // The copy is moved by its own rack; what is outside is not moved twice.
    const auto moved = which(s().modulations,
                             [&](const model::Modulation& m) { return in_rack(m.source.module); });
    REQUIRE(moved.size() == 1);
    CHECK(s().modulations.find(moved[0])->target.object == copy);
    CHECK(s().modulations.size() == 3);
}

TEST_CASE_FIXTURE(Copies, "track.duplicate: launcher clips stand in the copy's cells") {
    synth();
    for (const char* name : {"Verse", "Chorus"})
        run("scene.add", std::string(R"({"name":")") + name + "\"}");
    run("clip.add", R"({"track":"tr_1","scene":"sc_2","notation":"voice v; 1: C3:w",
        "name":"Riff"})");
    const model::Id copy = duplicate(R"(["tr_1"])").front();
    const auto clips = which(s().clips, [&](const model::Clip& c) { return c.track == copy; });
    REQUIRE(clips.size() == 1);
    const model::Clip& clip = *s().clips.find(clips[0]);
    CHECK(clip.scene == id("sc_2"));
    CHECK(clip.name == "Riff");
    REQUIRE(clip.activeTake);
    CHECK(clip.takes == std::vector{*clip.activeTake});
    const model::Clip& first = *s().clips.find(id("cl_1"));
    const auto source = [&](const model::Clip& c) {
        return *s().takes.find(*c.activeTake)->source;
    };
    CHECK(source(clip) != source(first));
    CHECK(s().midi.find(source(clip))->sequence == s().midi.find(source(first))->sequence);
}

TEST_CASE_FIXTURE(Copies, "track.duplicate: a sidechain keys the copy, from the copied key") {
    run("track.add", R"({"name":"Kick"})");
    run("track.add", R"({"name":"Bass"})");
    run("fx.add", R"({"track":"tr_2","plugin":"com.suppleaudio.test.keymix"})");
    run("route.add", R"({"from":"tr_1","fx":"fx_1","volume_db":-3})");
    const auto keysInto = [&](model::Id track) {
        const model::Id fx = s().tracks.find(track)->chain.at(0);
        std::vector<std::optional<model::Id>> from;
        for (const auto& r : s().routes)
            if (r.value->to.fx == fx) {
                from.push_back(r.value->from.track);
                CHECK(r.value->volumeDb == -3);
            }
        return from;
    };
    const model::Id bass = duplicate(R"(["tr_2"])").front();
    CHECK(keysInto(bass) == std::vector<std::optional<model::Id>>{id("tr_1")});
    run("history.undo");
    const auto both = duplicate(R"(["tr_1","tr_2"])");
    CHECK(keysInto(both[1]) == std::vector<std::optional<model::Id>>{both[0]});
    CHECK(keysInto(id("tr_2")) == std::vector<std::optional<model::Id>>{id("tr_1")});
}

TEST_CASE_FIXTURE(Copies, "track.duplicate: what goes into a frozen print is left out of a copy") {
    // tr_1 keys the plug-in of tr_2 and sends it its notes, and tr_3 its level.
    run("track.add", R"({"name":"Kick"})");
    run("track.add", R"({"name":"Bass"})");
    run("track.add", R"({"name":"Room","type":"buss"})");
    run("fx.add", R"({"track":"tr_2","plugin":"com.suppleaudio.test.keymix"})");
    run("route.add", R"({"from":"tr_1","fx":"fx_1"})");
    run("route.add", R"({"from":"tr_1","to":"tr_2","midi":{}})");
    run("route.add", R"({"from":"tr_1","to":"tr_3","volume_db":-6})");
    run("item.add", R"({"track":"tr_2","bar":1,"notation":"voice v; 1: C4:w"})");
    run("track.freeze", R"({"track":"tr_2"})");
    const std::size_t routes = s().routes.size();
    const model::Track bass = *s().tracks.find(id("tr_2"));

    const auto r = run("track.duplicate", R"({"tracks":["tr_1"]})");
    const model::Id copy = id(r.find("tracks")->at(0).asString());
    CHECK(s().routes.size() == routes + 1);
    CHECK(which(s().routes, [&](const model::Route& x) {
              return x.from.track == copy && x.to.track == id("tr_3") && x.volumeDb == -6;
          }).size() == 1);
    CHECK(*s().tracks.find(id("tr_2")) == bass);
    std::vector<std::string> left;
    REQUIRE(r.find("warnings"));
    for (const auto& w : r.find("warnings")->asArray()) {
        CHECK(w.find("code")->asString() == "track.not_copied");
        CHECK(w.find("message")->asString().find("tr_2") != std::string::npos);
        left.push_back(w.find("path")->asString());
    }
    CHECK(left == std::vector<std::string>{"/routes/sd_1", "/routes/sd_2"});

    // Nothing is left out once it isn't.
    run("history.undo");
    run("track.unfreeze", R"({"track":"tr_2"})");
    const auto whole = duplicate(R"(["tr_1"])");
    CHECK(which(s().routes, [&](const model::Route& x) {
              return x.from.track == whole[0];
          }).size() == 3);
}

TEST_CASE_FIXTURE(Copies, "track.duplicate: a buss brings its tracks and the sends among them") {
    run("track.add", R"({"name":"Drums","type":"buss"})");                 // tr_1
    run("track.add", R"({"name":"Room","type":"buss","parent":"tr_1"})");  // tr_2
    run("track.add", R"({"name":"Kick","parent":"tr_1"})");                // tr_3
    run("track.add", R"({"name":"Verb","type":"buss"})");                  // tr_4
    run("track.add", R"({"name":"Outside"})");                             // tr_5
    run("route.add", R"({"from":"tr_3","to":"tr_2","volume_db":-6})");
    run("route.add", R"({"from":"tr_3","to":"tr_4","volume_db":-12})");
    run("route.add", R"({"from":"tr_5","to":"tr_2"})");
    run("item.add", R"({"track":"tr_3","bar":1,"notation":"voice v; 1: C2:q r:*"})");
    run("project.set", R"({"name":"Song"})");
    const auto children = [&](model::Id t) { return s().tracks.find(t)->children; };

    // Naming a track of the buss as well changes nothing.
    const auto made = duplicate(R"(["tr_3","tr_1"])");
    const model::Id kick = made[0], drums = made[1];
    CHECK(children(id("tr_1")) == std::vector{id("tr_2"), id("tr_3")});
    REQUIRE(children(drums).size() == 2);
    CHECK(children(drums)[1] == kick);
    const model::Id room = children(drums)[0];
    CHECK(s().tracks.find(room)->name == "Room");
    CHECK(children(model::kMaster) == std::vector{id("tr_1"), drums, id("tr_4"), id("tr_5")});
    CHECK(itemsOn(kick).size() == 1);
    std::vector<std::pair<model::Id, double>> sends;
    for (const auto& r : s().routes)
        if (r.value->from.track == kick) sends.emplace_back(*r.value->to.track, r.value->volumeDb);
    CHECK(sends == std::vector<std::pair<model::Id, double>>{{room, -6}, {id("tr_4"), -12}});
    // What others send into the buss goes to the original alone.
    CHECK(which(s().routes, [&](const model::Route& r) {
              return r.from.track == id("tr_5");
          }).size() == 1);
}

TEST_CASE_FIXTURE(Copies, "track.duplicate: a copy is as loud under its VCA as the original") {
    for (const char* name : {"A", "B", "C"})
        run("track.add", std::string(R"({"name":")") + name + "\"}");
    run("group.add", R"({"name":"Pair","members":["tr_1","tr_2"],"links":["edit"]})");
    run("vca.add", R"({"group":"gr_1","volume_db":-6})");
    run("group.add", R"({"name":"All","members":["tr_3"]})");
    run("vca.add", R"({"group":"gr_2","volume_db":-2,"followers":["gr_1"]})");
    run("env.add", R"({"group":"gr_1","param":"volume","points":[{"beat":0,"value":-6}]})");
    const auto level = [&](model::Id track) {
        return model::effectiveTrackLevel(s(), track, 0).appliedDb;
    };
    REQUIRE(level(id("tr_1")) == doctest::Approx(-8));
    SUBCASE("one of the group joins it") {
        const model::Id copy = duplicate(R"(["tr_1"])").front();
        CHECK(level(copy) == doctest::Approx(-8));
        CHECK(s().groups.find(id("gr_1"))->members == std::vector{id("tr_1"), id("tr_2"), copy});
        CHECK(s().groups.size() == 2);
    }
    SUBCASE("the whole group is copied with its fader") {
        const auto made = duplicate(R"(["tr_1","tr_2"])");
        CHECK(level(made[0]) == doctest::Approx(-8));
        CHECK(s().groups.find(id("gr_1"))->members == std::vector{id("tr_1"), id("tr_2")});
        REQUIRE(s().groups.size() == 3);
        const auto own = model::trackGroups(s(), made[0]);
        REQUIRE(own.size() == 1);
        CHECK(s().groups.find(own[0])->members == made);
        CHECK(s().groups.find(own[0])->links == std::vector<std::string>{"edit"});
        CHECK(which(s().envelopes, [&](const model::Envelope& e) {
                  return e.target.object == own[0];
              }).size() == 1);
        // The VCA above holds both.
        CHECK(s().groups.find(id("gr_2"))->vca->followers == std::vector{id("gr_1"), own[0]});
    }
}

TEST_CASE_FIXTURE(Copies, "track.duplicate: grouped items are grouped again, apart from theirs") {
    run("track.add", "{}");
    for (int bar : {1, 2, 3})
        run("item.add", R"({"track":"tr_1","bar":)" + std::to_string(bar) +
                            R"(,"notation":"voice v; 1: C4:w"})");
    auto doc = model::projectToJson(s());
    for (const char* item : {"it_1", "it_2"}) doc["items"][item]["group"] = "gr_7";
    reopen(json::writeCanonical(doc));
    const model::Id copy = duplicate(R"(["tr_1"])").front();
    const auto items = itemsOn(copy);
    REQUIRE(items.size() == 3);
    const auto group = [&](model::Id item) { return s().items.find(item)->group; };
    CHECK(group(items[0]));
    CHECK(group(items[0]) != group(id("it_1")));
    CHECK(group(items[0]) == group(items[1]));
    CHECK_FALSE(group(items[2]));
}

TEST_CASE_FIXTURE(Copies, "track.duplicate: a linked capture follows the rack it was copied with") {
    synth();
    run("track.add", R"({"name":"Print"})");  // tr_2
    const std::string keys =
        which(s().modules, [](const model::RackModule& m) { return m.type == model::kNotesModule; })
            .at(0)
            .str();
    run("rack.capture", R"({"rack":"rk_1","pitch":")" + keys + R"(.pitch","gate":")" + keys +
                            R"(.gate","track":"tr_2","beats":4,"link":true})");
    const auto statuses = [&] {
        std::vector<std::string> out;
        const auto listed = run("rack.capture.links");
        for (const auto& row : listed.find("links")->asArray())
            out.push_back(row.find("rack")->asString() + " " + row.find("status")->asString());
        return out;
    };
    REQUIRE(statuses() == std::vector<std::string>{"rk_1 current"});
    const auto made = duplicate(R"(["tr_1","tr_2"])");
    const std::string rack = racksOn(made[0]).at(0).str();
    CHECK(statuses() == std::vector<std::string>{"rk_1 current", rack + " current"});
    // A link that was stale still is.
    run("track.remove", R"({"track":")" + made[0].str() + "\"}");
    run("module.set", R"({"module":")" + keys + R"(","bypass":true})");
    REQUIRE(statuses().front() == "rk_1 stale");
    duplicate(R"(["tr_1","tr_2"])");
    CHECK(statuses().back().ends_with(" stale"));
}

TEST_CASE_FIXTURE(Copies, "track.duplicate: a step from before copies the strip alone again") {
    synth();
    run("track.add", R"({"name":"Drums","type":"buss"})");  // tr_2
    run("track.move", R"({"track":"tr_1","parent":"tr_2"})");
    const auto before = s();
    duplicate(R"(["tr_2"])");
    const auto* made = app->versions().version(app->head().version);
    auto steps = made->txn.invocations;
    REQUIRE(steps.size() == 1);
    REQUIRE(steps[0].args.find("whole"));
    REQUIRE(steps[0].args.find("whole")->asBool());
    const auto again = [&] {
        return requireValue(app->history().replay(registry, before, steps, made->id + 1)).session;
    };
    CHECK(again().tracks.size() == before.tracks.size() + 2);
    CHECK(again().racks.size() == 2);
    steps[0].args.asObject().erase("whole");
    CHECK(again().tracks.size() == before.tracks.size() + 1);
    CHECK(again().racks.size() == 1);
    CHECK(again().items.size() == before.items.size());
}

TEST_CASE_FIXTURE(Copies, "track.duplicate: racks and clips past the project's limits refuse it") {
    synth();
    model::EditTxn t(s(), s().version + 1);
    while (t.all<model::Rack>().size() < model::kMaxRacks)
        t.create(model::Rack{id("tr_1"), "", {}});
    reopen(model::serializeProject(requireValue(t.commit())));
    const auto refused = requireError(call("track.duplicate", j(R"({"tracks":["tr_1"]})")));
    CHECK(refused.code == "rack.limit");
    CHECK(s().tracks.size() == 2);
}
