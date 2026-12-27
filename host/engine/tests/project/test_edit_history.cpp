// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <string>
#include <vector>

#include "app_rig.h"
#include "plugins/edge_rig.h"

using namespace supple;
using namespace supple::engine;
using namespace app_test;

TEST_CASE_FIXTURE(AppRig,
                  "every move of the head emits session.changed once, as the head is then") {
    const auto moved = [&](std::string command, Args args = "{}") {
        CAPTURE(command);
        app->takeEvents();
        run(std::move(command), std::move(args));
        std::vector<json::Value> changes;
        for (auto& [topic, payload] : app->takeEvents())
            if (topic == "session.changed") changes.push_back(std::move(payload));
        REQUIRE(changes.size() == 1);
        CHECK(*changes[0].find("version") == json::Value(app->head().version));
        CHECK(*changes[0].find("branch") == json::Value(app->versions().branch()));
    };
    moved("track.add", R"({"name":"Bass"})");
    moved("history.undo");
    moved("history.redo");
    moved("branch.create", R"({"name":"agent/a","switch":true})");
    moved("track.set", R"({"track":"tr_1","volume_db":-6})");
    moved("branch.switch", R"({"name":"main"})");
    moved("branch.merge", R"({"from":"agent/a"})");  // a fast-forward
    moved("branch.switch", R"({"name":"agent/a"})");
    moved("track.set", R"({"track":"tr_1","volume_db":-9})");
    moved("branch.switch", R"({"name":"main"})");
    moved("track.set", R"({"track":"tr_1","name":"Low"})");
    moved("branch.merge", R"({"from":"agent/a"})");  // a replay
    CHECK(app->head().tracks.find({model::Kind::Track, 1})->volumeDb == -9);
    REQUIRE(app->save(root.path / "a.json"));
    moved("project.new");
    moved("project.open", Args(json::Value::object({{"path", (root.path / "a.json").string()}})));
}

TEST_CASE_FIXTURE(AppRig,
                  "a replay that fails leaves the head and the open transaction as they were") {
    bool undone = false;
    app->takeEvents();
    const auto base = app->head();
    const auto steps = std::vector<model::Invocation>{{"track.add", j(R"({"name":"Bass"})")},
                                                      {"track.remove", j(R"({"track":"tr_9"})")}};
    auto id = app->beginTransaction(kTest, "outer");
    REQUIRE(id);
    app->history().onRollback([&] { undone = true; });
    const auto failed = app->history().replay(registry, base, steps, base.version + 1);
    REQUIRE_FALSE(failed);
    // The transaction that was open is as it was, and so is the head.
    CHECK(app->history().open());
    CHECK_FALSE(app->history().replaying());
    CHECK_FALSE(undone);
    CHECK(app->view().tracks.size() == base.tracks.size());
    CHECK(app->takeEvents().empty());
    REQUIRE(app->rollbackTransaction(*id));
    CHECK(undone);
}

TEST_CASE_FIXTURE(AppRig, "a merge replays module.randomize with the values the branch heard") {
    run("rack.add", "{}");
    run("module.add", R"({"rack":"rk_1","type":"vca"})");  // mo_2
    run("branch.create", R"({"name":"wild"})");
    run("module.randomize", R"({"module":"mo_2","amount":1})");
    const auto heard = app->head().modules.find({model::Kind::Module, 2})->params;
    run("branch.switch", R"({"name":"main"})");
    // Other versions than the branch had when it chose its values.
    run("track.add", "{}");
    run("track.add", "{}");
    CHECK(app->head().modules.find({model::Kind::Module, 2})->params != heard);
    run("branch.merge", R"({"from":"wild"})");
    CHECK(app->head().modules.find({model::Kind::Module, 2})->params == heard);
}

TEST_CASE_FIXTURE(AppRig, "a track keeps the colour of its branch in a merge") {
    run("branch.create", R"({"name":"idea"})");
    run("track.add", R"({"name":"Idea"})");
    const auto colour = [&](std::string_view name) {
        for (const auto& track : app->head().tracks)
            if (track.value->name == name) return track.value->color;
        return std::string("no such track");
    };
    const auto there = colour("Idea");
    run("branch.switch", R"({"name":"main"})");
    run("track.add", R"({"name":"Main"})");
    CHECK(colour("Main") == there);  // the first that is free on either
    run("branch.merge", R"({"from":"idea"})");
    CHECK(colour("Idea") == there);
}

TEST_CASE_FIXTURE(AppRig,
                  "agent branches: parallel edits merge by replay; conflicts are reported") {
    auto call = [&](std::string command, std::string_view args) {
        auto r = d.execute({std::move(command), j(args), kTest});
        return r;
    };
    REQUIRE(call("track.add", R"({"name": "Drums"})"));
    REQUIRE(call("branch.create", R"({"name": "agent/claude/bass"})"));
    // On the branch: a bass track (tr_2 here) and a level change on it.
    REQUIRE(call("track.add", R"({"name": "Bass"})"));
    REQUIRE(call("track.set", R"({"track": "tr_2", "volume_db": -4})"));
    // Meanwhile on main: a keys track (also tr_2 there) and a drums tweak.
    REQUIRE(call("branch.switch", R"({"name": "main"})"));
    REQUIRE(call("track.add", R"({"name": "Keys"})"));
    REQUIRE(call("track.set", R"({"track": "tr_1", "mute": true})"));
    auto diff = requireValue(call("branch.diff", R"({"a": "main", "b": "agent/claude/bass"})"));
    CHECK(diff["changes"].size() >= 2);

    auto merged = requireValue(call("branch.merge", R"({"from": "agent/claude/bass"})"));
    CHECK_FALSE(merged["fast_forward"].asBool());
    CHECK(merged["remapped"]["tr_2"].asString() == "tr_3");
    const auto& s = app->head();
    CHECK(s.tracks.find(*model::Id::parse("tr_2"))->name == "Keys");
    CHECK(s.tracks.find(*model::Id::parse("tr_3"))->name == "Bass");
    CHECK(s.tracks.find(*model::Id::parse("tr_3"))->volumeDb == -4.0);  // followed the remap
    CHECK(s.tracks.find(*model::Id::parse("tr_1"))->mute);

    // A conflict: both sides set the drums level.
    REQUIRE(call("branch.create", R"({"name": "agent/claude/drums"})"));
    REQUIRE(call("track.set", R"({"track": "tr_1", "volume_db": -2})"));
    REQUIRE(call("branch.switch", R"({"name": "main"})"));
    REQUIRE(call("track.set", R"({"track": "tr_1", "volume_db": -6})"));
    const auto before = app->versions().headVersion("main");
    auto conflict = call("branch.merge", R"({"from": "agent/claude/drums"})");
    REQUIRE(!conflict);
    CHECK(conflict.error().code == "branch.conflict");
    REQUIRE(conflict.error().details.size() == 1);
    CHECK(conflict.error().details[0].code == "merge.concurrent_edit");
    CHECK(conflict.error().details[0].message.find("volume_db") != std::string::npos);
    CHECK(app->versions().headVersion("main") == before);

    // Only ID-typed arguments follow a remap: a track *named* "tr_4" keeps its name.
    REQUIRE(call("branch.create", R"({"name": "agent/claude/names"})"));
    REQUIRE(call("track.add", R"({"name": "Pad"})"));  // tr_4 on the branch
    REQUIRE(call("track.set", R"({"track": "tr_4", "name": "tr_4", "notes": "copy of tr_1"})"));
    REQUIRE(call("branch.switch", R"({"name": "main"})"));
    REQUIRE(call("track.add", R"({"name": "Lead"})"));  // tr_4 on main
    auto names = requireValue(call("branch.merge", R"({"from": "agent/claude/names"})"));
    CHECK(names["remapped"]["tr_4"].asString() == "tr_5");
    CHECK(app->head().tracks.find(*model::Id::parse("tr_4"))->name == "Lead");
    CHECK(app->head().tracks.find(*model::Id::parse("tr_5"))->name == "tr_4");
    CHECK(app->head().tracks.find(*model::Id::parse("tr_5"))->notes == "copy of tr_1");
}

TEST_CASE_FIXTURE(AppRig,
                  "a plug-in state captured on a branch reaches main through a replayed merge") {
    run("track.add", R"({"name":"A"})");
    run("track.add", R"({"name":"B"})");
    run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.edge"})");
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    startInCallback(*app, backend);
    backend.run(1);
    app->tick();
    const model::Id fx = *model::Id::parse("fx_1");
    run("branch.create", R"({"name":"agent/claude/state"})");
    // A change only the plug-in knows about (a preset loaded in its editor).
    auto* instance = app->instanceOf(fx);
    REQUIRE(instance);
    changeAndSay(*instance, 9);
    app->tick();
    const std::vector<std::uint8_t> live{0, 0, 0, 9};
    const auto captured = app->versions().head("agent/claude/state")->fx.find(fx)->state;
    REQUIRE(captured);
    run("branch.switch", R"({"name":"main"})");
    run("track.set", R"({"track":"tr_2","mute":true})");  // main moved: the merge replays
    auto merged = run("branch.merge", R"({"from":"agent/claude/state"})");
    CHECK_FALSE(merged["fast_forward"].asBool());
    const auto* onMain = app->head().fx.find(fx);
    REQUIRE(onMain);
    CHECK(onMain->state == captured);
    if (onMain->state) CHECK(app->head().blobs.at(*onMain->state)->data == live);
    app->stopEngine();
}

TEST_CASE_FIXTURE(AppRig, "a UI gesture is one undo step: edits with the same gesture coalesce") {
    app->attachCommands(d);
    const std::string track = run("track.add", R"({"name": "Bass"})")["track"].asString();
    const auto versions = [&] { return run("history.list")["versions"].asArray().size(); };
    const std::size_t before = versions();
    cmd::Origin drag{cmd::Origin::Type::Ui, "gui", "", "fader:" + track + ":1"};
    for (double db : {-1.0, -2.5, -4.0, -6.0}) {
        auto args = json::Value::object({{"track", track}, {"volume_db", db}});
        run("track.set", std::move(args), drag);
    }
    CHECK(versions() == before + 1);  // four edits, one step
    CHECK(app->head().tracks.find(*model::Id::parse(track))->volumeDb == doctest::Approx(-6.0));
    // A new gesture is a new step; another origin's same key does not merge.
    drag.gesture = "fader:" + track + ":2";
    run("track.set", R"({"track": ")" + track + R"(", "volume_db": -3})", drag);
    CHECK(versions() == before + 2);
    cmd::Origin other{cmd::Origin::Type::Mcp, "agent", "", drag.gesture};
    run("track.set", R"({"track": ")" + track + R"(", "volume_db": -9})", other);
    CHECK(versions() == before + 3);
    // Undo removes the whole gesture.
    run("history.undo");
    run("history.undo");
    run("history.undo");
    CHECK(app->head().tracks.find(*model::Id::parse(track))->volumeDb == doctest::Approx(0.0));
}

TEST_CASE_FIXTURE(AppRig, "undo and redo reload the running plan and emit object version events") {
    run("track.add");
    run("fx.add", R"({"track":"tr_1","plugin":"Test Gain"})");
    DummyBackend backend({});
    REQUIRE(app->startEngine(backend, {}, {.anticipative = false}));
    CHECK(app->engine()->outputLatency() == 0);
    run("fx.param.set", R"({"fx":"fx_1","values":{"latency":"short"}})");
    const auto latency = app->engine()->outputLatency();
    REQUIRE(latency > 0);
    app->takeEvents();
    run("history.undo");
    CHECK(app->engine()->outputLatency() == 0);
    run("history.redo");
    CHECK(app->engine()->outputLatency() == latency);
    int changes = 0;
    for (const auto& [topic, payload] : app->takeEvents()) {
        if (topic != "session.changed") continue;
        REQUIRE(payload.isObject());
        CHECK(*payload.find("branch") == "main");
        CHECK(payload.find("version")->isInt());
        ++changes;
    }
    CHECK(changes == 2);
    app->stopEngine();
}
