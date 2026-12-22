// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// fx.* over the bus: parameters, copies and descriptions.
#include <doctest/doctest.h>
#include <supple/engine/app.h>
#include <supple/host/bridge.h>
#include <supple/host/instance.h>
#include <supple/model/schemas.h>
#include <supple/test/result.h>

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
