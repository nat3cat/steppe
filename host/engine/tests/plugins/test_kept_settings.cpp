// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Settings that a plug-in changed without telling the host, when its instance goes.
#include <doctest/doctest.h>
#include <supple/base/sleep.h>
#include <supple/engine/app.h>
#include <supple/engine/instance_pool.h>
#include <supple/host/bridge.h>
#include <supple/host/instance.h>
#include <supple/model/session_edits.h>
#include <supple/test/result.h>

#include <chrono>
#include <vector>

#include "plugins/edge_rig.h"

using namespace supple;
using namespace supple::engine;
using namespace app_test;

namespace {
// The edge fixture's own state. It says nothing of having it.
const Bytes kSilent{0, 0, 0, 9};
}  // namespace

TEST_CASE("undoing the removal of an FX brings back what its plug-in never reported") {
    for (const bool playing : {true, false}) {
        CAPTURE(playing);
        EdgeRig rig(playing);
        rig.changeSilently(kSilent);
        rig.run("fx.remove", R"({"fx":"fx_1"})");
        rig.settle();
        CHECK_FALSE(rig.app->instanceOf(kFx));
        rig.run("history.undo");
        CHECK(rig.held() == kSilent);
        // The instance holds them again: a second round finds them too, and a save takes them.
        rig.run("track.remove", R"({"track":"tr_1"})");
        rig.settle();
        CHECK_FALSE(rig.app->instanceOf(kFx));
        rig.run("history.undo");
        CHECK(rig.held() == kSilent);
        rig.run("project.save", R"({"path":"kept.json"})");
        CHECK(rig.stored() == kSilent);
        // Once they are a version, undoing it means doing without them.
        rig.run("history.undo");
        CHECK(rig.held() == Bytes{0, 0, 0, 0});
    }
}

TEST_CASE("settings kept for an FX without an instance are saved, and undone like any others") {
    EdgeRig rig(true);
    rig.changeSilently(kSilent);
    rig.run("fx.remove", R"({"fx":"fx_1"})");
    rig.settle();
    rig.app->stopEngine();
    rig.run("history.undo");
    REQUIRE_FALSE(rig.app->instanceOf(kFx));
    rig.run("project.save", R"({"path":"kept.json"})");
    CHECK(rig.stored() == kSilent);
    rig.run("history.undo");
    CHECK(rig.held() == Bytes{0, 0, 0, 0});
}

TEST_CASE("another isolation keeps what the plug-in never reported") {
    host::setBridgeExecutable(BRIDGE_PATH);
    EdgeRig rig(true);
    rig.changeSilently(kSilent);
    rig.run("fx.set", R"({"fx":"fx_1","isolation":"dedicated"})");
    CHECK(rig.app->instanceOf(kFx)->isolated());
    CHECK(rig.held() == kSilent);
    rig.run("fx.set", R"({"fx":"fx_1","isolation":"in_process"})");
    CHECK_FALSE(rig.app->instanceOf(kFx)->isolated());
    CHECK(rig.held() == kSilent);
    // A restart is the way back to what the project has.
    rig.run("fx.restart", R"({"fx":"fx_1"})");
    CHECK(rig.held() == Bytes{0, 0, 0, 0});
}

TEST_CASE("a load override keeps what the plug-in never reported, also while it is disabled") {
    host::setBridgeExecutable(BRIDGE_PATH);
    EdgeRig rig(true);
    rig.changeSilently(kSilent);
    rig.run("plugin.override", R"({"plugin":"com.suppleaudio.test.edge","mode":"bridge"})");
    CHECK(rig.app->instanceOf(kFx)->isolated());
    CHECK(rig.held() == kSilent);
    rig.run("plugin.override", R"({"plugin":"com.suppleaudio.test.edge","mode":"disable"})");
    rig.settle();
    REQUIRE_FALSE(rig.app->instanceOf(kFx));
    rig.run("project.save", R"({"path":"kept.json"})");
    CHECK(rig.stored() == kSilent);
}

TEST_CASE("an edit of the state keeps what the plug-in never reported, for undo and redo") {
    for (const bool playing : {true, false}) {
        CAPTURE(playing);
        EdgeRig rig(playing);
        rig.changeSilently(kSilent);
        rig.setState({0, 1, 0, 0});
        CHECK(rig.held() == Bytes{0, 1, 0, 0});
        rig.changeSilently({0, 1, 0, 5});
        rig.run("history.undo");
        CHECK(rig.held() == kSilent);
        rig.run("history.redo");
        CHECK(rig.held() == Bytes{0, 1, 0, 5});
    }
}

TEST_CASE("a parameter set in the project starts from what the plug-in holds") {
    EdgeRig rig(true);
    // Mode 30 has a writable parameter 7, the second byte of its state.
    rig.setState({30, 0, 0, 0});
    CHECK(rig.held() == Bytes{30, 0, 0, 0});
    rig.changeSilently({30, 0, 0, 9});
    rig.run("fx.param.set", R"({"fx":"fx_1","values":{"7":4}})");
    CHECK(rig.stored() == Bytes{30, 4, 0, 9});
    CHECK(rig.held() == Bytes{30, 4, 0, 9});
}

TEST_CASE("a preset is saved from what the plug-in plays, not from what it began with") {
    for (const bool playing : {true, false}) {
        CAPTURE(playing);
        EdgeRig rig(playing);
        rig.setState({30, 1, 0, 0});
        CHECK(rig.held() == Bytes{30, 1, 0, 0});
        if (!playing) rig.app->stopEngine();
        SUBCASE("and the project has") {}
        SUBCASE("without a word to the project") { rig.changeSilently({30, 1, 0, 9}); }
        const Bytes plays = requireValue(rig.app->instanceOf(kFx)->saveState());
        rig.run("fx.preset.save", R"({"fx":"fx_1","name":"Mine"})");
        rig.setState({0, 0, 0, 1});
        rig.run("fx.preset.load", R"({"fx":"fx_1","name":"Mine"})");
        CHECK(rig.held() == plays);
        CHECK(rig.stored() == plays);
    }
}

TEST_CASE("a preset gives an FX its own settings, whatever became of them before") {
    for (const bool playing : {true, false}) {
        CAPTURE(playing);
        EdgeRig rig(playing);
        const Bytes a{0, 1, 0, 0}, b{0, 2, 0, 0};
        const auto load = [&](const char* name) {
            rig.run("fx.preset.load",
                    json::Value::object({{"fx", "fx_1"}, {"name", json::Value(name)}}));
        };
        const auto save = [&](const Bytes& state, const char* name) {
            rig.setState(state);
            rig.held();
            rig.run("fx.preset.save",
                    json::Value::object({{"fx", "fx_1"}, {"name", json::Value(name)}}));
        };
        save(b, "B");
        save(a, "A");
        if (!playing) rig.app->stopEngine();
        rig.changeSilently({0, 1, 0, 9});
        SUBCASE("after another") {
            load("B");
            CHECK(rig.held() == b);
            load("A");
            CHECK(rig.held() == a);
            rig.run("history.undo");
            CHECK(rig.held() == b);
        }
        SUBCASE("once more") {
            load("A");
            CHECK(rig.held() == a);
        }
    }
}

TEST_CASE("a new FX begins as its plug-in does, not as one of the same id on another branch") {
    EdgeRig rig(true);
    const model::Id second{model::Kind::Fx, 2};
    const char* add = R"({"track":"tr_1","plugin":"com.suppleaudio.test.edge"})";
    const auto held = [&] {
        rig.settle();
        REQUIRE(rig.app->instanceOf(second));
        return requireValue(rig.app->instanceOf(second)->saveState());
    };
    rig.run("branch.create", R"({"name":"other"})");
    rig.run("branch.switch", R"({"name":"main"})");
    CHECK(rig.run("fx.add", add)["fx"] == "fx_2");
    held();
    REQUIRE(rig.app->instanceOf(second)->loadState(kSilent));
    rig.run("branch.switch", R"({"name":"other"})");
    rig.settle();
    CHECK(rig.run("fx.add", add)["fx"] == "fx_2");
    CHECK(held() == Bytes{0, 0, 0, 0});
}

TEST_CASE("the pool keeps settings for undo within its bound, the oldest go first") {
    InstancePool pool(engine_fixture::fixturePlugin);
    model::EditTxn edit(model::Session::create(), 1);
    std::vector<model::Id> ids;
    for (int i = 0; i < 4; ++i) {
        model::FxInstance fx;
        fx.plugin.id = "com.suppleaudio.test.edge";
        ids.push_back(edit.create(fx));
        edit.modify<model::Track>(model::kMaster,
                                  [&](auto& master) { master.chain.push_back(ids.back()); });
    }
    const auto all = requireValue(edit.commit());
    const auto without = [&](const model::Session& from, std::vector<model::Id> gone) {
        model::EditTxn removal(from, from.version + 1);
        for (const auto id : gone) model::removeFx(removal, id);
        return requireValue(removal.commit());
    };
    const auto load = [&](model::Id id) {
        return requireValue(pool.get(id, *all.fx.find(id), all));
    };
    pool.setKeptLimit(8);  // two states of the fixture
    for (std::uint8_t i = 0; i < 4; ++i)
        REQUIRE(load(ids[i])->loadState(Bytes{0, 0, 0, std::uint8_t(i + 1)}));
    // The last one stays in the project; its instance goes with its settings.
    pool.renew(ids[3]);
    auto left = all;
    for (std::size_t i = 0; i < 3; ++i) {
        left = without(left, {ids[i]});
        pool.prune(left);
    }
    CHECK(pool.size() == 0);
    CHECK(requireValue(load(ids[0])->saveState()) == Bytes{0, 0, 0, 0});
    CHECK(requireValue(load(ids[1])->saveState()) == Bytes{0, 0, 0, 2});
    CHECK(requireValue(load(ids[2])->saveState()) == Bytes{0, 0, 0, 3});
    // Only the pool has it, so the bound doesn't count it.
    CHECK(requireValue(load(ids[3])->saveState()) == Bytes{0, 0, 0, 4});
}
