// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <string>
#include <vector>

#include "app_rig.h"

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
