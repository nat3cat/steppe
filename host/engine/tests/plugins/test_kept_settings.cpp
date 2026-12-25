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

#include "app_rig.h"
#include "playback/playback_fixture.h"

using namespace supple;
using namespace supple::engine;
using namespace app_test;

namespace {
using Bytes = std::vector<std::uint8_t>;
const model::Id kFx{model::Kind::Fx, 1};
// The edge fixture's own state. It says nothing of having it.
const Bytes kSilent{0, 0, 0, 9};

// The edge fixture on a track, playing or with the engine stopped.
struct EdgeRig : AppRig {
    DummyBackend backend{DummyBackend::Options{.mode = DummyBackend::Mode::Manual}};
    explicit EdgeRig(bool playing) {
        run("track.add");
        run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.edge"})");
        startInCallback(*app, backend);
        settle();
        if (!playing) app->stopEngine();
        REQUIRE(app->instanceOf(kFx));
    }
    ~EdgeRig() { app->stopEngine(); }
    // Both executors take over the latest plan, and what it left out goes.
    void settle() {
        for (int i = 0; i < 4 || app->preparingAudio(); ++i) {
            if (app->engine()) backend.run(1);
            app->tick();
            if (app->preparingAudio()) supple::sleepFor(std::chrono::milliseconds(1));
        }
    }
    Bytes held() {
        settle();
        if (!app->engine()) startInCallback(*app, backend);  // it loads the project then
        host::Instance* instance = app->instanceOf(kFx);
        REQUIRE(instance);
        return requireValue(instance->saveState());
    }
    void changeSilently(const Bytes& state) {
        REQUIRE(app->instanceOf(kFx));
        REQUIRE(app->instanceOf(kFx)->loadState(state));
    }
    // An edit of the project, as a preset is.
    void setState(const Bytes& state) {
        const auto step = requireValue(app->beginTransaction(kTest, "State"));
        const auto hash = "sha256:" + sha256Hex(state);
        app->txn().putBlob(hash, std::make_shared<const model::Blob>(model::Blob{state}));
        app->txn().modify<model::FxInstance>(kFx, [&](auto& fx) { fx.state = hash; });
        REQUIRE(app->commitTransaction(step));
    }
    Bytes stored() {
        const auto& state = app->head().fx.find(kFx)->state;
        return state ? app->head().blobs.at(*state)->data : Bytes{};
    }
};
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
