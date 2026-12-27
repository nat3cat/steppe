// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// fx.* over the bus: parameters, copies and descriptions.
#include <doctest/doctest.h>
#include <supple/engine/app.h>
#include <supple/host/bridge.h>
#include <supple/host/instance.h>
#include <supple/model/schemas.h>
#include <supple/test/result.h>

#include <algorithm>
#include <cmath>
#include <filesystem>

#include "app_rig.h"

using namespace supple;
using namespace supple::engine;
using namespace engine_fixture;
namespace fs = std::filesystem;
using namespace app_test;

TEST_CASE_FIXTURE(AppRig, "latency probes restore semantic patch and standard params") {
    run("track.add");
    run("fx.add", R"({"track":"tr_1","plugin":"Test Gain"})");
    run("fx.param.set", R"({"fx":"fx_1","values":{"latency":"short"}})");
    auto latency = requireValue(
        app->fx().latencySamples(*model::Id::parse("fx_1"), *app->head().fx.begin()->value));
    CHECK(latency > 0);
}

TEST_CASE("plain plugin parameter setters validate names ids text and saved state") {
    Root root;
    AppOptions options;
    options.workdir = root.path;
    options.pluginPath = {kFixture, FIXTURE_VST3_PATH};
    auto app = createApp(options, model::Project::linear());
    EngineRegistry registry;
    cmd::Dispatcher bus(registry, *app);
    REQUIRE(bus.execute({"track.add", j("{}"), kTest}));
    REQUIRE(bus.execute({"fx.add", j(R"({"track":"tr_1","plugin":"Test VST3 Gain"})"), kTest}));
    REQUIRE(bus.execute({"fx.param.set", j(R"({"fx":"fx_1","values":{"Gain":0.25}})"), kTest}));
    const auto* fx = app->head().fx.find(*model::Id::parse("fx_1"));
    REQUIRE(fx->state);
    CHECK(fx->params.at(1) == doctest::Approx(0.25));
    auto info = requireValue(app->plugins().find(fx->plugin.id));
    auto instance = requireValue(host::Instance::create(info, {}));
    REQUIRE(instance->loadState(app->head().blobs.at(*fx->state)->data));
    CHECK(instance->paramValue(1).value() == doctest::Approx(0.25));
    auto text = requireValue(instance->paramText(1, 0.5));
    json::Value args = j(R"({"fx":"fx_1","values":{}})");
    args["values"]["1"] = text;
    REQUIRE(bus.execute({"fx.param.set", args, kTest}));
    CHECK(app->head().fx.find(*model::Id::parse("fx_1"))->params.at(1) == doctest::Approx(0.5));
    const auto before = model::serializeProject(app->head());
    for (const auto* values : {R"({"Gain":2})", R"({"Missing":0})", R"({"Gain":false})"}) {
        args["values"] = j(values);
        REQUIRE_FALSE(bus.execute({"fx.param.set", args, kTest}));
        CHECK(model::serializeProject(app->head()) == before);
    }
    REQUIRE(bus.execute({"fx.add", j(R"({"track":"tr_1","plugin":"Test Edge"})"), kTest}));
    auto readonly =
        requireError(bus.execute({"fx.param.set", j(R"({"fx":"fx_2","values":{"7":1}})"), kTest}));
    CHECK(readonly.code == "fx.param_readonly");
}

TEST_CASE_FIXTURE(AppRig, "fx.set oversamples an effect, runs it in parallel or leaves it late") {
    run("track.add");
    for (int k = 0; k < 2; ++k)
        run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.gain"})");
    const auto fx = [&] { return *app->head().fx.find(*model::Id::parse("fx_2")); };
    run("fx.set", R"({"fx":"fx_2","oversampling":4,"parallel":true,"pdc":"ignore"})");
    CHECK(fx().oversampling == 4);
    CHECK(fx().parallel);
    CHECK(fx().pdc == model::PdcMode::Ignore);
    run("fx.set", R"({"fx":"fx_2","wet":50})");  // what is not named stays
    CHECK(fx().oversampling == 4);
    run("fx.set", R"({"fx":"fx_2","oversampling":1,"parallel":false,"pdc":"compensate"})");
    CHECK(fx().oversampling == 1);
    CHECK_FALSE(fx().parallel);
    CHECK(fx().pdc == model::PdcMode::Compensate);
    CHECK(refusal("fx.set", R"({"fx":"fx_2","oversampling":3})").code == "command.invalid_args");
    // In a rack cables do what a chain's order does.
    run("rack.add");
    run("module.add", R"({"rack":"rk_1","plugin":"com.suppleaudio.test.gain"})");
    run("fx.set", R"({"fx":"fx_3","oversampling":2})");
    for (const char* args : {R"({"fx":"fx_3","parallel":true})", R"({"fx":"fx_3","pdc":"ignore"})"})
        CHECK(refusal("fx.set", args).code == "fx.chain_only");
}

TEST_CASE_FIXTURE(AppRig, "fx.set lets a plug-in rest in silence, and a copy may too") {
    run("track.add");
    run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.gain"})");
    const auto rests = [&](const char* fx) {
        return app->head().fx.find(*model::Id::parse(fx))->autoBypassOnSilence;
    };
    CHECK_FALSE(rests("fx_1"));
    run("fx.set", R"({"fx":"fx_1","auto_bypass_on_silence":true})");
    CHECK(rests("fx_1"));
    run("fx.set", R"({"fx":"fx_1","wet":50})");
    CHECK(rests("fx_1"));
    run("fx.copy", R"({"fx":"fx_1","track":"tr_1"})");
    CHECK(rests("fx_2"));
    run("fx.set", R"({"fx":"fx_1","auto_bypass_on_silence":false})");
    CHECK_FALSE(rests("fx_1"));
}

TEST_CASE_FIXTURE(AppRig, "session.describe calls an effect bypassed that no envelope plays") {
    run("track.add");
    run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.gain"})");
    const auto bypassed = [&] {
        return run("session.describe")["text"].asString().find("(bypassed)") != std::string::npos;
    };
    CHECK_FALSE(bypassed());
    run("fx.set", R"({"fx":"fx_1","bypass":true})");
    CHECK(bypassed());
    run("env.add", R"({"fx":"fx_1","param":"host.bypass","points":[{"beat":4,"value":false}]})");
    CHECK_FALSE(bypassed());
    run("env.set", R"({"env":"en_1","active":false})");
    CHECK(bypassed());
}

TEST_CASE_FIXTURE(AppRig, "session.describe and rack.get say what fx.set left out") {
    run("track.add");
    run("rack.add", R"({"track":"tr_1"})");
    run("module.add", R"({"rack":"rk_1","plugin":"com.suppleaudio.test.gain"})");
    run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.gain"})");
    const auto text = [&] { return run("session.describe")["text"].asString(); };
    const auto module = [&](const char* detail) {
        auto rack = run("rack.get", R"({"rack":"rk_1","detail":")" + std::string(detail) + "\"}");
        if (rack["modules"].isArray())
            for (const auto& m : rack["modules"].asArray())
                if (m.find("fx")) return m;
        if (rack["modules"].isObject())
            for (const auto& m : rack["modules"].asObject())
                if (m.value.find("fx")) return m.value;
        FAIL("no plug-in in the rack");
        return json::Value();
    };
    CHECK(text().find("offline") == std::string::npos);
    CHECK_FALSE(module("brief").find("plugin_offline"));
    CHECK_FALSE(module("brief").find("plugin_bypassed"));
    run("fx.set", R"({"fx":"fx_2","offline":true})");
    CHECK(text().find("fx_2 Test Gain (offline)") != std::string::npos);
    run("fx.set", R"({"fx":"fx_1","offline":true,"bypass":true})");
    CHECK(text().find("fx_1 Test Gain (offline)") != std::string::npos);
    for (const char* detail : {"brief", "graph"}) {
        const json::Value m = module(detail);
        REQUIRE(m.find("plugin_offline"));
        CHECK(m.find("plugin_offline")->asBool());
        REQUIRE(m.find("plugin_bypassed"));
        CHECK(m.find("plugin_bypassed")->asBool());
        CHECK_FALSE(m.find("bypass"));  // the module's own
    }
}

TEST_CASE_FIXTURE(AppRig, "fx.copy takes the running plugin's state, not the model's") {
    run("track.add", R"({"name":"A"})");
    run("track.add", R"({"name":"B"})");
    run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.edge"})");
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    startInCallback(*app, backend);
    backend.run(1);
    app->tick();
    auto* instance = app->instanceOf(*model::Id::parse("fx_1"));
    REQUIRE(instance);
    // A change only the plugin knows about (the model still has no state).
    const std::vector<std::uint8_t> live{0, 9, 0, 0};
    REQUIRE(instance->loadState(live));
    REQUIRE_FALSE(app->head().fx.find(*model::Id::parse("fx_1"))->state);
    auto copied = run("fx.copy", R"({"fx":"fx_1","track":"tr_2"})");
    const auto* copy = app->head().fx.find(*model::Id::parse(copied["fx"].asString()));
    REQUIRE(copy);
    REQUIRE(copy->state);
    CHECK(app->head().blobs.at(*copy->state)->data == live);
    app->stopEngine();  // before the backend goes out of scope
}

namespace {
// The `reason`s of a reply's fx.not_copied warnings, in order.
std::vector<std::string> leftOut(const json::Value& reply) {
    std::vector<std::string> out;
    const json::Value* warnings = reply.find("warnings");
    if (!warnings) return out;
    for (const json::Value& w : warnings->asArray())
        if (w.find("code")->asString() == "fx.not_copied")
            out.push_back(w.find("reason")->asString());
    return out;
}
}  // namespace

TEST_CASE_FIXTURE(AppRig, "fx.copy brings the envelopes and the modulation of the plug-in") {
    setupFixture(*app, d, "song_with_modulation");
    run("track.add", R"({"name":"Other"})");
    run("env.add",
        R"({"fx":"fx_1","param":"gain","points":[{"beat":0,"value":-12},{"beat":4,"value":0}]})");
    run("autoitem.add",
        R"({"env":"en_1","position":8,"length":4,"points":[{"beat":0,"value":-3}]})");
    const auto version = app->head().version;
    const model::Session before = app->head();
    const auto* envelope = before.envelopes.find({model::Kind::Envelope, 1});

    const auto copied = run("fx.copy", R"({"fx":"fx_1","track":"tr_2"})");
    CHECK_FALSE(copied.find("warnings"));
    CHECK(app->head().version == version + 1);  // one undo step
    const model::Id copy = *model::Id::parse(copied.find("fx")->asString());
    const model::Session& s = app->head();
    REQUIRE(s.envelopes.size() == 2);
    const auto& lane = *std::next(s.envelopes.begin());
    CHECK(lane.value->target.object == copy);
    CHECK(lane.value->points == envelope->points);
    REQUIRE(s.autoItems.size() == 2);
    CHECK(std::next(s.autoItems.begin())->value->envelope == lane.id);
    REQUIRE(s.modulations.size() == 2);
    const model::Modulation& route = *std::next(s.modulations.begin())->value;
    CHECK(route.target == model::EnvTarget{copy, "gain"});
    CHECK(route.source == before.modulations.begin()->value->source);
    CHECK(route.depth == 0.25);
    run("history.undo");
    CHECK(app->head().envelopes.size() == 1);
    CHECK(app->head().autoItems.size() == 1);
    CHECK(app->head().modulations.size() == 1);

    // Only the plug-in and its settings.
    run("fx.copy", R"({"fx":"fx_1","track":"tr_2","automation":false})");
    CHECK(app->head().fx.size() == 2);
    CHECK(app->head().envelopes.size() == 1);
    CHECK(app->head().modulations.size() == 1);
}

TEST_CASE_FIXTURE(AppRig, "fx.copy brings the plug-in's keys where they do not loop") {
    run("track.add", R"({"name":"Kick"})");
    run("track.add", R"({"name":"Bass"})");
    run("track.add", R"({"name":"Lead"})");
    run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.sine"})");
    run("item.add", R"({"track":"tr_1","bar":1,"notation":"voice k; 1: C4:w"})");
    run("track.set", R"({"track":"tr_1","parent_send":false})");
    run("fx.add", R"({"track":"tr_2","plugin":"com.suppleaudio.test.keymix"})");
    run("route.add", R"({"from":"tr_1","fx":"fx_2","volume_db":-6})");
    run("env.add",
        R"({"route":"sd_1","param":"volume","points":[{"beat":0,"value":-6},{"beat":4,"value":-9}]})");

    const auto copied = run("fx.copy", R"({"fx":"fx_2","track":"tr_3"})");
    CHECK(leftOut(copied).empty());
    REQUIRE(app->head().routes.size() == 2);
    const model::Route& key = *std::next(app->head().routes.begin())->value;
    CHECK(key.from.track == model::Id{model::Kind::Track, 1});
    CHECK(key.to.fx->str() == copied.find("fx")->asString());
    CHECK(key.volumeDb == -6);
    CHECK(app->head().envelopes.size() == 2);  // the key's level
    // It is heard: the copy plays the key alone, as the original does.
    const auto peak = [&] {
        const auto mix = requireValue(app->renderMix({.startSeconds = 0, .endSeconds = 0.5}));
        float most = 0;
        for (const float x : mix.audio.channels[0]) most = std::max(most, std::abs(x));
        return most;
    };
    run("fx.remove", R"({"fx":"fx_2"})");
    CHECK(peak() > 0.01f);
    run("fx.remove", std::string(R"({"fx":")") + copied.find("fx")->asString() + R"("})");
    CHECK(peak() == 0.0f);
    run("history.undo");
    run("history.undo");

    // Onto the track the key comes from, and onto one that feeds it.
    CHECK(leftOut(run("fx.copy", R"({"fx":"fx_2","track":"tr_1"})")) ==
          std::vector<std::string>{"cycle"});
    run("track.add", R"({"name":"Drums","type":"buss"})");
    run("fx.add", R"({"track":"tr_4","plugin":"com.suppleaudio.test.keymix"})");
    const auto fx = app->head().tracks.find({model::Kind::Track, 4})->chain[0].str();
    run("route.add", R"({"from":"tr_4","fx":"fx_2"})");
    CHECK(leftOut(run("fx.copy", R"({"fx":"fx_2","track":"tr_2","chain":"input"})")) ==
          std::vector<std::string>{"input", "input"});
    run("track.move", R"({"track":"tr_3","parent":"tr_4"})");
    CHECK(leftOut(run("fx.copy", R"({"fx":"fx_2","track":"tr_3"})")) ==
          std::vector<std::string>{"cycle"});
}

TEST_CASE_FIXTURE(AppRig, "fx.copy leaves the envelopes of a clip's plug-in: they count from it") {
    setupFixture(*app, d, "song_with_clip");
    const auto take = app->head().clips.begin()->value->activeTake->str();
    const auto fx =
        run("fx.add", R"({"take":")" + take + R"(","plugin":"com.suppleaudio.test.gain"})")
            .find("fx")
            ->asString();
    run("env.add", R"({"fx":")" + fx + R"(","param":"gain","points":[{"beat":0,"value":-12}]})");
    const auto copied = run("fx.copy", R"({"fx":")" + fx + R"(","track":"tr_1"})");
    CHECK(leftOut(copied) == std::vector<std::string>{"clip"});
    CHECK(app->head().envelopes.size() == 1);
}

TEST_CASE_FIXTURE(AppRig, "a recorded fx.copy makes the same objects again") {
    setupFixture(*app, d, "song_with_modulation");
    run("env.add", R"({"fx":"fx_1","param":"gain","points":[{"beat":0,"value":-12}]})");
    const model::Session before = app->head();
    run("fx.copy", R"({"fx":"fx_1","track":"tr_1"})");
    const auto* made = app->versions().version(app->head().version);
    auto steps = made->txn.invocations;
    REQUIRE(steps.size() == 1);
    REQUIRE(steps[0].args.find("automation")->asBool());
    const auto again = [&] {
        return requireValue(app->history().replay(registry, before, steps, made->id + 1)).session;
    };
    CHECK(again().envelopes.size() == 2);
    CHECK(again().modulations.size() == 2);
    // One of a build that copied the plug-in alone.
    steps[0].args.asObject().erase("automation");
    CHECK(again().fx.size() == 2);
    CHECK(again().envelopes.size() == 1);
    CHECK(again().modulations.size() == 1);
}

TEST_CASE_FIXTURE(AppRig, "fx.describe marks the parameters a modulation route can take") {
    setupFixture(*app, d, "song_with_mod_out");
    auto r = run("fx.describe", R"({"fx": "fx_1", "full": true})");
    auto params = r["params"];
    REQUIRE(params.find("gain"));
    CHECK(params["gain"].find("modulatable"));
    CHECK(params["gain"]["modulatable"].asBool());
    REQUIRE(params.find("latency"));
    CHECK_FALSE(params["latency"].find("modulatable"));
}
