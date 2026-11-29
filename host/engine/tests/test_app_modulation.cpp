// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The modulation commands (ADR-0096 M5): routes added, refused, copied and
// removed with the tracks, takes and FX they touch, cycles refused, and the
// codes each command answers. Its own entry so test_app fits a native CI
// runner (round 227); the shared helpers are app_test_support.h.
#include <doctest/doctest.h>
#include "../../../tests/file_platform.h"
#if !defined(_WIN32)
#include <poll.h>
#include <unistd.h>
#else
#include <fcntl.h>
#include <io.h>
#include <share.h>
#include <sys/stat.h>
#endif

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <regex>
#include <set>
#include <thread>
#include <tuple>

#include <supple/audio/audio_file.h>
#include <supple/base/files.h>
#include <supple/base/sha256.h>
#include <supple/base/sleep.h>
#include <supple/diagctx/inventory.h>
#include <supple/engine/app.h>
#if defined(SUPPLE_TEST_JACK)
#include <supple/engine/jack.h>
#endif
#include <supple/host/clap_host.h>
#include <supple/model/project_file.h>
#include <supple/model/schemas.h>
#include <supple/params/params.h>

#include <supple/analysis/analysis.h>
#include <atomic>
#if defined(SUPPLE_TEST_JACK)
#include "fake_jack.h"
#endif
#include "app_test_support.h"
#include "audition_loader.h"
#include "bridge_patience.h"
#include "command_validation.h"
#include "history_sequence.h"
#include "recording.h"
#include "render_commands.h"
#include "source_preparation.h"

using namespace supple;
using namespace supple::engine;
namespace fs = std::filesystem;
using namespace app_test;

TEST_CASE("modulation commands: add, a depth drag as one undo step, list and remove") {
    Root root;
    auto app = makeApp(root.path);
    cmd::Registry registry;
    registerEngineCommands(registry);
    cmd::Dispatcher d(registry, *app);
    app->setupFixture(d, "song_with_mod_out");
    auto run = [&](std::string name, std::string_view args, cmd::Origin origin = kTest) {
        auto r = d.execute({std::move(name), j(args), std::move(origin)});
        REQUIRE_MESSAGE(r, (r ? "" : r.error().toString()));
        return *r;
    };
    auto added = run("modulation.add", R"({"source": {"module": "mo_2", "input": "in_1"},
        "target": {"fx": "fx_1", "param": "gain"}, "depth": 0.25})");
    CHECK(added["modulation"].asString() == "mr_1");
    const model::Id route{model::Kind::Modulation, 1};
    const auto depth = [&] { return app->view().modulations.find(route)->depth; };
    cmd::Origin drag = kTest;
    drag.gesture = "depth-drag";
    for (double v : {0.3, 0.4, 0.5}) {
        json::Value args = j(R"({"modulation": "mr_1"})");
        args["depth"] = v;
        auto r = d.execute({"modulation.set", std::move(args), drag});
        REQUIRE_MESSAGE(r, (r ? "" : r.error().toString()));
    }
    CHECK(depth() == 0.5);
    run("history.undo", "{}");
    CHECK(depth() == 0.25);  // the drag was one step
    run("history.redo", "{}");
    // Nothing is cabled into mo_2.in_1 yet: the route carries nothing.
    CHECK(run("modulation.list", R"({"fx": "fx_1"})")["modulations"]
              .at(0)
              .find("inert")
              ->asString() == "source");
    const auto telemetry = run("modulation.telemetry", "{}")["modulations"].at(0);
    CHECK_FALSE(telemetry.find("low"));
    CHECK_FALSE(telemetry.find("high"));
    const std::string lfo =
        run("module.add", R"({"rack": "rk_1", "type": "lfo"})")["module"].asString();
    json::Value cable = json::Value::object();
    cable["from"] = lfo + ".out";
    cable["to"] = "mo_2.in_1";
    REQUIRE(d.execute({"cable.add", cable, kTest}));
    auto listed = run("modulation.list", R"({"fx": "fx_1"})");
    REQUIRE(listed["modulations"].size() == 1);
    auto row = listed["modulations"].at(0);
    REQUIRE(row["fed_by"].asArray().size() == 1);
    CHECK(row["fed_by"].at(0).find("module")->asString() == lfo);
    CHECK(row["fed_by"].at(0).find("type")->asString() == "com.suppleaudio.rack.lfo");
    CHECK(run("modulation.telemetry", "{}")["modulations"].at(0).find("low"));
    CHECK(row["modulation"].asString() == "mr_1");
    CHECK(row["source"]["module"].asString() == "mo_2");
    CHECK(row["target"]["fx"].asString() == "fx_1");
    CHECK(row["target"]["param"].asString() == "gain");
    CHECK(row["depth"].asDouble() == 0.5);
    CHECK(row["range"].asString() == "bipolar");
    CHECK_FALSE(row.find("inert"));
    CHECK(run("modulation.list", R"({"rack": "rk_1"})")["modulations"].size() == 1);
    CHECK(run("modulation.list", R"({"track": "tr_1"})")["modulations"].size() == 1);
    const auto text = run("session.describe", "{}")["text"].asString();
    CHECK(text.find("modulation: mr_1 mo_2.in_1→fx_1 gain +0.5") != std::string::npos);
    run("modulation.set", R"({"modulation": "mr_1", "enabled": false, "lane": false})");
    CHECK_FALSE(app->view().modulations.find(route)->enabled);
    CHECK_FALSE(app->view().modulations.find(route)->lane);
    run("modulation.remove", R"({"modulation": "mr_1"})");
    CHECK(app->view().modulations.empty());
}

TEST_CASE("modulation commands refuse what cannot be modulated, with a hint") {
    Root root;
    auto app = makeApp(root.path);
    cmd::Registry registry;
    registerEngineCommands(registry);
    cmd::Dispatcher d(registry, *app);
    app->setupFixture(d, "song_with_modulation");
    const auto refused = [&](std::string name, std::string_view args, std::string_view code,
                             std::string_view path) {
        CAPTURE(args);
        auto r = d.execute({std::move(name), j(args), kTest});
        REQUIRE_FALSE(r);
        CHECK(r.error().code == code);
        CHECK(r.error().path == "/args" + std::string(path));  // the bus adds /args
        CHECK_FALSE(r.error().hint.empty());
    };
    const std::string from = R"("source": {"module": "mo_2", "input": "in_2"})";
    refused(
        "modulation.add",
        R"({"source": {"module": "mo_1", "input": "in_1"}, "target": {"fx": "fx_1", "param": "gain"}, "depth": 0.1})",
        "modulation.source", "/source/module");
    refused("modulation.add",
            "{" + from + R"(, "target": {"track": "tr_1", "param": "solo"}, "depth": 1})",
            "modulation.target", "/target/param");
    refused("modulation.add",
            "{" + from + R"(, "target": {"track": "tr_1", "param": "volume"}, "depth": 60})",
            "modulation.depth", "/depth");
    refused("modulation.add",
            "{" + from + R"(, "target": {"track": "tr_0", "param": "width"}, "depth": 10})",
            "modulation.target", "/target/param");
    refused("modulation.add",
            "{" + from + R"(, "target": {"track": "tr_9", "param": "pan"}, "depth": 10})",
            "modulation.target", "/target/track");
    refused("modulation.add",
            "{" + from + R"(, "target": {"fx": "fx_1", "param": "latency"}, "depth": 0.1})",
            "modulation.target", "/target/param");
    refused("modulation.add",
            "{" + from + R"(, "target": {"fx": "fx_1", "param": "nope"}, "depth": 0.1})",
            "modulation.target", "/target/param");
    refused("modulation.add",
            "{" + from + R"(, "target": {"fx": "fx_9", "param": "gain"}, "depth": 0.1})",
            "modulation.target", "/target/fx");
    refused("modulation.add",
            "{" + from +
                R"(, "target": {"fx": "fx_1", "track": "tr_1", "param": "gain"}, "depth": 0.1})",
            "modulation.target", "/target");
    refused("modulation.add",
            "{" + from + R"(, "target": {"fx": "fx_1", "param": "gain"}, "depth": 1.5})",
            "modulation.depth", "/depth");
    refused(
        "modulation.add",
        R"({"source": {"module": "mo_2", "input": "in_1"}, "target": {"fx": "fx_1", "param": "gain"}, "depth": 0.1})",
        "modulation.duplicate", "/target");
    refused("modulation.set", R"({"modulation": "mr_1", "depth": -2})", "modulation.depth",
            "/depth");
    refused("modulation.set", R"({"modulation": "mr_7", "depth": 0.1})", "mr.unknown",
            "/modulation");
    refused("modulation.remove", R"({"modulation": "mr_7"})", "mr.unknown", "/modulation");
    CHECK(app->view().modulations.size() == 1);
}

TEST_CASE("modulation commands: a modulated track analyzes and renders as a stem") {
    // The builder's journey: modulate made a Modulators rack on its own
    // channel, which a track's upstream session once dropped while keeping
    // the route (engine.cycle). A stem keeps it as an unheard dependency.
    Root root;
    auto app = makeApp(root.path);
    cmd::Registry registry;
    registerEngineCommands(registry);
    cmd::Dispatcher d(registry, *app);
    app->setupFixture(d, "song_with_item");
    auto run = [&](std::string name, std::string_view args) {
        auto r = d.execute({std::move(name), j(args), kTest});
        REQUIRE_MESSAGE(r, (r ? "" : r.error().toString()));
        return *r;
    };
    run("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.gain"})");
    const std::string fx = app->view().tracks.find(*model::Id::parse("tr_1"))->chain.back().str();
    json::Value args = j(R"({"target": {"param": "gain"}, "source": "lfo"})");
    args["target"]["fx"] = fx;
    REQUIRE(d.execute({"modulate", args, kTest}));
    run("analyze.track", R"({"track": "tr_1"})");
    run("render.stems", R"({"end_beat": 4, "tracks": ["tr_1"]})");
}

TEST_CASE(
    "modulation commands: a parameter that is not modulatable takes a route through its "
    "envelope") {
    // ADR-0096 step M4: the fixed gain's gain is automatable, continuous and
    // not modulatable; its latency is a choice, so it stays refused.
    Root root;
    auto app = makeApp(root.path);
    cmd::Registry registry;
    registerEngineCommands(registry);
    cmd::Dispatcher d(registry, *app);
    app->setupFixture(d, "song_with_mod_out");
    auto run = [&](std::string name, std::string_view args) {
        auto r = d.execute({std::move(name), j(args), kTest});
        REQUIRE_MESSAGE(r, (r ? "" : r.error().toString()));
        return *r;
    };
    run("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.fixed-gain"})");  // fx_2
    // Something in the route's input, so its target alone decides.
    const std::string lfo =
        run("module.add", R"({"rack": "rk_1", "type": "lfo"})")["module"].asString();
    json::Value cable = json::Value::object();
    cable["from"] = lfo + ".out";
    cable["to"] = "mo_2.in_1";
    REQUIRE(d.execute({"cable.add", cable, kTest}));
    const json::Value described = run("fx.describe", R"({"fx": "fx_2", "full": true})");
    const auto param = [&](double id) {
        for (const json::Value& p : described.find("params")->asArray())
            if (p.find("id")->asDouble() == id) return p;
        FAIL("no parameter " << id);
        return json::Value();
    };
    CHECK(param(0).find("modulatable_by_envelope"));
    CHECK_FALSE(param(0).find("modulatable"));
    CHECK_FALSE(param(1).find("modulatable_by_envelope"));  // a choice
    const std::string add =
        R"({"source": {"module": "mo_2", "input": "in_1"}, "target": {"fx": "fx_2", "param": "0"}, "depth": 0.1})";
    auto refused = d.execute({"modulation.add", j(add), kTest});
    REQUIRE_FALSE(refused);
    CHECK(refused.error().code == "modulation.envelope");
    CHECK(refused.error().path == "/args/target/param");
    CHECK(refused.error().hint.find("env.add") != std::string::npos);
    auto latency = d.execute(
        {"modulation.add",
         j(R"({"source": {"module": "mo_2", "input": "in_1"}, "target": {"fx": "fx_2", "param": "1"}, "depth": 0.1})"),
         kTest});
    REQUIRE_FALSE(latency);
    CHECK(latency.error().code == "modulation.target");
    // A choice is refused as such, its hint not the envelope a route through
    // it would want (review 63 F1): adding one changes nothing.
    CHECK(latency.error().message == "Latency is stepped (or a list), so a route cannot move it");
    CHECK(latency.error().hint ==
          "automate it with envelope points instead (env.add {fx, param, points}); routes take "
          "continuous parameters, which fx.describe marks modulatable or modulatable_by_envelope");
    auto choice = d.execute(
        {"modulate", j(R"({"target": {"fx": "fx_2", "param": "1"}, "source": "lfo"})"), kTest});
    REQUIRE_FALSE(choice);
    CHECK(choice.error().code == "modulation.target");
    CHECK(choice.error().message == latency.error().message);
    // A name it lacks: the hint names what an envelope reaches, as such
    // (review 64 F1), though no parameter takes a route directly.
    auto unknown = d.execute(
        {"modulation.add",
         j(R"({"source": {"module": "mo_2", "input": "in_1"}, "target": {"fx": "fx_2", "param": "nope"}, "depth": 0.1})"),
         kTest});
    REQUIRE_FALSE(unknown);
    CHECK(unknown.error().code == "modulation.target");
    CHECK(unknown.error().hint ==
          "through an active envelope (modulate adds one): 0; fx.describe marks them "
          "(modulatable_by_envelope) and lists their ranges");
    // With an envelope it is taken, and listed as playable until the
    // envelope is turned off.
    const std::string env =
        run("env.add", R"({"fx": "fx_2", "param": "0", "points": [{"bar": 1, "value": 0.5}]})")
            .find("env")
            ->asString();
    run("modulation.add", add);
    CHECK_FALSE(run("modulation.list", "{}").find("modulations")->at(0).find("inert"));
    json::Value off = json::Value::object();
    off["env"] = env;
    off["active"] = false;
    REQUIRE(d.execute({"env.set", off, kTest}));
    CHECK(run("modulation.list", "{}").find("modulations")->at(0).find("inert")->asString() ==
          "envelope");
    // modulate gives a fresh one its envelope: one point, at its value now.
    run("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.fixed-gain"})");  // fx_3
    const auto envelopes = app->view().envelopes.size();
    run("modulate", R"({"target": {"fx": "fx_3", "param": "0"}, "source": "lfo"})");
    const model::Session s = app->view();
    REQUIRE(s.envelopes.size() == envelopes + 1);
    bool found = false;
    for (const auto& e : s.envelopes)
        if (e.value->target.object == *model::Id::parse("fx_3")) {
            found = true;
            CHECK(e.value->target.param == "0");
            CHECK(e.value->active);
            CHECK(e.value->points.size() == 1);
        }
    CHECK(found);
    CHECK(model::checkInvariants(s));
}

TEST_CASE("modulation commands: removing a route's source or target removes it, with a warning") {
    Root root;
    auto app = makeApp(root.path);
    cmd::Registry registry;
    registerEngineCommands(registry);
    cmd::Dispatcher d(registry, *app);
    app->setupFixture(d, "song_with_modulation");
    // Each names its cause (round 193, the GUI): the FX is the target; the
    // rack and its Mod Out (the source) go with the module, rack or track.
    const auto removedBy = [&](std::string name, std::string_view args, const char* reason) {
        CAPTURE(name);
        auto r = d.execute({name, j(args), kTest});
        REQUIRE_MESSAGE(r, (r ? "" : r.error().toString()));
        CHECK(app->view().modulations.empty());
        const json::Value* warnings = r->find("warnings");
        REQUIRE(warnings);
        bool named = false;
        for (auto w : warnings->asArray())
            named |= w["code"].asString() == "modulation.removed" &&
                     w["message"].asString().find("mr_1") != std::string::npos &&
                     w["path"].asString() == "/modulations/mr_1" && w.find("reason") &&
                     w["reason"].asString() == reason;
        CHECK(named);
        REQUIRE(d.execute({"history.undo", j("{}"), kTest}));
        CHECK(app->view().modulations.size() == 1);  // undo brings the route back
    };
    removedBy("fx.remove", R"({"fx": "fx_1"})", "target_removed");
    removedBy("module.remove", R"({"module": "mo_2"})", "source_removed");
    removedBy("rack.remove", R"({"rack": "rk_1"})", "source_removed");
    removedBy("track.remove", R"({"track": "tr_1"})", "source_removed");
    // A source that stays but no longer fits (a module that is not a Mod
    // Out): strandedModulations says which end, which the warning words
    // source_unfit. No command makes one; the model is checked directly.
    model::EditTxn t(app->view(), 1);
    model::Modulation stray = *app->view().modulations.find(*model::Id::parse("mr_1"));
    stray.source.module = *model::Id::parse("mo_1");  // the rack's Out
    t.modify<model::Modulation>(*model::Id::parse("mr_1"),
                                [&](model::Modulation& m) { m = stray; });
    const auto stranded = model::strandedModulations(t.preview());
    REQUIRE(stranded.size() == 1);
    CHECK(stranded[0].route == *model::Id::parse("mr_1"));
    CHECK(stranded[0].atSource);
}

TEST_CASE("modulation commands: a modulated send turned MIDI loses its route, with a warning") {
    // Review round 52, F1. Commands cannot add a mixer target before step M2,
    // but a file can hold one; the route goes the way a removed target's does.
    Root root;
    auto app = makeApp(root.path);
    cmd::Registry registry;
    registerEngineCommands(registry);
    cmd::Dispatcher d(registry, *app);
    app->setupFixture(d, "song_with_mod_out");
    REQUIRE(d.execute({"track.add", j(R"({"name": "Verb", "type": "buss"})"), kTest}));
    REQUIRE(d.execute({"track.add", j(R"({"name": "Keys"})"), kTest}));
    auto send = d.execute({"route.add", j(R"({"from": "tr_3", "to": "tr_2"})"), kTest});
    REQUIRE(send);
    const std::string sendId = (*send)["id"].asString();  // the rack's output is a route too
    auto txn = app->beginTransaction(kTest, "file");
    REQUIRE(txn);
    model::Modulation m;
    m.source = {{model::Kind::Module, 2}, "in_1"};
    m.target = {*model::Id::parse(sendId), "volume"};
    m.depth = 6;
    app->txn().create(std::move(m));
    auto committed = app->commitTransaction(*txn);
    REQUIRE_MESSAGE(committed, (committed ? "" : committed.error().toString()));
    REQUIRE(app->view().modulations.size() == 1);
    REQUIRE(d.execute({"track.add", j(R"({"name": "Synth"})"), kTest}));
    json::Value args = j(R"({"to": "tr_4", "midi": {}})");  // MIDI sends go to channels
    args["route"] = sendId;
    auto r = d.execute({"route.set", std::move(args), kTest});
    REQUIRE_MESSAGE(r, (r ? "" : r.error().toString()));
    CHECK(app->view().modulations.empty());
    const json::Value* warnings = r->find("warnings");
    REQUIRE(warnings);
    REQUIRE(warnings->size() == 1);
    auto w = warnings->at(0);
    CHECK(w["code"].asString() == "modulation.removed");
    CHECK(w["path"].asString() == "/modulations/mr_1");
    CHECK(w["message"].asString().find(sendId + " volume") != std::string::npos);
    CHECK(w["reason"].asString() == "target_unfit");  // the send stays, unfit
}

TEST_CASE("modulation commands: a track's volume, pan and width, and a send's level") {
    Root root;
    auto app = makeApp(root.path);
    cmd::Registry registry;
    registerEngineCommands(registry);
    cmd::Dispatcher d(registry, *app);
    app->setupFixture(d, "song_with_mod_out");
    auto run = [&](std::string name, std::string_view args) {
        auto r = d.execute({std::move(name), j(args), kTest});
        REQUIRE_MESSAGE(r, (r ? "" : r.error().toString()));
        return *r;
    };
    run("modulation.add", R"({"source": {"module": "mo_2", "input": "in_1"},
        "target": {"track": "tr_1", "param": "volume"}, "depth": -6})");
    run("modulation.add", R"({"source": {"module": "mo_2", "input": "in_1"},
        "target": {"track": "tr_1", "param": "pan"}, "depth": 150})");
    run("modulation.add", R"({"source": {"module": "mo_2", "input": "in_2"},
        "target": {"track": "tr_1", "param": "width"}, "depth": -40})");
    run("track.add", R"({"name": "Verb", "type": "buss"})");
    run("track.add", R"({"name": "Keys"})");
    const auto send = run("route.add", R"({"from": "tr_3", "to": "tr_2"})")["id"].asString();
    json::Value args = j(R"({"source": {"module": "mo_2", "input": "in_3"}, "depth": 3})");
    args["target"] = json::Value::object();
    args["target"]["route"] = send;
    args["target"]["param"] = "volume";
    auto added = d.execute({"modulation.add", std::move(args), kTest});
    REQUIRE_MESSAGE(added, (added ? "" : added.error().toString()));
    CHECK(app->view().modulations.size() == 4);
    // Something in each input, so each route's own target decides.
    const std::string lfo =
        run("module.add", R"({"rack": "rk_1", "type": "lfo"})")["module"].asString();
    for (const char* input : {"mo_2.in_1", "mo_2.in_2", "mo_2.in_3"}) {
        json::Value cable = json::Value::object();
        cable["from"] = lfo + ".out";
        cable["to"] = input;
        REQUIRE(d.execute({"cable.add", cable, kTest}));
    }
    auto listed = run("modulation.list", "{}");
    REQUIRE(listed["modulations"].size() == 4);
    for (std::size_t i = 0; i < 4; ++i) CHECK_FALSE(listed["modulations"].at(i).find("inert"));
    auto last = listed["modulations"].at(3);
    CHECK(last["target"]["route"].asString() == send);
    CHECK(run("modulation.list", R"({"track": "tr_3"})")["modulations"].size() == 1);
    // A send turned MIDI cannot take it.
    json::Value midi = j(R"({"source": {"module": "mo_2", "input": "in_4"}, "depth": 3})");
    run("track.add", R"({"name": "Synth"})");
    const auto notes = run("route.add", R"({"from": "tr_3", "to": "tr_4", "midi": {}})")["id"];
    midi["target"] = json::Value::object();
    midi["target"]["route"] = notes;
    midi["target"]["param"] = "volume";
    auto refused = d.execute({"modulation.add", std::move(midi), kTest});
    REQUIRE_FALSE(refused);
    CHECK(refused.error().code == "modulation.target");
    CHECK(refused.error().path == "/args/target/route");
}

TEST_CASE("modulate: the whole gesture in one undo step, reusing the rack it made") {
    Root root;
    auto app = makeApp(root.path);
    cmd::Registry registry;
    registerEngineCommands(registry);
    cmd::Dispatcher d(registry, *app);
    app->setupFixture(d, "song");
    auto run = [&](std::string name, std::string_view args) {
        auto r = d.execute({std::move(name), j(args), kTest});
        REQUIRE_MESSAGE(r, (r ? "" : r.error().toString()));
        return *r;
    };
    run("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.gain"})");
    // No rack with a Mod Out: a Modulators channel and rack, a Mod Out, an LFO.
    auto first = run("modulate", R"({"target": {"fx": "fx_1", "param": "gain"},
        "source": "lfo"})");
    const model::Session s = app->view();
    const model::Id rack = *model::Id::parse(first["rack"].asString());
    const model::Id channel = *model::Id::parse(first["channel"].asString());
    CHECK(s.racks.find(rack)->name == "Modulators");
    CHECK(s.racks.find(rack)->track == channel);
    CHECK(s.tracks.find(channel)->name == "Modulators");
    CHECK(s.tracks.find(*model::Id::parse("tr_1"))->record.input ==
          std::nullopt);  // Bass untouched
    CHECK(first["input"].asString() == "in_1");
    const model::Modulation& m =
        *s.modulations.find(*model::Id::parse(first["modulation"].asString()));
    CHECK(m.depth == 0.25);
    CHECK(m.source.module.str() == first["mod_out"].asString());
    CHECK(s.modules.find(*model::Id::parse(first["module"].asString()))->type ==
          "com.suppleaudio.rack.lfo");
    bool cabled = false;
    for (const auto& c : s.cables)
        cabled |= c.value->from.object.str() == first["module"].asString() &&
                  c.value->from.key == "out" && c.value->to.object == m.source.module &&
                  c.value->to.key == "in_1";
    CHECK(cabled);
    // The next one finds the Modulators rack and the next free input.
    const auto modules = s.modules.size();
    auto second = run("modulate", R"({"target": {"track": "tr_1", "param": "volume"},
        "source": "random"})");
    CHECK(second["rack"] == first["rack"]);
    CHECK(second["mod_out"] == first["mod_out"]);
    CHECK(second["input"].asString() == "in_2");
    CHECK_FALSE(second.find("channel"));
    const model::Session t = app->view();
    CHECK(t.modulations.find(*model::Id::parse(second["modulation"].asString()))->depth == 6.0);
    CHECK(t.modules.find(*model::Id::parse(second["module"].asString()))
              ->params.find("shape")
              ->asString() == "stepped_random");
    CHECK(t.modules.size() == modules + 1);
    CHECK_FALSE(second.find("knob"));  // only a macro has a knob to move
    // A macro says which knob moves the target.
    auto macro = run("modulate", R"({"target": {"track": "tr_1", "param": "pan"},
        "source": "macro"})");
    REQUIRE(macro.find("knob"));
    const model::RackModule& made =
        *app->view().modules.find(*model::Id::parse(macro["module"].asString()));
    CHECK(made.type == "com.suppleaudio.rack.macro");
    CHECK(macro["knob"].asString().find("macro") != std::string::npos);
    run("history.undo", "{}");
    // One undo step takes all of it back.
    run("history.undo", "{}");
    CHECK(app->view().modulations.size() == 1);
    CHECK(app->view().modules.size() == modules);
}

TEST_CASE("modulate: a second route of the same kind onto one target is allowed and warns") {
    Root root;
    auto app = makeApp(root.path);
    cmd::Registry registry;
    registerEngineCommands(registry);
    cmd::Dispatcher d(registry, *app);
    app->setupFixture(d, "song");
    auto run = [&](std::string name, std::string_view args) {
        auto r = d.execute({std::move(name), j(args), kTest});
        REQUIRE_MESSAGE(r, (r ? "" : r.error().toString()));
        return *r;
    };
    const auto stacked = [](const json::Value& result) {
        std::string out;
        if (const json::Value* w = result.find("warnings"))
            for (const auto& e : w->asArray())
                if (e.find("code")->asString() == "modulation.stacked")
                    out += e.find("message")->asString();
        return out;
    };
    run("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.gain"})");
    const std::string target = R"("target": {"fx": "fx_1", "param": "gain"})";
    // The first route, and one of another kind (a macro), are fine.
    CHECK(stacked(run("modulate", "{" + target + R"(, "source": "lfo"})")).empty());
    CHECK(stacked(run("modulate", "{" + target + R"(, "source": "macro"})")).empty());
    // A second LFO onto the same parameter, spelled another way, is allowed and names mr_1.
    const auto second =
        run("modulate", R"({"target": {"fx": "fx_1", "param": "Gain"}, "source": "random"})");
    const std::string message = stacked(second);
    CHECK(message.find("mr_3") != std::string::npos);  // the new route
    CHECK(message.find("mr_1") != std::string::npos);  // the existing lfo route
    CHECK(message.find("mr_2") == std::string::npos);  // the macro is another kind
    CHECK(message.find("offsets add") != std::string::npos);
    CHECK(app->view().modulations.size() == 3);
    // modulation.add says the same, for a Mod Out input fed by an LFO of its own.
    const auto lfo = run("module.add", R"({"rack": "rk_1", "type": "lfo"})");
    const std::string out = lfo.find("module")->asString();
    run("cable.add", R"({"from": ")" + out + R"(.out", "to": "mo_2.in_9"})");
    const auto added = run("modulation.add", R"({"source": {"module": "mo_2", "input": "in_9"},
        "target": {"fx": "fx_1", "param": "gain"}, "depth": 0.1})");
    CHECK(stacked(added).find("mr_1, mr_3") != std::string::npos);
    // A disabled route adds nothing, so it is not named, and a disabled new one warns of nothing.
    for (const char* id : {"mr_1", "mr_3", "mr_4"})
        run("modulation.set", std::string(R"({"modulation": ")") + id + R"(", "enabled": false})");
    CHECK(stacked(run("modulate", "{" + target + R"(, "source": "lfo"})")).empty());
    // Other targets are not stacked onto.
    CHECK(stacked(run("modulate", R"({"target": {"track": "tr_1", "param": "volume"},
        "source": "lfo"})"))
              .empty());
}

TEST_CASE("modulate: a shared rack that would close a loop is passed over for another") {
    // ADR-0096 (2026-11-20): modulate refuses only a real cycle. The
    // Modulators rack drives Drums, so a follower on Drums cannot live in
    // it; nor can an LFO on Keys once that rack hears Keys. Each takes
    // another rack, and the session stays acyclic.
    Root root;
    auto app = makeApp(root.path);
    cmd::Registry registry;
    registerEngineCommands(registry);
    cmd::Dispatcher d(registry, *app);
    app->setupFixture(d, "song");
    auto run = [&](std::string name, std::string_view args) {
        auto r = d.execute({std::move(name), j(args), kTest});
        REQUIRE_MESSAGE(r, (r ? "" : r.error().toString()));
        return *r;
    };
    run("track.add", R"({"name": "Drums"})");  // tr_2
    run("track.add", R"({"name": "Keys"})");   // tr_3
    auto shared = run("modulate", R"({"target": {"track": "tr_2", "param": "volume"},
        "source": "lfo"})");
    const std::string modulators = shared["rack"].asString();
    // Following Drums from the rack that drives Drums would be a loop.
    auto f = run("modulate", R"({"target": {"track": "tr_3", "param": "pan"},
        "source": "follower", "from": "tr_2"})");
    CHECK(f["rack"].asString() != modulators);
    CHECK(f.find("channel"));
    const model::Session s = app->view();
    CHECK(s.racks.find(*model::Id::parse(f["rack"].asString()))->name == "Modulators");
    CHECK(model::checkInvariants(s));
    // That second rack now hears Drums; an LFO on Drums' volume goes back to
    // the first, which hears nothing.
    auto back = run("modulate", R"({"target": {"track": "tr_2", "param": "pan"},
        "source": "lfo"})");
    CHECK(back["rack"].asString() == modulators);
    CHECK_FALSE(back.find("channel"));
    // A follower on Keys: the first rack reaches Keys (through Drums and
    // the second rack), and the second drives Keys, so a third is made.
    auto keys = run("modulate", R"({"target": {"track": "tr_1", "param": "volume"},
        "source": "follower", "from": "tr_3"})");
    CHECK(keys["rack"].asString() != modulators);
    CHECK(keys["rack"].asString() != f["rack"].asString());
    // An LFO on Keys: Keys feeds only the third rack, so the first fits.
    auto lfo = run("modulate", R"({"target": {"track": "tr_3", "param": "volume"},
        "source": "lfo"})");
    CHECK(lfo["rack"].asString() == modulators);
    CHECK(model::checkInvariants(app->view()));
}

TEST_CASE("modulate: a follower listens through a send, and not to the track it modulates") {
    Root root;
    auto app = makeApp(root.path);
    cmd::Registry registry;
    registerEngineCommands(registry);
    cmd::Dispatcher d(registry, *app);
    app->setupFixture(d, "song_with_mod_out");
    auto run = [&](std::string name, std::string_view args) {
        auto r = d.execute({std::move(name), j(args), kTest});
        REQUIRE_MESSAGE(r, (r ? "" : r.error().toString()));
        return *r;
    };
    auto refuse = [&](std::string_view args) {
        auto r = d.execute({"modulate", j(args), kTest});
        REQUIRE_FALSE(r);
        return r.error();
    };
    run("track.add", R"({"name": "Drums"})");  // tr_2
    // On Bass's own rack (rk_1, homed on the target's track), from Drums.
    auto f = run("modulate", R"({"target": {"fx": "fx_1", "param": "gain"},
        "source": "follower", "from": "tr_2", "depth": -0.5})");
    CHECK(f["rack"].asString() == "rk_1");
    CHECK(f["mod_out"].asString() == "mo_2");
    const model::Session s = app->view();
    const model::Route& send = *s.routes.find(*model::Id::parse(f["send"].asString()));
    CHECK(send.from.track == model::Id::parse("tr_2"));
    REQUIRE(send.to.module);
    CHECK(s.modules.find(*send.to.module)->type == model::kInModule);
    CHECK(s.modules.find(*model::Id::parse(f["module"].asString()))->type ==
          "com.suppleaudio.rack.follower");
    // Following the track it modulates is a cycle, said at from.
    auto e = refuse(R"({"target": {"track": "tr_1", "param": "volume"}, "source": "follower",
        "from": "tr_1"})");
    CHECK(e.code == "modulation.cycle");
    CHECK(e.path == "/args/from");
    CHECK_FALSE(e.hint.empty());
    // Following a buss that Bass sends to: the send closes the loop.
    run("track.add", R"({"name": "Verb", "type": "buss"})");  // tr_3
    run("route.add", R"({"from": "tr_1", "to": "tr_3"})");
    e = refuse(R"({"target": {"track": "tr_1", "param": "volume"}, "source": "follower",
        "from": "tr_3"})");
    CHECK(e.code == "modulation.cycle");
    CHECK(e.path == "/args/from");
    e = refuse(R"({"target": {"fx": "fx_1", "param": "gain"}, "source": "follower"})");
    CHECK(e.code == "command.invalid_args");
    e = refuse(R"({"target": {"fx": "fx_1", "param": "gain"}, "source": "lfo", "from": "tr_2"})");
    CHECK(e.code == "command.invalid_args");
    e = refuse(R"({"target": {"fx": "fx_1", "param": "gain"}, "source": "sine"})");
    CHECK(e.code == "command.invalid_args");
    // A Mod Out input already patched is routed as it is.
    auto direct = run("modulate", R"({"target": {"track": "tr_1", "param": "pan"},
        "source": {"module": "mo_2", "input": "in_5"}})");
    CHECK(direct["input"].asString() == "in_5");
    CHECK_FALSE(direct.find("module"));
    CHECK(app->view().modulations.find(*model::Id::parse(direct["modulation"].asString()))->depth ==
          50.0);
}

TEST_CASE("modulation commands: a route into a take that does not play is inert: take (M5)") {
    Root root;
    auto app = makeApp(root.path);
    cmd::Registry registry;
    registerEngineCommands(registry);
    cmd::Dispatcher d(registry, *app);
    app->setupFixture(d, "song_with_mod_out");
    auto run = [&](std::string name, const json::Value& args) {
        auto r = d.execute({std::move(name), args, kTest});
        REQUIRE_MESSAGE(r, (r ? "" : r.error().toString()));
        return *r;
    };
    // Transport's `playing` into mo_2.in_1, so a route is fed (no `source`).
    run("module.add", j(R"({"rack": "rk_1", "type": "transport"})"));  // mo_3
    run("cable.add", j(R"({"from": "mo_3.playing", "to": "mo_2.in_1"})"));
    const auto added =
        run("item.add", j(R"({"track": "tr_1", "bar": 1, "notation": "voice v; 1: C4:w"})"));
    const std::string item = added.find("item")->asString(), take = added.find("take")->asString();
    json::Value fxArgs = json::Value::object();
    fxArgs["take"] = take;
    fxArgs["plugin"] = "com.suppleaudio.test.gain";
    const std::string fx = run("fx.add", fxArgs).find("fx")->asString();
    json::Value add = j(R"({"source": {"module": "mo_2", "input": "in_1"}, "depth": 0.25})");
    add["target"] = json::Value::object();
    add["target"]["fx"] = fx;
    add["target"]["param"] = "gain";
    run("modulation.add", add);
    // Each route on tr_1: its owner's item, and its inert reason or "".
    const auto rows = [&] {
        std::vector<std::pair<std::string, std::string>> out;
        const json::Value listed = run("modulation.list", j(R"({"track": "tr_1"})"));
        for (const auto& row : listed.find("modulations")->asArray()) {
            const json::Value* owner = row.find("owner");
            REQUIRE(owner);
            const json::Value* inert = row.find("inert");
            out.emplace_back(owner->find("item")->asString(), inert ? inert->asString() : "");
        }
        return out;
    };
    const auto inertOf = [&] {
        const auto all = rows();
        REQUIRE(all.size() == 1);
        return all[0].second;
    };
    json::Value which = json::Value::object();
    which["item"] = item;
    // The active take: live.
    CHECK(inertOf().empty());
    // Another take active (a new, empty one): this one does not play.
    const std::string second = run("take.add", which).find("id")->asString();
    which["take"] = second;
    run("take.activate", which);
    CHECK(inertOf() == "take");
    // Active again, live again; its item muted, it does not play.
    which["take"] = take;
    run("take.activate", which);
    CHECK(inertOf().empty());
    json::Value mute = json::Value::object();
    mute["item"] = item;
    mute["mute"] = true;
    run("item.set", mute);
    CHECK(inertOf() == "take");
    mute["mute"] = false;
    run("item.set", mute);
    CHECK(inertOf().empty());
    // A comp: the second half plays the second take. Each piece holds a
    // copy of the first take with its route: live in the first piece, which
    // plays it, and `take` in the second, which does not.
    json::Value comp = j(R"({"spans": [{"from": 2, "to": 4, "index": 1}]})");
    comp["item"] = item;
    run("take.comp", comp);
    const auto pieces = rows();
    REQUIRE(pieces.size() == 2);
    const model::Session s = app->view();
    const auto at = [&](const std::string& piece) {
        const model::Item* it = s.items.find(*model::Id::parse(piece));
        REQUIRE(it);
        return it->position;
    };
    const bool firstFirst = at(pieces[0].first) < at(pieces[1].first);
    CHECK(pieces[firstFirst ? 0 : 1].second.empty());
    CHECK(pieces[firstFirst ? 1 : 0].second == "take");
}

TEST_CASE("modulation commands: take.add {from} copies the routes into the FX it copies (M5)") {
    Root root;
    auto app = makeApp(root.path);
    cmd::Registry registry;
    registerEngineCommands(registry);
    cmd::Dispatcher d(registry, *app);
    app->setupFixture(d, "song_with_mod_out");
    auto run = [&](std::string name, const json::Value& args) {
        auto r = d.execute({std::move(name), args, kTest});
        REQUIRE_MESSAGE(r, (r ? "" : r.error().toString()));
        return *r;
    };
    const auto added =
        run("item.add", j(R"({"track": "tr_1", "bar": 1, "notation": "voice v; 1: C4:w"})"));
    const std::string item = added.find("item")->asString(), take = added.find("take")->asString();
    json::Value fxArgs = json::Value::object();
    fxArgs["take"] = take;
    fxArgs["plugin"] = "com.suppleaudio.test.gain";
    const std::string fx = run("fx.add", fxArgs).find("fx")->asString();
    json::Value add = j(R"({"source": {"module": "mo_2", "input": "in_1"}, "depth": 0.25})");
    add["target"] = json::Value::object();
    add["target"]["fx"] = fx;
    add["target"]["param"] = "gain";
    run("modulation.add", add);
    // A copy of the take within its item: its FX's copy carries the route,
    // with the same source, parameter and depth, in the same undo step.
    json::Value copy = json::Value::object();
    copy["item"] = item;
    copy["from"] = take;
    const auto copied = run("take.add", copy);
    CHECK_FALSE(copied.find("warnings"));
    const auto second = model::Id::parse(copied.find("id")->asString());
    REQUIRE(second);
    const model::Session s = app->view();
    REQUIRE(s.modulations.size() == 2);
    const model::Take* made = s.takes.find(*second);
    REQUIRE(made);
    REQUIRE(made->chain.size() == 1);
    const auto onCopy = model::modulationsInto(s, made->chain[0]);
    REQUIRE(onCopy.size() == 1);
    const model::Modulation& route = *s.modulations.find(onCopy[0]);
    CHECK(route.source.module == model::Id::parse("mo_2"));
    CHECK(route.source.input == "in_1");
    CHECK(route.target.param == "gain");
    CHECK(route.depth == 0.25);
    CHECK(model::modulationsInto(s, *model::Id::parse(fx)).size() == 1);
    REQUIRE(app->undo());
    CHECK(app->view().modulations.size() == 1);
    CHECK_FALSE(app->view().takes.contains(*second));
}

TEST_CASE(
    "modulation commands: take.add {from} copies the take's envelopes, so a route through one "
    "stays live (M5)") {
    // The copy is a copy like any other (copyTake): its FX and take carry
    // their envelopes, so a route into a parameter reached through its
    // envelope (the fixed gain's gain, ADR-0096 M4) plays on the copy too,
    // and the whole survives a save and reopen.
    Root root;
    auto app = makeApp(root.path);
    cmd::Registry registry;
    registerEngineCommands(registry);
    cmd::Dispatcher d(registry, *app);
    app->setupFixture(d, "song_with_mod_out");
    auto run = [&](std::string name, const json::Value& args) {
        auto r = d.execute({std::move(name), args, kTest});
        REQUIRE_MESSAGE(r, (r ? "" : r.error().toString()));
        return *r;
    };
    const std::string lfo =
        run("module.add", j(R"({"rack": "rk_1", "type": "lfo"})")).find("module")->asString();
    json::Value cable = json::Value::object();
    cable["from"] = lfo + ".out";
    cable["to"] = "mo_2.in_1";
    run("cable.add", cable);
    const auto added =
        run("item.add", j(R"({"track": "tr_1", "bar": 1, "notation": "voice v; 1: C4:w"})"));
    const std::string item = added.find("item")->asString(), take = added.find("take")->asString();
    const auto takeFx = [&](const char* plugin) {
        json::Value args = json::Value::object();
        args["take"] = take;
        args["plugin"] = plugin;
        return run("fx.add", args).find("fx")->asString();
    };
    takeFx("com.suppleaudio.test.sine");  // an instrument, for the take envelope
    const std::string gain = takeFx("com.suppleaudio.test.fixed-gain");
    json::Value fxEnv = j(R"({"param": "0", "points": [{"bar": 1, "value": 0.5}]})");
    fxEnv["fx"] = gain;
    run("env.add", fxEnv);
    json::Value takeEnv = j(R"({"param": "volume", "points": [{"beat": 0, "value": -6}]})");
    takeEnv["take"] = take;
    run("env.add", takeEnv);
    json::Value add = j(R"({"source": {"module": "mo_2", "input": "in_1"}, "depth": 0.1})");
    add["target"] = json::Value::object();
    add["target"]["fx"] = gain;
    add["target"]["param"] = "0";
    run("modulation.add", add);
    const std::size_t envelopes = app->view().envelopes.size();

    json::Value copy = json::Value::object();
    copy["item"] = item;
    copy["from"] = take;
    const auto second = model::Id::parse(run("take.add", copy).find("id")->asString());
    REQUIRE(second);
    {
        const model::Session s = app->view();
        CHECK(s.envelopes.size() == envelopes + 2);
        const model::Take* made = s.takes.find(*second);
        REQUIRE(made);
        REQUIRE(made->chain.size() == 2);
        std::size_t onTake = 0, onGain = 0;
        for (const auto& e : s.envelopes) {
            if (e.value->target.object == *second) ++onTake;
            if (e.value->target.object == made->chain[1]) ++onGain;
        }
        CHECK(onTake == 1);
        CHECK(onGain == 1);
        CHECK(model::modulationsInto(s, made->chain[1]).size() == 1);
    }
    // The copy made active, its route plays through the copied envelope (not
    // inert: envelope), and the original's waits for its take: here and
    // after a save and reopen.
    json::Value activate = json::Value::object();
    activate["item"] = item;
    activate["take"] = second->str();
    run("take.activate", activate);
    const auto inert = [](cmd::Dispatcher& on) {
        auto r = on.execute({"modulation.list", j("{}"), kTest});
        REQUIRE(r);
        std::vector<std::string> out;
        for (const auto& row : r->find("modulations")->asArray()) {
            const json::Value* why = row.find("inert");
            out.push_back(why ? why->asString() : "");
        }
        return out;
    };
    CHECK(inert(d) == std::vector<std::string>{"take", ""});
    run("project.save", j(R"({"path": "copied.json"})"));
    auto reopened = makeApp(root.path);
    cmd::Dispatcher d2(registry, *reopened);
    REQUIRE(d2.execute({"project.open", j(R"({"path": "copied.json"})"), kTest}));
    CHECK(model::serializeProject(reopened->head()) == model::serializeProject(app->head()));
    CHECK(inert(d2) == std::vector<std::string>{"take", ""});
}

TEST_CASE("each command declares the modulation codes it answers (ADR-0096 M5)") {
    // A client words a refusal from the registry entry of the command it ran:
    // the route commands, the copies and moves and other edges addChecked
    // refuses for (by its own lists, detail::copiedPath and closesCycle),
    // item.heal and the stale bakes. In every *_commands.cpp each modulation
    // code raised is checked against the command that raises it, and each
    // modulation code a route command declares against what it can raise
    // (review round 193 R2, round 195 F2). Warnings are not in the registry
    // (session-model.md lists them; their reasons, model::kRouteWarningReasons).
    //
    // What it covers, exactly: a modulation code written as refused("…"),
    // Error("…") or code = "…" in a command file, charged to the section
    // from one command's name to the next; the wrapper's codes, against its
    // lists. What it cannot see: a code a command reaches through the model
    // (checkInvariants' modulation.cycle), which the cycle rows
    // (detail::kCycleRows) list by the kind of edge the model's cycle check
    // walks, held to the walker and the spec by "the cycle rows cover every
    // edge…"; a helper's callers (checkRoute and checkCycle:
    // modulation.add and modulation.set, and modulate through
    // modulation.add), listed by hand; a code built another way (a
    // variable, Error{…}), of which there is none.
    cmd::Registry registry;
    registerEngineCommands(registry);
    const auto declared = [&](const char* name) {
        const cmd::CommandInfo* info = registry.find(name);
        REQUIRE_MESSAGE(info, name);
        std::set<std::string> out;
        for (const cmd::ErrorSpec& e : info->errors) out.insert(e.code);
        return out;
    };
    std::vector<std::string> undeclared;
    const auto need = [&](const char* name, const std::string& code) {
        if (!declared(name).count(code)) undeclared.push_back(std::string(name) + ": " + code);
    };
    for (const char* name :
         {"item.paste", "item.consolidate", "item.consolidate.commit", "item.add", "clip.duplicate",
          "scene.capture", "scene.insert", "arrangement.build", "track.duplicate", "launch.commit",
          "item.duplicate", "item.split", "clip.add", "take.add"}) {
        CHECK_MESSAGE(!detail::copiedPath(name).empty(), name);
        need(name, "modulation.limit");
    }
    // Every command in a cycle row declares modulation.cycle (the edit
    // wrapper's rows; the own rows by the command's checks, below).
    for (const detail::CycleRow& row : detail::kCycleRows) {
        need(std::string(row.command).c_str(), "modulation.cycle");
        if (row.by != detail::CycleBy::Own)
            CHECK_MESSAGE(detail::closesCycle(row.command), row.command);
    }
    need("item.heal", "item.heal_fx");
    need("item.consolidate", "item.consolidate_stale");
    need("item.consolidate.commit", "item.consolidate_stale");
    need("item.mix-to-track", "item.mix_stale");
    need("item.mix-to-track.commit", "item.mix_stale");
    // Every command file by command: a code raised there (refused, Error, or
    // a code assigned) belongs to the command whose section (from its
    // `c.name = "..."` to the next) holds it; one before the file's first
    // command is a helper's. Only modulation_commands.cpp has helpers that
    // raise one (checkRoute, checkCycle; checkCycle passes on the model's
    // cycle); another file's would need its callers tied here.
    const fs::path src = fs::path(__FILE__).parent_path().parent_path() / "src";
    const std::set<std::string> notErrors = {"modulation.add",       "modulation.set",
                                             "modulation.remove",    "modulation.list",
                                             "modulation.telemetry", "modulation.stacked",
                                             "modulation.removed",   "modulation.not_copied"};
    std::map<std::string, std::set<std::string>> raisedBy;  // "": the helpers
    // A command's name: `c.name = "…"` (or another builder's `x.name`), or
    // rack_commands.cpp's `common(c, "…"`.
    static const std::regex name(R"re((?:\b[a-z]+\.name = |common\(c, )"([a-z.\-]+)")re");
    static const std::regex code(R"re((refused\(|Error\(|code = )"(modulation\.[a-z_]+)")re");
    std::size_t files = 0;
    std::vector<std::string> strayHelpers;
    for (const auto& entry : fs::directory_iterator(src)) {
        const std::string file = entry.path().filename().string();
        if (!file.ends_with("_commands.cpp")) continue;
        ++files;
        std::ifstream in(entry.path());
        REQUIRE(in);
        const bool helpersHere = file == "modulation_commands.cpp";
        std::string section, line;
        while (std::getline(in, line)) {
            std::smatch m;
            if (std::regex_search(line, m, name)) section = m[1];
            for (std::sregex_iterator i(line.begin(), line.end(), code), e; i != e; ++i) {
                if (notErrors.count((*i)[2])) continue;
                if (section.empty() && !helpersHere)
                    strayHelpers.push_back(file + ": " + std::string((*i)[2]));
                else
                    raisedBy[section].insert((*i)[2]);
            }
        }
    }
    CHECK(files > 20);  // the directory was read
    std::string stray;
    for (const std::string& h : strayHelpers) stray += h + "\n";
    INFO("a helper's modulation code outside modulation_commands.cpp:\n" << stray);
    CHECK(strayHelpers.empty());
    // The wrapper (command_validation.h) raises only what it declares: its
    // own lists, checked above.
    {
        std::ifstream in(src / "command_validation.h");
        REQUIRE(in);
        std::set<std::string> raised;
        std::string line;
        while (std::getline(in, line))
            for (std::sregex_iterator i(line.begin(), line.end(), code), e; i != e; ++i)
                raised.insert((*i)[2]);
        for (const std::string& c : raised)
            CHECK_MESSAGE((c == "modulation.limit" || c == "modulation.cycle"), c);
    }
    REQUIRE(raisedBy.count(""));
    raisedBy[""].insert("modulation.cycle");  // checkCycle: the model's (checkInvariants)
    REQUIRE(raisedBy.count("modulation.add"));
    // What each route command can raise: its own codes, its helpers' (all
    // of them for add and set), and for modulate modulation.add's but the
    // envelope, which it adds before it calls it.
    std::map<std::string, std::set<std::string>> raisable;
    for (const auto& [command, codes] : raisedBy)
        if (!command.empty()) raisable[command] = codes;
    for (const char* command : {"modulation.add", "modulation.set"})
        raisable[command].insert(raisedBy[""].begin(), raisedBy[""].end());
    for (const std::string& c : raisable["modulation.add"])
        if (c != "modulation.envelope") raisable["modulate"].insert(c);
    for (const auto& [command, codes] : raisable)
        for (const std::string& c : codes) need(command.c_str(), c);
    // And no route command declares a modulation code it cannot raise (N1).
    std::vector<std::string> unraisable;
    for (const auto& [command, codes] : raisable)
        for (const std::string& c : declared(command.c_str()))
            if (c.rfind("modulation.", 0) == 0 && !codes.count(c))
                unraisable.push_back(command + ": " + c);
    std::string list;
    for (const std::string& u : undeclared) list += u + "\n";
    INFO("undeclared:\n" << list);
    CHECK(undeclared.empty());
    std::string extra;
    for (const std::string& u : unraisable) extra += u + "\n";
    INFO("declared, not raisable:\n" << extra);
    CHECK(unraisable.empty());
}

TEST_CASE(
    "modulation commands: track.duplicate copies every route into the track (round 192 F1 f)") {
    // Its fader, pan and width, its send's level, its chain FX and its take
    // FX: each route onto the copy's counterpart, with the same source and
    // depth, in one undo step. A route into another track is not copied.
    Root root;
    auto app = makeApp(root.path);
    cmd::Registry registry;
    registerEngineCommands(registry);
    cmd::Dispatcher d(registry, *app);
    app->setupFixture(d, "song_with_mod_out");
    auto run = [&](std::string name, const json::Value& args) {
        auto r = d.execute({std::move(name), args, kTest});
        REQUIRE_MESSAGE(r, (r ? "" : r.error().toString()));
        return *r;
    };
    run("track.add", j(R"({"name": "Verb", "type": "buss"})"));  // tr_2
    run("track.add", j(R"({"name": "Keys"})"));                  // tr_3
    const std::string send =
        run("route.add", j(R"({"from": "tr_3", "to": "tr_2"})")).find("id")->asString();
    const std::string chainFx =
        run("fx.add", j(R"({"track": "tr_3", "plugin": "com.suppleaudio.test.gain"})"))
            .find("fx")
            ->asString();
    const auto added =
        run("item.add", j(R"({"track": "tr_3", "bar": 1, "notation": "voice v; 1: C4:w"})"));
    json::Value takeFxArgs = json::Value::object();
    takeFxArgs["take"] = added.find("take")->asString();
    takeFxArgs["plugin"] = "com.suppleaudio.test.gain";
    const std::string takeFx = run("fx.add", takeFxArgs).find("fx")->asString();
    const auto route = [&](const char* input, json::Value target, double depth) {
        json::Value args = json::Value::object();
        args["source"] = json::Value::object();
        args["source"]["module"] = "mo_2";
        args["source"]["input"] = input;
        args["target"] = std::move(target);
        args["depth"] = depth;
        run("modulation.add", args);
    };
    route("in_1", j(R"({"track": "tr_3", "param": "volume"})"), -6);
    route("in_1", j(R"({"track": "tr_3", "param": "pan"})"), 100);
    route("in_2", j(R"({"track": "tr_3", "param": "width"})"), -40);
    json::Value sendTarget = json::Value::object();
    sendTarget["route"] = send;
    sendTarget["param"] = "volume";
    route("in_3", sendTarget, 3);
    json::Value chainTarget = json::Value::object();
    chainTarget["fx"] = chainFx;
    chainTarget["param"] = "gain";
    route("in_4", chainTarget, 0.25);
    json::Value takeTarget = json::Value::object();
    takeTarget["fx"] = takeFx;
    takeTarget["param"] = "gain";
    route("in_5", takeTarget, -0.25);
    route("in_6", j(R"({"track": "tr_1", "param": "volume"})"), -3);  // another track's
    REQUIRE(app->view().modulations.size() == 7);

    const std::string copy =
        run("track.duplicate", j(R"({"tracks": ["tr_3"]})")).find("tracks")->at(0).asString();
    const model::Session s = app->view();
    CHECK(s.modulations.size() == 13);
    const model::Id copied = *model::Id::parse(copy);
    const model::Track& dup = *s.tracks.find(copied);
    REQUIRE(dup.chain.size() == 1);
    // The copy's send to tr_2, and its item's take FX.
    std::optional<model::Id> dupSend, dupTakeFx;
    for (const auto& e : s.routes)
        if (e.value->from.track == copied) dupSend = e.id;
    for (const auto& e : s.items)
        if (e.value->track == copied) dupTakeFx = s.takes.find(e.value->takes.at(0))->chain.at(0);
    REQUIRE(dupSend);
    REQUIRE(dupTakeFx);
    const auto one = [&](model::Id object, const std::string& param, const char* input,
                         double depth) {
        std::size_t n = 0;
        for (const auto& e : s.modulations) {
            const model::Modulation& m = *e.value;
            if (m.target.object != object || m.target.param != param) continue;
            ++n;
            CHECK(m.source.module == model::Id::parse("mo_2"));
            CHECK(m.source.input == input);
            CHECK(m.depth == depth);
        }
        return n;
    };
    CHECK(one(copied, "volume", "in_1", -6) == 1);
    CHECK(one(copied, "pan", "in_1", 100) == 1);
    CHECK(one(copied, "width", "in_2", -40) == 1);
    CHECK(one(*dupSend, "volume", "in_3", 3) == 1);
    CHECK(one(dup.chain[0], "gain", "in_4", 0.25) == 1);
    CHECK(one(*dupTakeFx, "gain", "in_5", -0.25) == 1);
    CHECK(one(*model::Id::parse("tr_1"), "volume", "in_6", -3) == 1);  // not copied
    REQUIRE(app->undo());
    CHECK(app->view().modulations.size() == 7);
}

TEST_CASE("modulation: a route through a take FX's envelope moves it, at any block size (M5, R3)") {
    // The fixed gain's gain is reached only through its envelope (ADR-0096
    // M4). In a take's chain the lane runs on the plan's grid as a track
    // chain's does, so the route moves the print, the same at 37, 128 and
    // 512, and a disabled route leaves the envelope's level.
    Root root;
    auto app = makeApp(root.path);
    cmd::Registry registry;
    registerEngineCommands(registry);
    cmd::Dispatcher d(registry, *app);
    app->setupFixture(d, "song_with_mod_out");
    auto run = [&](std::string name, const json::Value& args) {
        auto r = d.execute({std::move(name), args, kTest});
        REQUIRE_MESSAGE(r, (r ? "" : r.error().toString()));
        return *r;
    };
    run("module.add", j(R"({"rack": "rk_1", "type": "transport"})"));  // mo_3
    run("cable.add", j(R"({"from": "mo_3.playing", "to": "mo_2.in_1"})"));
    const auto added =
        run("item.add", j(R"({"track": "tr_1", "bar": 1, "notation": "voice v; 1: C4:w"})"));
    const auto takeFx = [&](const char* plugin) {
        json::Value args = json::Value::object();
        args["take"] = added.find("take")->asString();
        args["plugin"] = plugin;
        return run("fx.add", args).find("fx")->asString();
    };
    takeFx("com.suppleaudio.test.sine");
    const std::string gain = takeFx("com.suppleaudio.test.fixed-gain");
    json::Value env = j(R"({"param": "0", "points": [{"bar": 1, "value": 0.5}]})");
    env["fx"] = gain;
    run("env.add", env);
    json::Value add = j(R"({"source": {"module": "mo_2", "input": "in_1"}, "depth": -0.2})");
    add["target"] = json::Value::object();
    add["target"]["fx"] = gain;
    add["target"]["param"] = "0";
    const std::string route = run("modulation.add", add).find("modulation")->asString();
    const auto mix = [&](std::uint32_t block) {
        OfflineSettings settings;
        settings.endSeconds = 1.0;
        settings.blockSize = block;
        auto r = app->renderMix(settings);
        REQUIRE_MESSAGE(r, (r ? std::string() : r.error().toString()));
        return r->audio.channels[0];
    };
    const auto routed = mix(128);
    CHECK(mix(37) == routed);
    CHECK(mix(512) == routed);
    json::Value off = json::Value::object();
    off["modulation"] = route;
    off["enabled"] = false;
    run("modulation.set", off);
    const auto level = mix(128);
    CHECK(std::any_of(level.begin(), level.end(), [](float v) { return v != 0.0f; }));
    CHECK(level != routed);
}

TEST_CASE(
    "modulation commands: a take FX is a target, and copies of its take keep its routes (M5)") {
    Root root;
    auto app = makeApp(root.path);
    cmd::Registry registry;
    registerEngineCommands(registry);
    cmd::Dispatcher d(registry, *app);
    app->setupFixture(d, "song_with_mod_out");
    auto run = [&](std::string name, std::string_view args) {
        auto r = d.execute({std::move(name), j(args), kTest});
        REQUIRE_MESSAGE(r, (r ? "" : r.error().toString()));
        return *r;
    };
    const auto warned = [](const json::Value& r, std::string_view code,
                           std::string_view reason = {}) {
        const json::Value* warnings = r.find("warnings");
        if (!warnings) return false;
        for (auto w : warnings->asArray())
            if (w["code"].asString() == code &&
                (reason.empty() || (w.find("reason") && w["reason"].asString() == reason)))
                return true;
        return false;
    };
    // Bass (tr_1) holds an item whose take has a gain in its chain.
    const auto added =
        run("item.add", R"({"track": "tr_1", "bar": 1, "notation": "voice v; 1: C4:w"})");
    const std::string item = added.find("item")->asString(), take = added.find("take")->asString();
    json::Value fxArgs = json::Value::object();
    fxArgs["take"] = take;
    fxArgs["plugin"] = "com.suppleaudio.test.gain";
    auto fxAdded = d.execute({"fx.add", fxArgs, kTest});
    REQUIRE_MESSAGE(fxAdded, (fxAdded ? "" : fxAdded.error().toString()));
    const std::string takeFx = fxAdded->find("fx")->asString();

    json::Value add = j(R"({"source": {"module": "mo_2", "input": "in_1"}, "depth": 0.25})");
    add["target"] = json::Value::object();
    add["target"]["fx"] = takeFx;
    add["target"]["param"] = "gain";
    auto routed = d.execute({"modulation.add", add, kTest});
    REQUIRE_MESSAGE(routed, (routed ? "" : routed.error().toString()));
    const auto listed = run("modulation.list", R"({"track": "tr_1"})")["modulations"];
    REQUIRE(listed.size() == 1);
    auto row = listed.at(0);
    REQUIRE(row.find("owner"));
    CHECK(row["owner"]["item"].asString() == item);
    CHECK(row["owner"]["take"].asString() == take);
    CHECK_FALSE(row["owner"].find("clip"));

    // Every copy of the take carries the route onto its own FX: the same
    // source and depth.
    const auto routesOnCopies = [&] {
        const model::Session s = app->view();
        std::size_t n = 0;
        for (const auto& e : s.modulations) {
            CHECK(e.value->source.module == model::Id::parse("mo_2"));
            CHECK(e.value->depth == 0.25);
            if (model::takeFxOwner(s, e.value->target.object)) ++n;
        }
        return n;
    };
    json::Value dup = json::Value::object();
    dup["item"] = item;
    dup["to"] = 8.0;
    const auto duplicated = d.execute({"item.duplicate", dup, kTest});
    REQUIRE_MESSAGE(duplicated, (duplicated ? "" : duplicated.error().toString()));
    CHECK_FALSE(warned(*duplicated, "modulation.not_copied"));
    CHECK(routesOnCopies() == 2);
    json::Value split = json::Value::object();
    split["item"] = item;
    split["at"] = 2.0;
    REQUIRE(d.execute({"item.split", split, kTest}));
    CHECK(routesOnCopies() == 3);  // both halves keep it
    REQUIRE(d.execute({"history.undo", j("{}"), kTest}));
    REQUIRE(d.execute({"history.undo", j("{}"), kTest}));
    CHECK(routesOnCopies() == 1);

    // Drums (tr_2) is heard by Bass's rack (a follower), so the route cannot
    // follow the take there: a copy drops it and says so; a move is refused.
    run("track.add", R"({"name": "Drums"})");  // tr_2
    run("modulate", R"({"target": {"track": "tr_1", "param": "volume"}, "source": "follower",
        "from": "tr_2", "rack": "rk_1"})");
    json::Value paste = json::Value::object();
    paste["items"] = json::Value::array();
    json::Value one = json::Value::object();
    one["item"] = item;
    one["track"] = "tr_2";
    one["position"] = 16.0;
    paste["items"].push_back(one);
    const auto before = app->view().modulations.size();
    const auto pasted = d.execute({"item.paste", paste, kTest});
    REQUIRE_MESSAGE(pasted, (pasted ? "" : pasted.error().toString()));
    CHECK(warned(*pasted, "modulation.not_copied", "cycle"));
    CHECK(app->view().modulations.size() == before);
    REQUIRE(d.execute({"history.undo", j("{}"), kTest}));
    json::Value move = json::Value::object();
    move["item"] = item;
    move["track"] = "tr_2";
    const auto moved = d.execute({"item.move", move, kTest});
    REQUIRE_FALSE(moved);
    CHECK(moved.error().code == "modulation.cycle");
    CHECK(moved.error().path == "/args/track");
    CHECK(moved.error().hint.find("another track") != std::string::npos);
    CHECK(app->view().items.find(*model::Id::parse(item))->track == model::Id::parse("tr_1"));
}

TEST_CASE("modulation commands: fx.move onto a track the rack hears is refused (round 193 R2)") {
    // A gain on tr_1 modulated by a follower of Listened: moved onto
    // Listened, the rack would hear the FX it moves. The refusal is the
    // declared modulation.cycle at the moved-to track, and nothing moves.
    Root root;
    auto app = makeApp(root.path);
    cmd::Registry registry;
    registerEngineCommands(registry);
    cmd::Dispatcher d(registry, *app);
    app->setupFixture(d, "song");
    auto run = [&](std::string name, const json::Value& args) {
        auto r = d.execute({std::move(name), args, kTest});
        REQUIRE_MESSAGE(r, (r ? "" : r.error().toString()));
        return *r;
    };
    const std::string listened = run("track.add", j(R"({"name": "Listened"})"))["track"].asString();
    const std::string gain =
        run("fx.add", j(R"({"track": "tr_1", "plugin": "com.suppleaudio.test.gain"})"))["fx"]
            .asString();
    json::Value modulate = j(R"({"source": "follower", "depth": 0.2})");
    modulate["from"] = listened;
    modulate["target"] = json::Value::object();
    modulate["target"]["fx"] = gain;
    modulate["target"]["param"] = "gain";
    run("modulate", modulate);
    const cmd::CommandInfo* info = registry.find("fx.move");
    REQUIRE(info);
    CHECK(std::any_of(info->errors.begin(), info->errors.end(),
                      [](const cmd::ErrorSpec& e) { return e.code == "modulation.cycle"; }));
    json::Value move = json::Value::object();
    move["fx"] = gain;
    move["track"] = listened;
    move["index"] = 0;
    const auto moved = d.execute({"fx.move", move, kTest});
    REQUIRE_FALSE(moved);
    CHECK(moved.error().code == "modulation.cycle");
    CHECK(moved.error().path == "/args/track");
    CHECK(moved.error().hint == "remove the route, or choose another track");
    const auto& chain = app->view().tracks.find(*model::Id::parse("tr_1"))->chain;
    CHECK(std::find(chain.begin(), chain.end(), *model::Id::parse(gain)) != chain.end());
}

TEST_CASE(
    "modulation commands: a send or parent send into what the rack hears is refused "
    "(round 195 F2)") {
    // A gain on tr_1 modulated by a follower of the buss Listened. Each edit
    // that would feed Listened from tr_1 closes a cycle (tr_1 -> Listened ->
    // the rack -> tr_1): a send (route.add, route.set re-targeted), tr_1
    // moved under Listened with its parent send on, and the parent send
    // turned on under it. Each is refused with the declared
    // modulation.cycle at the argument that makes the edge, and changes
    // nothing.
    Root root;
    auto app = makeApp(root.path);
    cmd::Registry registry;
    registerEngineCommands(registry);
    cmd::Dispatcher d(registry, *app);
    app->setupFixture(d, "song");
    auto run = [&](std::string name, const json::Value& args) {
        auto r = d.execute({std::move(name), args, kTest});
        REQUIRE_MESSAGE(r, (r ? "" : r.error().toString()));
        return *r;
    };
    const std::string listened =
        run("track.add", j(R"({"name": "Listened", "type": "buss"})"))["track"].asString();
    const std::string gain =
        run("fx.add", j(R"({"track": "tr_1", "plugin": "com.suppleaudio.test.gain"})"))["fx"]
            .asString();
    json::Value modulate = j(R"({"source": "follower", "depth": 0.2})");
    modulate["from"] = listened;
    modulate["target"] = json::Value::object();
    modulate["target"]["fx"] = gain;
    modulate["target"]["param"] = "gain";
    run("modulate", modulate);
    const auto refused = [&](const char* name, const json::Value& args, const char* path,
                             const char* hintWord) {
        INFO(name << " " << json::writeCompact(args));
        const cmd::CommandInfo* info = registry.find(name);
        REQUIRE(info);
        CHECK(std::any_of(info->errors.begin(), info->errors.end(),
                          [](const cmd::ErrorSpec& e) { return e.code == "modulation.cycle"; }));
        const std::string before = model::serializeProject(app->view());
        const auto r = d.execute({name, args, kTest});
        REQUIRE_FALSE(r);
        CHECK(r.error().code == "modulation.cycle");
        CHECK(r.error().path == std::string("/args") + path);
        CHECK(r.error().hint.find(hintWord) != std::string::npos);
        CHECK(model::serializeProject(app->view()) == before);
    };
    json::Value send = j(R"({"from": "tr_1"})");
    send["to"] = listened;
    refused("route.add", send, "/to", "send to another track");
    // A send to the master, then re-targeted at Listened.
    const std::string route =
        run("route.add", j(R"({"from": "tr_1", "to": "tr_0"})"))["id"].asString();
    json::Value retarget = json::Value::object();
    retarget["route"] = route;
    retarget["to"] = listened;
    refused("route.set", retarget, "/to", "keep the route's destination");
    json::Value move = j(R"({"track": "tr_1"})");
    move["parent"] = listened;
    refused("track.move", move, "/parent", "another parent");
    // Under Listened with the parent send off: no edge, so it moves. Turned
    // on there, the parent send closes the cycle.
    run("track.set", j(R"({"track": "tr_1", "parent_send": false})"));
    run("track.move", move);
    refused("track.set", j(R"({"track": "tr_1", "parent_send": true})"), "/parent_send",
            "parent send off");
}

TEST_CASE(
    "modulation commands: a Notes module or a rack input closing a cycle is refused "
    "(rounds 198 F1, 199, 200)") {
    // As round 195 F2's: a gain on tr_1 modulated by a follower of the buss
    // Listened (rk_1), plus a channel Other. Variants 0-3: a Notes module in
    // rk_1 that follows Other while tr_1 sends MIDI to Other hears tr_1:
    // tr_1 -> rk_1 -> tr_1 (made following Other, its source set to Other,
    // its sends turned on, or its rack moved onto Other). Variant 4: Synth's
    // rack has a sourceless Notes module that tr_1's MIDI send to Synth
    // reaches; Other sends into Listened; Synth's Out picked as Other's
    // input closes rk_2 -> Other -> Listened -> rk_1 -> tr_1 -> rk_2.
    // Round 200: variant 5 pastes a Notes module that follows Other into
    // rk_1; variants 6 and 7 move rk_1 onto Other, tr_1 sending MIDI to
    // Other, then load a preset with a sourceless Notes module or patch one
    // in (refused by the nested module.add at the module's entry); variants
    // 8 and 9 are variant 4 with the parent send turned off, or turned on
    // when it already was: the record rack closed the cycle (F3). Round 202
    // F1: variant 10 is variant 4 with Other under Listened, its parent send
    // off, turned on with the record rack: Other's send to Listened makes
    // the parent send redundant, so the answer is the record rack's, and
    // following its hint (the parent send alone) is accepted. Round 204 F1:
    // an argument that leaves the stored value as it is picks no row, so
    // variant 11 (route.set of Other's send to Listened {from: tr_1, to:
    // Listened, unchanged}) answers /from, and variant 12 (module.set {source:
    // Other, unchanged, source_sends: true}) answers /source_sends; following
    // either hint is accepted. Each is refused with the declared
    // modulation.cycle at its argument, with its row's hint, and changes
    // nothing.
    for (int variant = 0; variant < 13; ++variant) {
        INFO("variant " << variant);
        Root root;
        auto app = makeApp(root.path);
        cmd::Registry registry;
        registerEngineCommands(registry);
        cmd::Dispatcher d(registry, *app);
        app->setupFixture(d, "song");
        auto run = [&](std::string name, const json::Value& args) {
            auto r = d.execute({std::move(name), args, kTest});
            REQUIRE_MESSAGE(r, (r ? "" : r.error().toString()));
            return *r;
        };
        const std::string listened =
            run("track.add", j(R"({"name": "Listened", "type": "buss"})"))["track"].asString();
        const std::string gain =
            run("fx.add", j(R"({"track": "tr_1", "plugin": "com.suppleaudio.test.gain"})"))["fx"]
                .asString();
        json::Value modulate = j(R"({"source": "follower", "depth": 0.2})");
        modulate["from"] = listened;
        modulate["target"] = json::Value::object();
        modulate["target"]["fx"] = gain;
        modulate["target"]["param"] = "gain";
        const std::string rack = run("modulate", modulate)["rack"].asString();
        const std::string other = run("track.add", j(R"({"name": "Other"})"))["track"].asString();
        const auto midiSend = [&](const std::string& to) {
            json::Value send = j(R"({"from": "tr_1", "midi": {}})");
            send["to"] = to;
            run("route.add", send);
        };
        const auto notesIn = [&](const std::string& in, const std::string& source) {
            json::Value notes = j(R"({"type": "notes"})");
            notes["rack"] = in;
            if (!source.empty()) notes["source"] = source;
            return run("module.add", notes)["module"].asString();
        };
        const char* name = "";
        std::string path;
        const char* rowCommand = nullptr;  // the row whose hint it answers, when not name's
        std::string rowPath;
        json::Value args = json::Value::object();
        const auto onOther = [&] {
            json::Value move = json::Value::object();
            move["rack"] = rack;
            move["track"] = other;
            run("rack.set", move);
            midiSend(other);
        };
        if (variant == 0) {  // made following Other
            midiSend(other);
            name = "module.add";
            path = "/source";
            args = j(R"({"type": "notes"})");
            args["rack"] = rack;
            args["source"] = other;
        } else if (variant == 1) {  // following Fourth, then Other
            midiSend(other);
            const std::string fourth =
                run("track.add", j(R"({"name": "Fourth"})"))["track"].asString();
            name = "module.set";
            path = "/source";
            args["module"] = notesIn(rack, fourth);
            args["source"] = other;
        } else if (variant == 2) {  // following Other, its sends off, then on
            const std::string module = notesIn(rack, other);
            json::Value offSends = j(R"({"source_sends": false})");
            offSends["module"] = module;
            run("module.set", offSends);
            midiSend(other);
            name = "module.set";
            path = "/source_sends";
            args["module"] = module;
            args["source_sends"] = true;
        } else if (variant == 3) {  // a sourceless Notes module follows its rack's channel
            midiSend(other);
            notesIn(rack, "");
            name = "rack.set";
            path = "/track";
            args["rack"] = rack;
            args["track"] = other;
        } else if (variant == 5) {  // a pasted Notes module that follows Other
            midiSend(other);
            const std::string fourth =
                run("track.add", j(R"({"name": "Fourth"})"))["track"].asString();
            json::Value addRack = json::Value::object();
            addRack["track"] = fourth;
            json::Value copy = json::Value::object();
            copy["modules"] = json::Value::array();
            copy["modules"].push_back(notesIn(run("rack.add", addRack)["rack"].asString(), other));
            run("module.copy", copy);
            name = "rack.paste";
            path = "/rack";
            args["rack"] = rack;
        } else if (variant == 6) {  // a preset's sourceless Notes module
            const std::string fourth =
                run("track.add", j(R"({"name": "Fourth"})"))["track"].asString();
            json::Value addRack = json::Value::object();
            addRack["track"] = fourth;
            const std::string keys = run("rack.add", addRack)["rack"].asString();
            notesIn(keys, "");
            json::Value save = j(R"({"name": "Keys"})");
            save["rack"] = keys;
            run("rack.preset.save", save);
            onOther();
            name = "rack.preset.load";
            path = "/rack";
            args = j(R"({"name": "Keys"})");
            args["rack"] = rack;
        } else if (variant == 7) {  // a patched-in sourceless Notes module
            onOther();
            name = "rack.patch";
            path = "/modules/keys/rack";
            rowCommand = "module.add";
            rowPath = "/rack";
            args = j(R"({"modules": {"keys": {"type": "notes"}}})");
            args["rack"] = rack;
        } else if (variant == 11) {  // a send's source moved to tr_1, its destination kept
            json::Value send = json::Value::object();
            send["from"] = other;
            send["to"] = listened;
            name = "route.set";
            path = "/from";
            args["route"] = run("route.add", send)["id"].asString();
            args["from"] = "tr_1";
            args["to"] = listened;
        } else if (variant == 12) {  // following Other, sends off; its source given again
            const std::string module = notesIn(rack, other);
            json::Value offSends = j(R"({"source_sends": false})");
            offSends["module"] = module;
            run("module.set", offSends);
            midiSend(other);
            name = "module.set";
            path = "/source_sends";
            args["module"] = module;
            args["source"] = other;
            args["source_sends"] = true;
        } else {  // Synth's Out as Other's input (round 199 probe I; 8, 9 round 200 F3; 10)
            const std::string synth =
                run("track.add", j(R"({"name": "Synth"})"))["track"].asString();
            json::Value addRack = json::Value::object();
            addRack["track"] = synth;
            json::Value made = run("rack.add", addRack);
            const std::string synthRack = made["rack"].asString();
            notesIn(synthRack, "");
            midiSend(synth);
            json::Value send = json::Value::object();
            send["from"] = other;
            send["to"] = listened;
            run("route.add", send);
            const std::string out = made["out"].asString();
            name = "track.set";
            path = "/record_rack";
            args["track"] = other;
            args["record_rack"] = out;
            if (variant == 8) args["parent_send"] = false;
            if (variant == 9) args["parent_send"] = true;  // on already: no new edge
            if (variant == 10) {  // under Listened, its parent send off, then on
                json::Value move = json::Value::object();
                move["track"] = other;
                move["parent"] = listened;
                run("track.move", move);
                json::Value off = j(R"({"parent_send": false})");
                off["track"] = other;
                run("track.set", off);
                args["parent_send"] = true;
            }
            // Every kind of edge the check walks is in this project.
            std::set<model::CycleEdgeKind> kinds;
            for (const model::CycleEdge& e : model::cycleEdges(app->view())) kinds.insert(e.kind);
            CHECK(kinds.size() == model::kCycleEdgeKinds.size());
        }
        const cmd::CommandInfo* info = registry.find(name);
        REQUIRE(info);
        CHECK(std::any_of(info->errors.begin(), info->errors.end(),
                          [](const cmd::ErrorSpec& e) { return e.code == "modulation.cycle"; }));
        const std::string before = model::serializeProject(app->view());
        const auto r = d.execute({name, args, kTest});
        REQUIRE_FALSE(r);
        CHECK(r.error().code == "modulation.cycle");
        CHECK(r.error().path == "/args" + path);
        const std::string_view wantCommand = rowCommand ? rowCommand : name;
        const std::string_view wantPath = rowCommand ? std::string_view(rowPath) : path;
        const auto row = std::find_if(detail::kCycleRows.begin(), detail::kCycleRows.end(),
                                      [&](const detail::CycleRow& x) {
                                          return x.by == detail::CycleBy::Wrapper &&
                                                 x.command == wantCommand && x.path == wantPath;
                                      });
        CHECK_MESSAGE(row != detail::kCycleRows.end(), "no row " << wantCommand << " " << wantPath);
        if (row != detail::kCycleRows.end()) CHECK(r.error().hint == row->hint);
        CHECK(model::serializeProject(app->view()) == before);
        if (variant == 10) {  // its hint followed: the record rack left out
            json::Value parentOnly = j(R"({"parent_send": true})");
            parentOnly["track"] = args["track"];
            const auto followed = d.execute({"track.set", parentOnly, kTest});
            CHECK_MESSAGE(followed, (followed ? "" : followed.error().toString()));
        }
        if (variant == 11 || variant == 12) {  // its hint followed: that argument left out
            json::Value kept = args;
            kept.asObject().erase(variant == 11 ? "from" : "source_sends");
            const auto followed = d.execute({name, kept, kTest});
            CHECK_MESSAGE(followed, (followed ? "" : followed.error().toString()));
        }
    }
}

TEST_CASE("modulation commands: exploding takes onto tracks may not close a cycle (M5, G2)") {
    Root root;
    auto app = makeApp(root.path);
    cmd::Registry registry;
    registerEngineCommands(registry);
    cmd::Dispatcher d(registry, *app);
    app->setupFixture(d, "song");
    auto run = [&](std::string name, const json::Value& args) {
        auto r = d.execute({std::move(name), args, kTest});
        REQUIRE_MESSAGE(r, (r ? "" : r.error().toString()));
        return *r;
    };
    // T (tr_3) sits in the buss F (tr_2) with its parent send off, so a rack
    // on T may follow F and modulate an FX on T's second take: T does not
    // feed F. A new channel for that take, under F with its send on, would.
    run("track.add", j(R"({"name": "F", "type": "buss"})"));
    run("track.add", j(R"({"name": "T", "parent": "tr_2"})"));
    run("track.set", j(R"({"track": "tr_3", "parent_send": false})"));
    const auto added = run("item.add", j(R"({"track": "tr_3", "bar": 1, "notation": "1: C4:w"})"));
    const std::string item = added.find("item")->asString();
    json::Value copy = json::Value::object();
    copy["item"] = item;
    copy["from"] = added.find("take")->asString();
    const std::string second = run("take.add", copy)["id"].asString();
    json::Value fx = json::Value::object();
    fx["take"] = second;
    fx["plugin"] = "com.suppleaudio.test.gain";
    const std::string gain = run("fx.add", fx)["fx"].asString();
    json::Value modulate = j(R"({"source": "follower", "from": "tr_2", "depth": 0.2})");
    modulate["target"] = json::Value::object();
    modulate["target"]["fx"] = gain;
    modulate["target"]["param"] = "gain";
    run("modulate", modulate);
    const auto routes = app->view().modulations.size();
    const auto tracks = app->view().tracks.size();
    json::Value explode = json::Value::object();
    explode["item"] = item;
    auto refused = d.execute({"item.explode-takes", explode, kTest});
    REQUIRE_FALSE(refused);
    CHECK(refused.error().code == "modulation.cycle");
    CHECK(refused.error().path == "/args/item");
    CHECK(refused.error().hint == "remove the route, or use mode serial");
    CHECK(app->view().tracks.size() == tracks);  // no channel made
    // Serial keeps every take on T: allowed, the route still on its FX.
    explode["mode"] = "serial";
    run("item.explode-takes", explode);
    CHECK(app->view().modulations.size() == routes);
    CHECK(model::trackOfTakeFx(app->view(), *model::Id::parse(gain)) == model::Id::parse("tr_3"));
}

TEST_CASE(
    "modulation commands: a copy past 4096 routes is refused whole; a recording's is trimmed "
    "(M5)") {
    Root root;
    auto app = makeApp(root.path);
    cmd::Registry registry;
    registerEngineCommands(registry);
    cmd::Dispatcher d(registry, *app);
    app->setupFixture(d, "song_with_mod_out");
    auto run = [&](std::string name, const json::Value& args) {
        auto r = d.execute({std::move(name), args, kTest});
        REQUIRE_MESSAGE(r, (r ? "" : r.error().toString()));
        return *r;
    };
    const auto added = run("item.add", j(R"({"track": "tr_1", "bar": 1, "notation": "1: C4:w"})"));
    const std::string item = added.find("item")->asString();
    json::Value fx = json::Value::object();
    fx["take"] = added.find("take")->asString();
    fx["plugin"] = "com.suppleaudio.test.gain";
    const auto takeFx = *model::Id::parse(run("fx.add", fx)["fx"].asString());
    json::Value add = j(R"({"source": {"module": "mo_2", "input": "in_1"}, "depth": 0.25})");
    add["target"] = json::Value::object();
    add["target"]["fx"] = takeFx.str();
    add["target"]["param"] = "gain";
    const auto original = *model::Id::parse(run("modulation.add", add)["modulation"].asString());
    // Filled to the limit with routes into the track's own gain (fx_1), then
    // opened: one more copy of the take's route would pass it.
    {
        const model::Session& head = app->head();
        model::EditTxn t(head, head.version + 1);
        const model::Id modOut = *model::Id::parse("mo_2"), gain = *model::Id::parse("fx_1");
        for (std::size_t i = head.modulations.size(); i < model::kMaxModulations; ++i)
            t.create(model::Modulation{{modOut, "in_1"}, {gain, "p" + std::to_string(i)}, 0.1});
        auto full = t.commit();
        REQUIRE_MESSAGE(full, (full ? "" : full.error().toString()));
        REQUIRE(writeFileAtomic(root.path / "full.json", model::serializeProject(*full)));
    }
    run("project.open", j(R"({"path": "full.json"})"));
    REQUIRE(app->head().modulations.size() == model::kMaxModulations);
    for (const char* command : {"item.duplicate", "item.split"}) {
        CAPTURE(command);
        json::Value args = json::Value::object();
        args["item"] = item;
        if (std::string_view(command) == "item.split") args["at"] = 2.0;
        auto refused = d.execute({command, args, kTest});
        REQUIRE_FALSE(refused);
        CHECK(refused.error().code == "modulation.limit");
        CHECK(refused.error().path == "/args/item");
        CHECK(refused.error().message.find("4097") != std::string::npos);
        CHECK(refused.error().hint.find("remove at least 1 ") != std::string::npos);
        CHECK(app->head().items.size() == 1);  // nothing made
    }
    // The overdub's settling trims instead: the copy's route goes, named
    // with the limit as its reason, and the rest of the edit stands.
    model::EditTxn t(app->head(), app->head().version + 1);
    model::Modulation copy = *app->head().modulations.find(original);
    const model::Id made = t.create(copy);
    t.copiedRoute(made, original);
    const auto dropped = settleCopiedRoutes(t, true);
    REQUIRE(dropped.size() == 1);
    CHECK(dropped[0].original == original);
    CHECK(dropped[0].reason == model::RouteWarningReason::Limit);
    CHECK(dropped[0].message.find("modulation.add") != std::string::npos);
    CHECK_FALSE(t.exists<model::Modulation>(made));
    CHECK(t.preview().modulations.size() == model::kMaxModulations);
    // A copy whose source the destination lacks (a paste from a retained
    // version naming a Mod Out since removed) goes first, with reason
    // source (round 193: the warning carries it).
    model::EditTxn u(app->head(), app->head().version + 1);
    model::Modulation orphan = *app->head().modulations.find(original);
    orphan.source.module = *model::Id::parse("mo_1");  // the rack's Out, not a Mod Out
    const model::Id strayCopy = u.create(orphan);
    u.copiedRoute(strayCopy, original);
    const auto unsourced = settleCopiedRoutes(u, false);
    REQUIRE(unsourced.size() == 1);
    CHECK(unsourced[0].reason == model::RouteWarningReason::Source);
    CHECK_FALSE(u.exists<model::Modulation>(strayCopy));
}
