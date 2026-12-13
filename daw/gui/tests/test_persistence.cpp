// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <string>
#include <system_error>
#include "supple/base/files.h"
#include "supple/json/parse.h"
#include "test_support.h"
#include "ui_persistence.h"
using namespace supple;

namespace {
// A fresh folder for one test, removed when it goes.
struct Scratch {
    std::filesystem::path dir;
    explicit Scratch(const std::string& stem)
        : dir(std::filesystem::temp_directory_path() /
              ("supple-ui-" + stem + "-" + std::to_string(testProcessId()))) {
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
    }
    ~Scratch() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};
}  // namespace

TEST_CASE("UI sidecar lookup errors leave the file protected without throwing") {
    const auto dir = std::filesystem::temp_directory_path() /
                     ("supple-ui-lookup-" + std::to_string(testProcessId()));
    std::filesystem::create_directories(dir);
    // A sidecar name can exceed the filesystem's component limit even when
    // the project name fits (250 bytes plus .json is 255; .ui.json is 258).
    const auto project = dir / (std::string(250, 'x') + ".json");
    std::error_code ec;
    (void)std::filesystem::exists(gui::UiPersistence::fileFor(project), ec);
#ifdef _WIN32
    // Windows reports an overlong name as missing rather than failing the lookup.
    if (!ec) {
        MESSAGE("skipped: Windows reports an overlong name as missing");
        std::filesystem::remove_all(dir);
        return;
    }
#endif
    REQUIRE(ec);
    {
        gui::UiPersistence p;
        CHECK_NOTHROW(p.tick(project));
        CHECK_FALSE(p.nextDeadline());
        CHECK(p.flush(project));  // protected, so no write is attempted
    }
    std::filesystem::remove_all(dir);
}

TEST_CASE("UI state is saved beside the project and restored when it is opened") {
    const auto dir = std::filesystem::temp_directory_path() /
                     ("supple-ui-state-" + std::to_string(testProcessId()));
    std::filesystem::create_directories(dir);
    const auto project = dir / "song.json";
    double zoom = 40;
    bool panel = false;
    auto make = [&](gui::UiPersistence& p) {
        p.add(
            "view",
            [&] {
                json::Value v = json::Value::object();
                v["zoom"] = zoom;
                return v;
            },
            [&](const json::Value& v) { zoom = v.find("zoom")->asDouble(); });
        p.add(
            "panels",
            [&] {
                json::Value v = json::Value::object();
                v["agent"] = panel;
                return v;
            },
            [&](const json::Value& v) { panel = v.find("agent")->asBool(); });
    };
    {
        gui::UiPersistence p;
        make(p);
        p.tick(project);  // nothing on disk yet
        zoom = 160;
        panel = true;
        REQUIRE(p.flush(project));
        CHECK(std::filesystem::exists(dir / "song.ui.json"));
        p.tick({});  // an unsaved project writes nothing
    }
    zoom = 1;
    panel = false;
    {
        gui::UiPersistence p;
        make(p);
        p.tick(project);  // opening the project restores its UI state
        CHECK(zoom == 160);
        CHECK(panel);
    }
    std::filesystem::remove_all(dir);
}

TEST_CASE("UI state written in the background never overtakes a later flush") {
    const auto dir = std::filesystem::temp_directory_path() /
                     ("supple-ui-async-" + std::to_string(testProcessId()));
    std::filesystem::create_directories(dir);
    const auto project = dir / "song.json";
    double zoom = 40;
    {
        gui::UiPersistence p;
        p.add(
            "view",
            [&] {
                json::Value v = json::Value::object();
                v["zoom"] = zoom;
                return v;
            },
            [&](const json::Value& v) { zoom = v.find("zoom")->asDouble(); });
        p.tick(project);
        zoom = 80;
        // Run the armed deadline explicitly: no wall-clock pass/fail decision.
        REQUIRE(p.nextDeadline());
        p.tick(project, 0, *p.nextDeadline());
        zoom = 120;
        REQUIRE(p.flush(project));  // after the pending write: the newest state wins
    }
    auto bytes = readFile(dir / "song.ui.json");
    REQUIRE(bytes);
    const auto doc = json::parse(std::string(bytes->begin(), bytes->end()));
    REQUIRE(doc);
    CHECK(doc->find("view")->find("zoom")->asDouble() == 120);
    std::filesystem::remove_all(dir);
}

TEST_CASE("UI sidecar compares once after input and wakes main after writing") {
    using Clock = std::chrono::steady_clock;
    const auto now = Clock::time_point(std::chrono::seconds(10));
    const auto dir = std::filesystem::temp_directory_path() /
                     ("supple-ui-deadline-" + std::to_string(testProcessId()));
    std::filesystem::create_directories(dir);
    const auto project = dir / "song.json";
    std::mutex mutex;
    std::condition_variable completed;
    bool written = false;
    int value = 0;
    {
        gui::UiPersistence p([&] {
            std::lock_guard lock(mutex);
            written = true;
            completed.notify_one();
        });
        p.add("value", [&] { return json::Value(value); }, [](const json::Value&) {});
        p.tick(project, 0, now);
        REQUIRE(p.nextDeadline());
        CHECK(*p.nextDeadline() == now + std::chrono::seconds(1));
        p.arm(now + std::chrono::milliseconds(500));
        CHECK(*p.nextDeadline() == now + std::chrono::seconds(1));
        value = 1;
        p.tick(project, 0, now + std::chrono::milliseconds(999));
        CHECK_FALSE(std::filesystem::exists(gui::UiPersistence::fileFor(project)));
        p.tick(project, 0, *p.nextDeadline());
        CHECK_FALSE(p.nextDeadline());
        {
            std::unique_lock lock(mutex);
            completed.wait(lock, [&] { return written; });
        }
        p.tick(project, 0, now + std::chrono::hours(1));
        CHECK_FALSE(p.nextDeadline());
        p.arm(now + std::chrono::seconds(2));
        p.tick(project, 0, *p.nextDeadline());  // unchanged bytes: no new deadline
        CHECK_FALSE(p.nextDeadline());
    }
    std::filesystem::remove_all(dir);
}

TEST_CASE("audit3: missing sidecar restores defaults") {
    const Scratch scratch("missing");
    const auto& dir = scratch.dir;
    const auto first = dir / "first.json", second = dir / "second.json";
    int value = 1;
    gui::UiPersistence persistence;
    persistence.add(
        "value", [&] { return json::Value(value); },
        [&](const auto& v) { value = static_cast<int>(v.asInt()); });
    persistence.tick(first);
    value = 123;
    REQUIRE(persistence.flush(first));
    persistence.tick(second);
    CHECK(value == 1);
    REQUIRE(persistence.flush(second));
    auto bytes = readFile(gui::UiPersistence::fileFor(second));
    REQUIRE(bytes);
    const auto doc = json::parse(std::string(bytes->begin(), bytes->end()));
    REQUIRE(doc);
    CHECK(doc->find("value")->asInt() == 1);
}

TEST_CASE(
    "audit3: sidecars flush before replacement, reset missing sections and preserve Save As") {
    const Scratch scratch("replace");
    const auto& dir = scratch.dir;
    const auto one = dir / "one.json", two = dir / "two.json", copy = dir / "copy.json";
    int zoom = 40, panel = 0;
    gui::UiPersistence p;
    p.add(
        "zoom", [&] { return json::Value(zoom); },
        [&](const auto& v) { zoom = static_cast<int>(v.asInt()); });
    p.add(
        "panel", [&] { return json::Value(panel); },
        [&](const auto& v) { panel = static_cast<int>(v.asInt()); });
    p.tick(one, 1);
    zoom = 123;
    panel = 1;
    p.prepareProjectSwitch();  // still the old UI, before file-action callbacks clear it
    zoom = 99;
    panel = 9;
    REQUIRE(writeFileAtomic(gui::UiPersistence::fileFor(two),
                            R"({"schema":"supple.ui/1.0","zoom":80})"));
    p.tick(two, 2);
    CHECK(zoom == 80);
    CHECK(panel == 0);
    auto bytes = readFile(gui::UiPersistence::fileFor(one));
    REQUIRE(bytes);
    auto old = json::parse(std::string(bytes->begin(), bytes->end()));
    REQUIRE(old);
    CHECK((*old)["zoom"].asInt() == 123);
    CHECK((*old)["panel"].asInt() == 1);
    zoom = 160;
    panel = 1;
    REQUIRE(writeFileAtomic(gui::UiPersistence::fileFor(copy),
                            R"({"schema":"supple.ui/1.0","zoom":12,"panel":0})"));
    p.tick(copy, 2);
    CHECK(zoom == 160);
    CHECK(panel == 1);
    REQUIRE(p.flush(copy));
    p.tick(one, 3);
    CHECK(zoom == 123);
    CHECK(panel == 1);
    // Reopening the same pathname is also a replacement.
    REQUIRE(writeFileAtomic(gui::UiPersistence::fileFor(one),
                            R"({"schema":"supple.ui/1.0","zoom":65})"));
    p.prepareProjectSwitch();  // updates the old sidecar first
    REQUIRE(writeFileAtomic(gui::UiPersistence::fileFor(one),
                            R"({"schema":"supple.ui/1.0","zoom":65})"));
    p.tick(one, 4);
    CHECK(zoom == 65);
    CHECK(panel == 0);
}

TEST_CASE("audit3: unsupported sidecar major resets defaults and stays byte-identical") {
    const Scratch scratch("future");
    const auto& dir = scratch.dir;
    const auto project = dir / "future.json";
    const std::string future = R"({"schema":"supple.ui/2.0","zoom":777})";
    REQUIRE(writeFileAtomic(gui::UiPersistence::fileFor(project), future));
    int zoom = 40;
    gui::UiPersistence p;
    p.add(
        "zoom", [&] { return json::Value(zoom); },
        [&](const auto& v) { zoom = static_cast<int>(v.asInt()); });
    zoom = 123;
    p.tick(project, 1);
    CHECK(zoom == 40);
    zoom = 160;
    REQUIRE(p.flush(project));
    p.prepareProjectSwitch();
    p.tick(dir / "next.json", 2);
    auto bytes = readFile(gui::UiPersistence::fileFor(project));
    REQUIRE(bytes);
    CHECK(std::string(bytes->begin(), bytes->end()) == future);
}
