// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The engine across what happens around it: another project, a changed device, a failed start.
#include <doctest/doctest.h>

#include <array>
#include <filesystem>
#include <string>
#include <vector>

#include "app_rig.h"

using namespace supple;
using namespace supple::engine;
using namespace app_test;

namespace {
struct HostRig : AppRig {
    DummyBackend backend{{.mode = DummyBackend::Mode::Manual}};
    HostRig() { app->setFixedClock(1'000'000); }
    ~HostRig() { app->stopEngine(); }

    void start() { REQUIRE(app->startEngine(backend, {}, {.anticipative = false})); }
    std::string saved(const std::string& name) {
        const auto file = (root.path / name).string();
        run("project.save", json::Value::object({{"path", file}}));
        return file;
    }
    std::vector<json::Value> events(std::string_view topic) {
        std::vector<json::Value> out;
        for (auto& [name, payload] : app->takeEvents())
            if (name == topic) out.push_back(std::move(payload));
        return out;
    }
};
}  // namespace

TEST_CASE_FIXTURE(HostRig, "a project opens on the running device, stopped at its start") {
    run("track.add", R"({"name":"Bass"})");
    const auto file = saved("a.json");
    start();
    run("transport.seek", R"({"seconds":3})");
    run("transport.loop", R"({"start_seconds":1,"end_seconds":2,"enabled":true})");
    run("transport.punch", R"({"start_seconds":1,"end_seconds":2,"enabled":true})");
    backend.run(4);
    run("project.open", json::Value::object({{"path", file}}));
    REQUIRE(app->engine());
    CHECK(app->backend() == &backend);
    CHECK(app->engine()->latestSession()->version == app->head().version);
    auto at = run("transport.get");
    CHECK(at["seconds"].asDouble() == 0);
    CHECK_FALSE(at["playing"].asBool());
    // The ranges belong to the project they were set in.
    CHECK_FALSE(app->transport().loop().enabled);
    CHECK(app->transport().loop().end == 0);
    CHECK_FALSE(app->transport().punch().enabled);
    CHECK(app->transport().punch().end == 0);
}

TEST_CASE_FIXTURE(HostRig,
                  "a project whose engine cannot start is open all the same, and says so") {
    run("track.add", R"({"name":"Bass"})");
    const auto file = saved("a.json");
    run("project.new");
    start();
    app->takeEvents();
    backend.failStarts(1);
    SUBCASE("opened") {
        auto opened = run("project.open", json::Value::object({{"path", file}}));
        REQUIRE(opened.find("warnings"));
        CHECK(json::writeCompact(opened["warnings"]).find("audio could not start") !=
              std::string::npos);
        CHECK(app->projectPath() == std::filesystem::path(file));
        CHECK(app->head().tracks.size() == 2);
        CHECK_FALSE(app->projectUnsaved());
    }
    SUBCASE("new") {
        run("project.new");
        CHECK(app->projectPath().empty());
    }
    CHECK_FALSE(app->engine());
    CHECK_FALSE(app->backend());
    bool reported = false, changed = false;
    for (const auto& [topic, payload] : app->takeEvents()) {
        changed = changed || topic == "session.changed";
        if (topic == "engine.error")
            reported =
                json::writeCompact(payload).find("audio could not start") != std::string::npos;
    }
    CHECK(reported);
    CHECK(changed);
    start();  // and the device can be started again
    CHECK(app->engineStatus().running);
}

TEST_CASE_FIXTURE(HostRig, "plug-in outputs one project dropped are not the next one's") {
    run("track.add", R"({"name":"Edge"})");
    run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.edge"})");
    start();
    // It emits 900 output events a block, more than the engine carries.
    REQUIRE(
        app->instanceOf({model::Kind::Fx, 1})->loadState(std::array<std::uint8_t, 4>{13, 0, 0, 0}));
    REQUIRE(app->transport().play());
    for (int i = 0; i < 4; ++i) {
        backend.run(2);
        app->tick();
    }
    REQUIRE(app->engineStatus().dropped > 0);
    run("project.new");
    REQUIRE(app->engine());
    CHECK(app->engineStatus().dropped == 0);
}

TEST_CASE_FIXTURE(HostRig, "a changed device is started again where the transport stood") {
    start();
    run("transport.seek", R"({"seconds":3})");
    backend.run(1);
    backend.requestRestart("the rate changed");
    app->takeEvents();
    app->tick();
    CHECK_FALSE(app->engine());
    CHECK(app->nextServiceDelayMs() == 0);
    const auto announced = events("engine.restarting");
    REQUIRE(announced.size() == 1);
    CHECK(announced[0].find("reason")->asString() == "the rate changed");

    SUBCASE("in the same project") {
        app->tick();
        REQUIRE(app->engine());
        CHECK(app->engine()->transport().seconds == doctest::Approx(3));
    }
    SUBCASE("at the start of a project opened meanwhile") {
        run("project.new");
        CHECK_FALSE(app->engine());
        app->tick();
        REQUIRE(app->engine());
        CHECK(app->engine()->transport().seconds == 0);
    }
    SUBCASE("unless it is stopped meanwhile") {
        app->stopEngine();
        app->tick();
        CHECK_FALSE(app->engine());
        CHECK_FALSE(app->nextServiceDelayMs());
    }
    CHECK(events("engine.error").empty());
}

TEST_CASE_FIXTURE(HostRig,
                  "a device that stays away is tried more and more seldom, then given up") {
    start();
    backend.requestRestart("the device went away");
    app->tick();
    backend.failStarts(1000);
    app->takeEvents();
    std::vector<std::uint64_t> waits;
    std::uint64_t now = 1'000'000;
    for (int i = 0; i < 20; ++i) {
        app->tick();
        const auto next = app->nextServiceDelayMs();
        if (!next) break;
        waits.push_back(*next);
        app->setFixedClock(now += *next);
    }
    CHECK(waits == std::vector<std::uint64_t>{250, 500, 1000, 2000, 4000, 4000, 4000, 4000, 4000,
                                              4000, 2250});
    CHECK(now == 1'030'000);
    const auto errors = events("engine.error");
    REQUIRE(errors.size() == 1);
    CHECK(errors[0].find("reason")->asString() == "the device went away");
    CHECK_FALSE(errors[0].find("error")->asString().empty());
    CHECK_FALSE(app->engine());
    backend.failStarts(0);
    start();
    CHECK(app->engineStatus().running);
}

TEST_CASE_FIXTURE(HostRig, "the count of published plans never repeats a value across engines") {
    std::uint64_t last = app->engineHost().plansPublished();
    for (int i = 0; i < 3; ++i) {
        start();
        CHECK(app->engineHost().plansPublished() > last);
        last = app->engineHost().plansPublished();
        app->stopEngine();
        CHECK(app->engineHost().plansPublished() > last);
        last = app->engineHost().plansPublished();
    }
}
