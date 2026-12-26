// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Isolated plug-ins: where they run, and what the app says and does when one fails.
#include <doctest/doctest.h>
#include <supple/base/files.h>
#include <supple/diagnostics/frontend.h>
#include <supple/diagnostics/reports.h>
#include <supple/engine/app.h>
#include <supple/host/bridge.h>
#include <supple/host/instance.h>
#include <supple/model/project_file.h>
#include <supple/test/result.h>

#include <chrono>
#include <filesystem>
#include <thread>

#include "app_rig.h"

using namespace supple;
using namespace supple::engine;
using namespace engine_fixture;
namespace fs = std::filesystem;
using namespace app_test;

namespace {
// The plug-in bridge set before the app opens, for tests of isolated plug-ins.
struct BridgeSet {
    BridgeSet() { host::setBridgeExecutable(BRIDGE_PATH); }
};
struct BridgedRig : BridgeSet, AppRig {};
}  // namespace

TEST_CASE_FIXTURE(BridgedRig,
                  "the plug-in isolation preference places inherit plug-ins as they load") {
    // ADR-0081 commit 7: a third-party plug-in left on inherit runs where
    // the preference says; the project keeps inherit, fx.describe says where.
    CHECK(app->plugins().isolation() == model::Isolation::InProcess);  // as shipped
    CHECK_FALSE(app->setPluginIsolation(model::Isolation::Inherit));
    REQUIRE(app->setPluginIsolation(model::Isolation::SharedBridge));
    run("batch", R"({"steps": [
        {"command": "track.add", "args": {"name": "Lead"}, "as": "t"},
        {"command": "fx.add", "args": {"track": "${t.track}", "plugin": "com.suppleaudio.test.gain"}}]})");
    const model::Id fx = *model::Id::parse("fx_1");
    run("engine.start", R"({"backend": "dummy"})");
    host::Instance* instance = app->instanceOf(fx);
    REQUIRE(instance);
    CHECK(instance->isolated());
    auto described = run("fx.describe", R"({"fx": "fx_1"})");
    CHECK(described["isolation_effective"].asString() == "shared_bridge");
    CHECK(app->head().fx.find(fx)->isolation == model::Isolation::Inherit);
    // A new preference applies as plug-ins load: this one stays until then.
    REQUIRE(app->setPluginIsolation(model::Isolation::InProcess));
    CHECK(run("fx.describe", R"({"fx": "fx_1"})")["isolation_effective"].asString() ==
          "shared_bridge");
    run("fx.restart", R"({"fx": "fx_1"})");
    instance = app->instanceOf(fx);
    REQUIRE(instance);
    CHECK_FALSE(instance->isolated());
    CHECK(run("fx.describe", R"({"fx": "fx_1"})")["isolation_effective"].asString() ==
          "in_process");
    run("engine.stop", "{}");
    REQUIRE(app->save(root.path / "song.json"));
    auto saved = requireValue(model::parseProjectFile(*readTextFile(root.path / "song.json")));
    CHECK(saved.store.head()->fx.find(fx)->isolation == model::Isolation::Inherit);
}

TEST_CASE(
    "without a plug-in bridge, the isolation preference runs plug-ins in process, and says so") {
    struct Restore {
        ~Restore() { host::setBridgeExecutable(BRIDGE_PATH); }
    } restore;
    Root root;
    EngineRegistry registry;
    auto app = makeApp(root.path);
    REQUIRE(
        app->plugins().catalogue());  // a scan finds the bridge again: as when none is installed
    host::setBridgeExecutable({});
    cmd::Dispatcher d(registry, *app);
    auto call = [&](std::string command, std::string_view args) {
        return requireValue(d.execute({std::move(command), j(args), kTest}));
    };
    REQUIRE(app->setPluginIsolation(model::Isolation::Dedicated));
    call("batch", R"({"steps": [
        {"command": "track.add", "args": {"name": "Lead"}, "as": "t"},
        {"command": "fx.add", "args": {"track": "${t.track}", "plugin": "com.suppleaudio.test.gain"}}]})");
    call("engine.start", R"({"backend": "dummy"})");
    host::Instance* instance = app->instanceOf(*model::Id::parse("fx_1"));
    REQUIRE(instance);
    CHECK_FALSE(instance->isolated());
    CHECK(call("fx.describe", R"({"fx": "fx_1"})")["isolation_effective"].asString() ==
          "in_process");
    auto status = call("engine.status", "{}");
    bool said = false;
    for (std::size_t i = 0; i < status["warnings"].size(); ++i)
        said = said ||
               status["warnings"].at(i).asString().find("no plug-in bridge") != std::string::npos;
    CHECK(said);
    call("engine.stop", "{}");
}

TEST_CASE_FIXTURE(BridgedRig,
                  "an isolated plugin that crashes is reported and restarted over the bus") {
    run("batch", R"({"steps": [
        {"command": "track.add", "args": {"name": "Lead"}, "as": "t"},
        {"command": "fx.add", "args": {"track": "${t.track}", "plugin": "Test Sine"}},
        {"command": "fx.add", "args": {"track": "${t.track}", "plugin": "com.suppleaudio.test.crash"}, "as": "c"},
        {"command": "fx.set", "args": {"fx": "${c.fx}", "isolation": "dedicated"}},
        {"command": "item.add", "args": {"track": "${t.track}", "bar": 1, "notation": "voice lead; 1: C4:w"}}]})");
    const model::Id crashFx = *model::Id::parse("fx_2");
    run("engine.start", R"({"backend": "dummy"})");
    run("transport.play", "{}");
    host::Instance* crash = app->instanceOf(crashFx);
    REQUIRE(crash);
    CHECK(crash->isolated());
    REQUIRE(crash->setParam(1, 1.0));  // crash in its next process()
    // On the failure, not the clock: a loaded machine takes what it takes,
    // and a crash never seen is the test runner's timeout.
    while (!crash->failed()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    auto status = run("engine.status", "{}");
    REQUIRE(status["failed_fx"].size() == 1);
    CHECK(status["failed_fx"].at(0).asString() == "fx_2");
    REQUIRE(status["failed_errors"].size() == 1);
    const auto& failure = status["failed_errors"].at(0);
    CHECK(failure.find("fx")->asString() == "fx_2");
    CHECK(failure.find("error")->find("code")->asString() == "engine.bridge_failed");
    CHECK(failure.find("reason")->asString() == failure.find("error")->find("message")->asString());
    CHECK(status["running"].asBool());  // the engine plays on
    // Its description still answers, with the unreadable status as a problem.
    auto described = run("fx.describe", R"({"fx": "fx_2"})");
    CHECK_FALSE(described["status_available"].asBool());
    REQUIRE(described["problems"].size() == 1);
    CHECK(described["problems"].at(0).find("scope")->asString() == "host");
    bool reported = false;
    for (const auto& [topic, payload] : app->takeEvents())
        if (topic == "fx.failed") {
            reported = payload.find("fx")->asString() == "fx_2";
            REQUIRE(payload.find("error"));
            CHECK(payload.find("error")->find("code")->asString() == "engine.bridge_failed");
        }
    CHECK(reported);
    app->tick();
    for (const auto& event : app->takeEvents()) CHECK(event.first != "fx.failed");
    run("fx.restart", R"({"fx": "fx_2"})");
    CHECK(run("engine.status", "{}")["failed_fx"].size() == 0);
    host::Instance* again = app->instanceOf(crashFx);
    REQUIRE(again);
    CHECK(again != crash);
    CHECK_FALSE(again->failed());
    run("engine.stop", "{}");
}

// In a process that keeps crash reports, a bridge that dies of a signal or an exception leaves
// one, and the engine says which: the failed fx's entry in `failed_errors` carries its id, once
// the bridge's end was observed.
// AddressSanitizer and ThreadSanitizer end a faulting bridge with their own exit (after their
// report), not with the signal: the host rightly reads an exit, which names no report.
#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define SUPPLE_TEST_SANITIZER_EXITS 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define SUPPLE_TEST_SANITIZER_EXITS 1
#endif
#if !defined(SUPPLE_TEST_SANITIZER_EXITS)
TEST_CASE("a failed fx names the crash report its bridge's death left") {
    host::setBridgeExecutable(BRIDGE_PATH);
    Root root;
    // The test process keeps a run of its own from here on, as a program does. Its file is open
    // until the process ends, so its folder stays until then too: Windows deletes no open file.
    static const engine_fixture::ProcessTempDir kept("supple-engine-app-run-");
    const auto diagnosticsDir = kept.path / "diagnostics";
    REQUIRE(diagnostics::runFrontend(0, nullptr, diagnostics::Role::Fixture,
                                     [](int, char**) { return 0; }, {diagnosticsDir}) == 0);
    EngineRegistry registry;
    auto app = makeApp(root.path);
    cmd::Dispatcher d(registry, *app);
    auto call = [&](std::string command, std::string_view args) {
        return requireValue(d.execute({std::move(command), j(args), kTest}));
    };
    call("batch", R"({"steps": [
        {"command": "track.add", "args": {"name": "Lead"}, "as": "t"},
        {"command": "fx.add", "args": {"track": "${t.track}", "plugin": "Test Sine"}},
        {"command": "fx.add", "args": {"track": "${t.track}", "plugin": "com.suppleaudio.test.crash"}, "as": "c"},
        {"command": "fx.set", "args": {"fx": "${c.fx}", "isolation": "dedicated"}},
        {"command": "item.add", "args": {"track": "${t.track}", "bar": 1, "notation": "voice lead; 1: C4:w"}}]})");
    call("engine.start", R"({"backend": "dummy"})");
    call("transport.play", "{}");
    host::Instance* crash = app->instanceOf(*model::Id::parse("fx_2"));
    REQUIRE(crash);
    CHECK(call("engine.status", "{}")["failed_errors"].size() == 0);
    REQUIRE(crash->setParam(1, 4.0));  // a real fault in its next process()
    // The failure is seen first; its cause is told when the bridge's end has been observed, which
    // a later service of the failed instance does: when the dying process has written its report
    // is up to the machine. The limit only names a hang before the test runner's timeout does.
    const auto hung = std::chrono::steady_clock::now() + std::chrono::minutes(3);
    std::string incident;
    while (incident.empty()) {
        REQUIRE_MESSAGE(std::chrono::steady_clock::now() < hung,
                        "the bridge's end was never observed");
        app->tick();
        auto status = call("engine.status", "{}");
        if (status["failed_errors"].size() == 1)
            if (const auto* found = status["failed_errors"].at(0).find("incident"))
                incident = found->asString();
        if (incident.empty()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    REQUIRE(incident.size() == 32);
    CHECK(incident.find_first_not_of("0123456789abcdef") == std::string::npos);
    CHECK(crash->bridgeIncident() == incident);
    const auto listing = requireValue(diagnostics::listReports(diagnosticsDir));
    REQUIRE(listing.reports.size() == 1);
    CHECK(listing.reports[0].incident == incident);
    CHECK(listing.reports[0].kind == diagnostics::ReportKind::BridgeExit);
    call("engine.stop", "{}");
}
#endif

TEST_CASE_FIXTURE(BridgedRig,
                  "shared bridge crash reports both fx and both restart in one new process") {
    run("batch", R"({"steps": [
        {"command":"track.add","args":{"name":"Shared"},"as":"t"},
        {"command":"fx.add","args":{"track":"${t.track}","plugin":"Test Sine"}},
        {"command":"fx.add","args":{"track":"${t.track}","plugin":"com.suppleaudio.test.gain"},"as":"a"},
        {"command":"fx.set","args":{"fx":"${a.fx}","isolation":"shared_bridge"}},
        {"command":"fx.add","args":{"track":"${t.track}","plugin":"com.suppleaudio.test.crash"},"as":"b"},
        {"command":"fx.set","args":{"fx":"${b.fx}","isolation":"shared_bridge"}},
        {"command":"fx.add","args":{"track":"${t.track}","plugin":"com.suppleaudio.test.gain"},"as":"d"},
        {"command":"fx.set","args":{"fx":"${d.fx}","isolation":"dedicated"}},
        {"command":"item.add","args":{"track":"${t.track}","bar":1,"notation":"voice lead; 1: C4:w"}}]})");
    const auto firstId = *model::Id::parse("fx_2");
    const auto crashId = *model::Id::parse("fx_3");
    const auto dedicatedId = *model::Id::parse("fx_4");
    run("engine.start", R"({"backend":"dummy"})");
    run("transport.play", "{}");
    auto* first = app->instanceOf(firstId);
    auto* crash = app->instanceOf(crashId);
    auto* dedicated = app->instanceOf(dedicatedId);
    REQUIRE(first);
    REQUIRE(crash);
    REQUIRE(dedicated);
    const int oldPid = first->bridgePid();
    CHECK(oldPid > 0);
    CHECK(crash->bridgePid() == oldPid);
    CHECK(dedicated->bridgePid() != oldPid);
    REQUIRE(crash->setParam(1, 1.0));
    // On the failure, not the clock (as above).
    while (!crash->failed()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK(first->failed());
    CHECK_FALSE(dedicated->failed());
    auto status = run("engine.status", "{}");
    CHECK(status["running"].asBool());
    REQUIRE(status["failed_fx"].size() == 2);
    std::set<std::string> reported;
    for (const auto& [topic, payload] : app->takeEvents())
        if (topic == "fx.failed") reported.insert(payload.find("fx")->asString());
    CHECK((reported == std::set<std::string>{"fx_2", "fx_3"}));
    run("fx.restart", R"({"fx":"fx_2"})");
    run("fx.restart", R"({"fx":"fx_3"})");
    first = app->instanceOf(firstId);
    crash = app->instanceOf(crashId);
    REQUIRE(first);
    REQUIRE(crash);
    CHECK_FALSE(first->failed());
    CHECK_FALSE(crash->failed());
    CHECK(first->bridgePid() > 0);
    CHECK(first->bridgePid() == crash->bridgePid());
    CHECK(first->bridgePid() != oldPid);
    CHECK(dedicated->bridgePid() != first->bridgePid());
    CHECK(run("engine.status", "{}")["failed_fx"].size() == 0);
    run("engine.stop", "{}");
}
