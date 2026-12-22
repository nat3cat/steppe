// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The launcher's Capture: arming, ending, committing, and the takes that are
// kept.
#include <doctest/doctest.h>

#include <cmath>
#include <string>
#include <vector>

#include "arrange/clip_clipboard.h"
#include "arrange/launch_capture.h"
#include "arrange/launch_views.h"
#include "gui_fixture.h"
#include "image_checks.h"
#include "launcher_fixture.h"
#include "settings/audio_device.h"
#include "shell/app_actions.h"
#include "supple/audio/audio_file.h"
#include "supple/gui/window.h"
#include "supple/json/parse.h"
#include "supple/json/write.h"
#include "supple/peaks/peaks.h"
#include "supple/product.h"
#include "supple/time/timeline.h"
#include "supple/ui/forms.h"
#include "supple/ui/root.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/text_field.h"
#include "supple/views/arrange.h"
#include "ui_driver.h"

using namespace supple;
using namespace supple::gui::test::launcher;

TEST_CASE("launcher: Capture arms while lit; a stop commits the performance, one undo step") {
    LauncherFixture f;
    f.song();
    views::LauncherHeader& header = f.view->launcherHeader();
    gui::CaptureControl capture(*f.app, *f.dispatcher);
    std::vector<Error> refused;
    capture.onError = [&](const Error& e) { refused.push_back(e); };
    // The header's toggle asks the app; the app's state lights it.
    std::vector<bool> asked;
    views::LauncherCallbacks callbacks = f.view->launcherCallbacks();
    callbacks.capture = [&](bool on) { asked.push_back(on); };
    f.view->setLauncherCallbacks(callbacks);
    f.click(centre(header.captureRect()));
    CHECK(asked == std::vector<bool>{true});
    CHECK_FALSE(header.stats.captureLit);
    f.view->setCaptureArmed(true);
    f.sync();
    CHECK(header.stats.captureLit);
    f.click(centre(header.captureRect()));
    CHECK(asked == std::vector<bool>{true, false});
    f.view->setCaptureArmed(false);
    // Without an engine: refused, dark.
    const Status cold = capture.set(true);
    REQUIRE_FALSE(cold);
    CHECK(cold.error().code == "engine.stopped");
    CHECK_FALSE(capture.armed());
    // Armed, Kit A launched (the transport starts), then a stop: committed.
    f.exec("engine.start", R"({"backend":"dummy"})");
    REQUIRE(capture.set(true));
    CHECK(capture.armed());
    CHECK(f.app->launchCapturing());
    const model::Id drums = *model::Id::parse("tr_1");
    // Until the engine hears it, and a beat after, as the app's loop sees it.
    f.hear("cl_1", "tr_1", "Kit A", [&] { capture.service(); });
    CHECK(f.app->head().items.empty());
    const std::uint64_t before = f.app->head().version;
    // A stop ends the capture on the main thread (the transport relocates):
    // the next pass commits it.
    f.exec("transport.stop", "{}");
    f.app->tick();
    capture.service();
    CHECK(refused.empty());
    CHECK(f.laidOn("tr_1"));
    CHECK(f.app->head().version == before + 1);  // one undo step
    // Committed while stopped: the tracks return to the arrangement where
    // playing starts, so play plays the take, not Kit A again.
    using Plays = engine::TrackLaunch::Plays;
    auto drumsNow = [&] {
        for (const auto& t : f.app->launchState())
            if (t.track == drums) return t;
        return engine::TrackLaunch{};
    };
    {
        const auto now = drumsNow();
        CHECK((now.plays == Plays::Arrangement ||
               (now.queued &&
                now.queued->request.action == engine::LaunchLogEntry::Action::Arrangement)));
    }
    // Still lit, and armed for the next take.
    CHECK(capture.armed());
    CHECK(f.app->launchCapturing());
    // Off with nothing played since: nothing more is written.
    REQUIRE(capture.set(false));
    CHECK_FALSE(capture.armed());
    CHECK_FALSE(f.app->launchCapturing());
    CHECK(f.app->head().version == before + 1);
    f.exec("engine.stop", "{}");
    CHECK(f.errors.empty());
}

TEST_CASE("launcher: a take kept across Restart audio is committed by the pane") {
    // A restart of the audio engine while Capture is lit keeps the take
    // (EngineApp); the pane's next pass commits it, as a stop would have,
    // though the new engine has no capture of its own.
    LauncherFixture f;
    f.song();
    gui::CaptureControl capture(*f.app, *f.dispatcher);
    std::vector<Error> refused;
    capture.onError = [&](const Error& e) { refused.push_back(e); };
    f.exec("engine.start", R"({"backend":"dummy"})");
    REQUIRE(capture.set(true));
    const auto service = [&] { capture.service(); };
    f.hear("cl_1", "tr_1", "Kit A", service);
    CHECK(f.app->head().items.empty());
    const std::uint64_t before = f.app->head().version;
    // Restart audio: the engine stops (the take is kept, and said) and starts.
    f.exec("engine.stop", "{}");
    CHECK(f.app->captures().uncommitted());
    REQUIRE(f.app->captures().keptWarning());
    CHECK(f.app->captures().keptWarning()->find("was running when the engine stopped") !=
          std::string::npos);
    f.exec("engine.start", R"({"backend":"dummy"})");
    capture.service();
    CHECK(refused.empty());
    CHECK(f.app->head().version == before + 1);  // the kept take, one undo step
    // Nothing arms by itself after an engine stop.
    CHECK_FALSE(capture.armed());
    CHECK_FALSE(f.app->launchCapturing());
    CHECK(f.laidOn("tr_1"));
    CHECK_FALSE(f.app->captures().uncommitted());
    // Not written twice: a later pass finds it committed.
    capture.service();
    CHECK(f.app->head().version == before + 1);
    // Undone, the commit is declined: another restart keeps the take, and
    // the pane's pass (which commits a capture it finds gone) does not
    // write it again; it arms a new capture, as a click would.
    f.exec("history.undo", "{}");
    CHECK(f.app->captures().current()->commit == engine::CaptureCommit::Undone);
    f.exec("engine.stop", "{}");
    f.exec("engine.start", R"({"backend":"dummy"})");
    REQUIRE(f.app->captures().current());
    CHECK(f.app->captures().current()->kept);
    capture.service();
    REQUIRE(capture.set(true));
    CHECK(capture.armed());
    CHECK(f.app->launchCapturing());
    CHECK(refused.empty());
    CHECK(f.app->head().version == before);
    f.exec("engine.stop", "{}");
    CHECK(f.errors.empty());
}

namespace {

// Capture armed by the pane, Kit A launched and a beat of it heard, as the
// app's loop sees it (the shell's pass: service).
void captureKitA(LauncherFixture& f, gui::CaptureControl& capture) {
    REQUIRE(capture.set(true));
    f.hear("cl_1", "tr_1", "Kit A", [&] { capture.service(); });
}

}  // namespace

TEST_CASE("launcher: Stop audio, then Start: the pane commits the kept take and arms nothing") {
    // The engine stops while Capture is lit; the app keeps the take. The pane's
    // next pass, with no engine, commits it (one undo step) and says so in its
    // own words; after Start nothing is armed, so the next Play replaces
    // nothing.
    LauncherFixture f;
    f.song();
    gui::CaptureControl capture(*f.app, *f.dispatcher);
    std::vector<Error> refused;
    std::vector<std::string> said;
    capture.onError = [&](const Error& e) { refused.push_back(e); };
    capture.onNotice = [&](const std::string& n) { said.push_back(n); };
    f.exec("engine.start", R"({"backend":"dummy"})");
    captureKitA(f, capture);
    const std::uint64_t before = f.app->head().version;
    f.exec("engine.stop", "{}");
    REQUIRE(f.app->captures().uncommitted());
    capture.service();
    CHECK(refused.empty());
    CHECK(f.app->head().version == before + 1);
    CHECK(f.laidOn("tr_1"));
    CHECK_FALSE(f.app->captures().uncommitted());
    CHECK_FALSE(capture.armed());
    CHECK_FALSE(capture.lit());
    CHECK(capture.keptLine().empty());
    REQUIRE(said.size() == 1);
    INFO(said[0]);
    CHECK(said[0].rfind("The engine stopped during the capture: its take (bar", 0) == 0);
    CHECK(said[0].find(", 1 launch) is committed.") != std::string::npos);
    CHECK(said[0].find("launch.commit") == std::string::npos);  // no command names
    f.exec("engine.start", R"({"backend":"dummy"})");
    capture.service();
    CHECK_FALSE(capture.armed());
    CHECK_FALSE(f.app->launchCapturing());
    CHECK(f.app->head().version == before + 1);
    f.exec("engine.stop", "{}");
    CHECK(f.errors.empty());
}

TEST_CASE(
    "launcher: Restart audio in the audio dialog: the pane says what the stop kept, committed") {
    // The dialog's stop discards engine.stop's warning; the pane says it
    // instead, in its own words, from the app's view of the take.
    LauncherFixture f;
    f.song();
    gui::CaptureControl capture(*f.app, *f.dispatcher);
    std::vector<std::string> said;
    capture.onNotice = [&](const std::string& n) { said.push_back(n); };
    gui::AudioDeviceSettings settings;
    settings.backend = "dummy";
    gui::AudioDeviceDialog audio(*f.root, *f.commands, settings, {});
    REQUIRE(audio.start());
    captureKitA(f, capture);
    const std::uint64_t before = f.app->head().version;
    REQUIRE(audio.restart());
    capture.service();
    CHECK(f.app->head().version == before + 1);
    CHECK_FALSE(capture.armed());
    REQUIRE(said.size() == 1);
    CHECK(said[0].rfind("The engine stopped during the capture: its take (", 0) == 0);
    f.exec("engine.stop", "{}");
    CHECK(f.errors.empty());
}

TEST_CASE("launcher: a device restart while capturing commits the take; nothing arms after it") {
    LauncherFixture f;
    f.song();
    gui::CaptureControl capture(*f.app, *f.dispatcher);
    std::vector<Error> refused;
    std::vector<std::string> said;
    capture.onError = [&](const Error& e) { refused.push_back(e); };
    capture.onNotice = [&](const std::string& n) { said.push_back(n); };
    engine::DummyBackend backend({.mode = engine::DummyBackend::Mode::Thread, .paced = true});
    gui::test::EngineStop stop{*f.app};
    REQUIRE(f.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256}, {}));
    captureKitA(f, capture);
    const std::uint64_t before = f.app->head().version;
    backend.requestRestart("the device went away");
    f.app->tick();  // stops the engine, keeping the take (endedBy Device)
    REQUIRE(f.app->captures().current());
    CHECK(f.app->captures().current()->endedBy == engine::CaptureEnd::Device);
    for (int pass = 0; pass < 3; ++pass) {  // the restart's own passes too
        capture.service();
        f.app->tick();
    }
    CHECK(refused.empty());
    CHECK(f.app->head().version == before + 1);
    CHECK(f.laidOn("tr_1"));
    CHECK_FALSE(f.app->captures().uncommitted());
    CHECK_FALSE(capture.armed());
    CHECK_FALSE(f.app->launchCapturing());
    REQUIRE(said.size() == 1);
    CHECK(said[0].rfind("The audio device restarted during the capture: its take (", 0) == 0);
    CHECK(f.errors.empty());
}

namespace {

// Kit A launched at bar 2 and Drums back to the arrangement at bar 3, a capture
// switched on 128 frames after that switch, inside its crossfade, by the pane
// or by an agent (launch.capture). The capture lists what the crossfade fades
// from (Kit A) and the return, at its frame 0: nothing to lay down. With
// `launched`, Kit A is launched again inside it (bar 4): one launch to write.
// The manual backend plays frame by frame (in-callback), so where it begins
// never depends on the machine's timing; the engine then stops, ending it.
void captureFromCrossfade(LauncherFixture& f, gui::CaptureControl& capture, bool byPane,
                          bool launched) {
    engine::DummyBackend backend({.mode = engine::DummyBackend::Mode::Manual});
    constexpr std::uint32_t block = 128;
    REQUIRE(f.app->startEngine(backend, {.sampleRate = 48000, .blockSize = block},
                               {.anticipative = false, .workers = 0}));
    gui::test::EngineStop stop{*f.app};
    std::int64_t cycles = 0;
    const auto until = [&](std::int64_t frame) {
        if (const std::int64_t n = frame / block - cycles; n > 0) {
            backend.run(n);
            cycles += n;
        }
        f.app->tick();
        capture.service();
    };
    REQUIRE(f.app->transport().play());
    until(20 * block);
    CHECK(f.exec("launch.clip", R"({"clip":"cl_1"})")["beat"].asDouble() == 4);  // bar 2
    until(96000 + 4000);
    const json::Value back = f.exec("launch.arrangement", R"({"track":"tr_1"})");
    REQUIRE(back.find("beat"));
    CHECK(back.find("beat")->asDouble() == 8);  // bar 3
    until(192000 + block);
    if (byPane)
        REQUIRE(capture.set(true));
    else
        f.exec("launch.capture", R"({"on":true})");
    if (launched) CHECK(f.exec("launch.clip", R"({"clip":"cl_1"})")["beat"].asDouble() == 12);
    until(launched ? 288000 + 48000 : 192000 + 48000);
    const auto view = f.app->captures().current();
    REQUIRE(view);
    // The crossfade's entries are there: the pane's old count saw them.
    std::size_t clips = 0;
    for (const auto& e : view->capture.launches)
        clips += e.action == engine::LaunchLogEntry::Action::Clip;
    INFO("launches: " << view->capture.launches.size() << ", clips " << clips);
    REQUIRE(clips == (launched ? 2u : 1u));
    REQUIRE(view->capture.launches.size() >= (launched ? 3u : 2u));
    f.exec("engine.stop", "{}");  // ends it at the heard position, kept
}

}  // namespace

TEST_CASE(
    "launcher: a capture holding only a return's crossfade is no kept take and no commit, by "
    "the pane or an agent") {
    for (const bool byPane : {true, false}) {
        INFO((byPane ? "armed by the pane" : "an agent's launch.capture"));
        LauncherFixture f;
        f.song();
        gui::CaptureControl capture(*f.app, *f.dispatcher);
        std::vector<Error> refused;
        std::vector<std::string> said;
        capture.onError = [&](const Error& e) { refused.push_back(e); };
        capture.onNotice = [&](const std::string& n) { said.push_back(n); };
        captureFromCrossfade(f, capture, byPane, false);
        const std::uint64_t before = f.app->head().version;
        REQUIRE(f.app->captures().current());
        CHECK_FALSE(f.app->captures().current()->holdsPerformance);
        CHECK(f.app->captures().current()->held == 0);
        CHECK_FALSE(f.app->captures().uncommitted());
        for (int pass = 0; pass < 2; ++pass) capture.service();
        // Nothing said committed, nothing written; no kept take for the
        // cell, the question before another project, or what it would lose.
        CHECK(said.empty());
        CHECK(refused.empty());
        CHECK(f.app->head().version == before);
        CHECK_FALSE(capture.kept());
        CHECK(capture.keptLine().empty());
        CHECK(capture.takeKey().empty());
        CHECK(capture.lostLine(true).empty());
        CHECK_FALSE(capture.lit());
        CHECK(f.errors.empty());
    }
}

TEST_CASE("launcher: a capture with one launch beside a crossfade's entries says 1 launch") {
    for (const bool byPane : {true, false}) {
        INFO((byPane ? "armed by the pane" : "an agent's launch.capture"));
        LauncherFixture f;
        f.song();
        gui::CaptureControl capture(*f.app, *f.dispatcher);
        std::vector<Error> refused;
        std::vector<std::string> said;
        capture.onError = [&](const Error& e) { refused.push_back(e); };
        capture.onNotice = [&](const std::string& n) { said.push_back(n); };
        captureFromCrossfade(f, capture, byPane, true);
        const std::uint64_t before = f.app->head().version;
        REQUIRE(f.app->captures().current());
        CHECK(f.app->captures().current()->held == 1);
        CHECK(f.app->captures().uncommitted());
        if (byPane) {
            // The pane armed it: its next pass commits it and says so.
            capture.service();
            CHECK(refused.empty());
            CHECK(f.app->head().version == before + 1);
            REQUIRE(said.size() == 1);
            INFO(said[0]);
            CHECK(said[0].rfind("The engine stopped during the capture: its take (bar", 0) == 0);
            CHECK(said[0].find(", 1 launch) is committed.") != std::string::npos);
        } else {
            // An agent's: kept, shown in the cell, counted as the app does.
            CHECK(capture.kept());
            const std::string line = capture.keptLine();
            INFO(line);
            CHECK(line.rfind("A take is kept, not committed: bar", 0) == 0);
            CHECK(line.find(", 1 launch.") != std::string::npos);
            CHECK_FALSE(capture.takeKey().empty());
            CHECK(said.empty());
            CHECK(f.app->head().version == before);
        }
        CHECK(f.errors.empty());
    }
}

TEST_CASE(
    "launcher: a refused take kept across Stop audio shows kept; a click commits it, then arms") {
    // The refused take outlives the engine. The cell shows it kept, with the
    // refusal in the pane's words; a click while still locked is refused and
    // never arms over it (the next Play would replace it); unlocked, a click
    // commits the kept take, not the new engine's empty capture.
    LauncherFixture f;
    f.song();
    f.exec("item.add",
           R"({"track":"tr_1","bar":1,"notation":"voice d; 1: C2:w | C2:w | C2:w | C2:w | )"
           R"(C2:w | C2:w | C2:w | C2:w"})");
    const std::string item = f.app->head().items.begin()->id.str();
    auto lock = [&](bool on) {
        f.exec("item.set",
               R"({"item":")" + item + R"(","locked":)" + (on ? "true" : "false") + "}");
    };
    lock(true);
    gui::CaptureControl capture(*f.app, *f.dispatcher);
    std::vector<Error> refused;
    capture.onError = [&](const Error& e) { refused.push_back(e); };
    f.exec("engine.start", R"({"backend":"dummy"})");
    captureKitA(f, capture);
    const std::uint64_t locked = f.app->head().version;
    f.exec("engine.stop", "{}");
    capture.service();
    REQUIRE(refused.size() == 1);
    CHECK(refused[0].code == "item.locked");
    CHECK(refused[0].path.ends_with("/performance/launches/0"));  // the launch it met
    CHECK_FALSE(capture.armed());
    CHECK(capture.kept());
    const std::string line = capture.keptLine();
    INFO(line);
    CHECK(line.rfind("A take is kept, not committed: bar", 0) == 0);
    // In the pane's words, from the refusal's code and the model.
    CHECK(line.find("Its commit was refused: the item at bar 1 on Drums is locked.") !=
          std::string::npos);
    CHECK(line.find("Click Capture to commit it.") != std::string::npos);
    CHECK(line.find("item.set") == std::string::npos);  // never the hint
    // The cell: dark, its dot in outline, the line its hint.
    f.view->setCaptureKept(line);
    f.sync();
    views::LauncherHeader& header = f.view->launcherHeader();
    CHECK(header.stats.captureKept);
    CHECK_FALSE(header.stats.captureLit);
    CHECK(header.hintAt(centre(header.captureRect())).name == line);
    // Refresh is not held by a kept take (the stop keeps it); it is while a
    // capture is armed or runs (CaptureControl::lit, the app's hook).
    {
        gui::AudioDeviceSettings settings;
        settings.backend = "dummy";
        gui::AudioDeviceDialog audio(*f.root, *f.commands, settings, {});
        audio.enumerate = [] {
            return Result<std::vector<engine::AudioDevice>>(std::vector<engine::AudioDevice>{});
        };
        audio.captureHeld = [&] { return capture.lit(); };
        REQUIRE(audio.start());  // Refresh restarts a running engine
        CHECK(audio.refreshBlocked().empty());
        REQUIRE(audio.rescan());
        CHECK(f.app->engine() != nullptr);
        capture.service();
        CHECK(capture.kept());  // still the app's, still refused
        CHECK(f.app->head().version == locked);
    }
    capture.service();
    CHECK(capture.kept());
    // Still locked: refused, nothing armed, the take still the app's.
    const Status again = capture.set(true);
    REQUIRE_FALSE(again);
    CHECK_FALSE(capture.armed());
    CHECK_FALSE(f.app->launchCapturing());
    CHECK(f.app->captures().uncommitted());
    CHECK(capture.keptLine().find("Click Capture again to drop it and arm.") != std::string::npos);
    lock(false);
    const std::uint64_t unlocked = f.app->head().version;
    REQUIRE(capture.set(true));
    CHECK(f.app->head().version == unlocked + 1);
    CHECK(f.app->head().version > locked);
    CHECK_FALSE(f.app->captures().uncommitted());
    CHECK(capture.armed());
    CHECK(capture.keptLine().empty());
    CHECK(capture.lit());  // armed: Refresh would cut it short
    f.view->setCaptureKept(capture.keptLine());
    f.sync();
    CHECK_FALSE(header.stats.captureKept);
    f.exec("engine.stop", "{}");
    CHECK(f.errors.empty());
}

TEST_CASE("launcher: a kept take's refusal is worded from its code and path") {
    // The clip it played deleted after a refused commit (the app's kept
    // copy: the engine's own capture drops a removed clip's launches):
    // launch.commit at /performance/launches/N/clip, said from launch N.
    LauncherFixture f;
    f.song();
    f.exec("item.add",
           R"({"track":"tr_1","bar":1,"notation":"voice d; 1: C2:w | C2:w | C2:w | C2:w"})");
    const std::string item = f.app->head().items.begin()->id.str();
    f.exec("item.set", R"({"item":")" + item + R"(","locked":true})");
    gui::CaptureControl capture(*f.app, *f.dispatcher);
    std::vector<Error> refused;
    capture.onError = [&](const Error& e) { refused.push_back(e); };
    f.startPlayback();
    captureKitA(f, capture);
    // Kept by the app across Stop audio (its commit refused by the lock).
    f.exec("engine.stop", "{}");
    capture.service();
    REQUIRE(refused.size() == 1);
    REQUIRE(capture.kept());
    f.exec("clip.remove", R"({"clip":"cl_1"})");
    const Status again = capture.set(true);
    REQUIRE_FALSE(again);
    CHECK(again.error().code == "launch.commit");
    const std::string line = capture.keptLine();
    INFO(line);
    CHECK(line.find("Its commit was refused: a clip it played was deleted.") != std::string::npos);
    CHECK(line.find("cl_1") == std::string::npos);
    CHECK(f.errors.empty());
}

TEST_CASE("launcher: a refused take's words name the launch its refusal met") {
    // The refusal's /performance/launches/N names the launch's track (only its
    // locked items count) and, for a clip's loop window, the launch's clip on
    // its track.
    LauncherFixture f;
    f.song();
    gui::CaptureControl capture(*f.app, *f.dispatcher);
    std::vector<Error> refused;
    capture.onError = [&](const Error& e) { refused.push_back(e); };
    const auto lockOn = [&](const char* track, const char* notation) {
        const std::size_t had = f.app->head().items.size();
        f.exec("item.add", std::string(R"({"track":")") + track + R"(","bar":1,"notation":")" +
                               notation + R"("})");
        REQUIRE(f.app->head().items.size() == had + 1);
        std::string id;
        for (const auto& e : f.app->head().items)
            if (e.value->track == *model::Id::parse(track) && !e.value->locked) id = e.id.str();
        f.exec("item.set", R"({"item":")" + id + R"(","locked":true})");
    };
    std::string line;
    const auto refuse = [&](const char* code) {
        f.exec("engine.stop", "{}");
        capture.service();
        REQUIRE(refused.size() == 1);
        CHECK(refused[0].code == code);
        CHECK(refused[0].path.ends_with("/performance/launches/0"));
        REQUIRE(capture.kept());
        line = capture.keptLine();
    };
    f.startPlayback();
    SUBCASE("two locked items on the launch's track") {
        lockOn("tr_1", "voice d; 1: C2:w");
        f.exec("item.add", R"({"track":"tr_1","bar":2,"notation":"voice d; 1: C2:w | C2:w"})");
        for (const auto& e : f.app->head().items)
            if (!e.value->locked)
                f.exec("item.set", R"({"item":")" + e.id.str() + R"(","locked":true})");
        captureKitA(f, capture);
        // Into bar 2: both items under the take, in Kit A's way.
        REQUIRE(f.runUntil([&] { return f.playingBeat() >= 6; }, 6, "bar 2",
                           [&] { capture.service(); }));
        refuse("item.locked");
        INFO(line);
        CHECK(line.find("Its commit was refused: a locked item on Drums is in the way.") !=
              std::string::npos);
    }
    SUBCASE("a locked item on another launched track is not counted") {
        // Bass follows the arrangement until Root lands, past its item: the
        // item is under the take but not in the way, and Drums' one is named.
        lockOn("tr_1", "voice d; 1: C2:w | C2:w | C2:w | C2:w");
        lockOn("tr_2", "voice b; 1: C2:w | C2:w");
        captureKitA(f, capture);
        const auto service = [&] { capture.service(); };
        REQUIRE(f.runUntil([&] { return f.playingBeat() >= 8; }, 8, "past Bass's item", service));
        const double rootAt = f.exec("launch.clip", R"({"clip":"cl_3"})")["beat"].asDouble();
        CHECK(rootAt >= 8);
        REQUIRE(f.runUntil([&] { return f.playingBeat() >= rootAt + 1; }, rootAt, "Root heard",
                           service));
        refuse("item.locked");
        INFO(line);
        CHECK(line.find("Its commit was refused: the item at bar 1 on Drums is locked.") !=
              std::string::npos);
    }
    SUBCASE("a clip's loop window names the clip on its track") {
        captureKitA(f, capture);
        f.exec("clip.set", R"({"clip":"cl_1","length":8,"loop":{"on":true,"start":1,"length":2}})");
        refuse("clip.unsupported");
        INFO(line);
        CHECK(line.find("Its commit was refused: Kit A on Drums loops only part of its content, "
                        "which an item cannot.") != std::string::npos);
    }
    CHECK(f.errors.empty());
}

TEST_CASE("launcher: a take whose commit was undone is declined: a click arms over it") {
    // Q1 (co-director): the undone take is not committed again, not shown
    // kept; a click arms, and the take stays the app's (redo restores it)
    // until the new capture hears a frame, which the status line says once.
    LauncherFixture f;
    f.song();
    gui::CaptureControl capture(*f.app, *f.dispatcher);
    std::vector<Error> refused;
    std::vector<std::string> said;
    capture.onError = [&](const Error& e) { refused.push_back(e); };
    capture.onNotice = [&](const std::string& n) { said.push_back(n); };
    f.startPlayback();
    captureKitA(f, capture);
    REQUIRE(capture.set(false));  // ends it on the quantize boundary
    const auto service = [&] { capture.service(); };
    REQUIRE(
        f.runUntil([&] { return !capture.lit(); }, f.playingBeat() + 4, "the end heard", service));
    f.exec("transport.stop", "{}");
    REQUIRE(f.laidOn("tr_1"));
    f.exec("history.undo", "{}");
    REQUIRE(f.app->captures().current());
    CHECK(f.app->captures().current()->commit == engine::CaptureCommit::Undone);
    capture.service();
    CHECK(capture.keptLine().empty());
    CHECK_FALSE(capture.kept());
    const std::uint64_t undone = f.app->head().version;
    said.clear();
    REQUIRE(capture.set(true));
    CHECK(capture.armed());
    CHECK(f.app->head().version == undone);    // not committed again
    CHECK(f.app->captures().current()->kept);  // the declined take, until a frame
    CHECK(said.empty());
    f.exec("transport.play", "{}");
    // The beat bound is the transport's, wherever the stop left it.
    REQUIRE(f.runUntil([&] { return !f.app->captures().current()->kept; }, 1e6,
                       "the new capture heard", service));
    capture.service();
    REQUIRE(said.size() == 1);
    CHECK(said[0] == "The earlier capture was replaced by this one.");
    CHECK(f.app->head().version == undone);
    REQUIRE(capture.set(false));
    f.exec("engine.stop", "{}");
    CHECK(refused.empty());
    CHECK(f.errors.empty());
}

TEST_CASE("launcher: Capture turned off while playing ends on the next bar, then commits") {
    // Off while playing ends the capture on the project's launch
    // quantize boundary, as a launch made then would land; the commit follows
    // once the engine has heard it, and nothing is armed after it.
    LauncherFixture f;
    f.song();
    gui::CaptureControl capture(*f.app, *f.dispatcher);
    std::vector<Error> refused;
    capture.onError = [&](const Error& e) { refused.push_back(e); };
    f.startPlayback();
    REQUIRE(capture.set(true));
    const auto service = [&] { capture.service(); };
    const double at = f.hear("cl_1", "tr_1", "Kit A", service);
    const std::uint64_t before = f.app->head().version;
    REQUIRE(capture.set(false));
    const auto pending = f.app->engine()->launchCapture();
    REQUIRE(pending);
    REQUIRE(pending->endsBeat);
    const double ends = *pending->endsBeat;
    CHECK(ends > at + 1);
    CHECK(std::fmod(ends, 4.0) == 0.0);  // a bar line (4/4)
    // Still capturing, lit, and nothing written until the boundary is heard.
    CHECK(capture.ending());
    CHECK_FALSE(capture.armed());
    CHECK(capture.lit());
    CHECK(f.app->head().version == before);
    REQUIRE(
        f.runUntil([&] { return !f.app->launchCapturing(); }, ends, "the capture's end", service));
    capture.service();
    CHECK(refused.empty());
    CHECK_FALSE(capture.ending());
    CHECK_FALSE(capture.armed());
    CHECK_FALSE(f.app->launchCapturing());
    CHECK(f.app->head().version == before + 1);  // one undo step
    CHECK(f.laidOn("tr_1"));
    // It ended on that boundary exactly.
    const auto done = f.app->engine()->launchCapture();
    REQUIRE(done);
    const model::Session s = f.app->head();
    const double rate = f.app->engine()->config().sampleRate;
    CHECK(done->startSample + done->frames == time::samplesAt(s.timeMap->secondsAt(ends), rate));
    f.exec("engine.stop", "{}");
    CHECK(f.errors.empty());
}

TEST_CASE("launcher: the ending Capture cell is dashed; a second click ends it at once") {
    // Turned off while playing, the cell stays lit and is outlined dashed, as a
    // queued cell, until the boundary is heard. A second click before then ends
    // the capture at once and commits it, short of the boundary: an impatient
    // click means stop.
    LauncherFixture f;
    f.song();
    views::LauncherHeader& header = f.view->launcherHeader();
    gui::CaptureControl capture(*f.app, *f.dispatcher);
    std::vector<Error> refused;
    capture.onError = [&](const Error& e) { refused.push_back(e); };
    views::LauncherCallbacks callbacks = f.view->launcherCallbacks();
    callbacks.capture = [&](bool on) { REQUIRE(capture.set(on)); };
    f.view->setLauncherCallbacks(callbacks);
    auto show = [&] {  // as the shell does once a pass
        capture.service();
        f.view->setCaptureArmed(capture.lit());
        f.view->setCaptureEnding(capture.ending());
        f.sync();
    };
    f.startPlayback();
    f.click(centre(header.captureRect()));  // armed
    show();
    CHECK(capture.armed());
    CHECK(header.stats.captureLit);
    CHECK_FALSE(header.stats.captureEnding);
    f.hear("cl_1", "tr_1", "Kit A", show);
    const std::uint64_t before = f.app->head().version;
    f.click(centre(header.captureRect()));  // off: ending on the next bar
    show();
    const auto pending = f.app->engine()->launchCapture();
    REQUIRE(pending);
    REQUIRE(pending->endsBeat);
    const double ends = *pending->endsBeat;
    CHECK(capture.ending());
    CHECK(header.stats.captureLit);
    CHECK(header.stats.captureEnding);
    CHECK(f.app->head().version == before);
    gui::test::snapshot(*f.root, "launcher-capture-ending.png");
    f.click(centre(header.captureRect()));  // again: ends now
    show();
    CHECK(refused.empty());
    CHECK_FALSE(capture.ending());
    CHECK_FALSE(capture.armed());
    CHECK_FALSE(f.app->launchCapturing());
    CHECK_FALSE(header.stats.captureLit);
    CHECK_FALSE(header.stats.captureEnding);
    CHECK(f.app->head().version == before + 1);  // committed, one undo step
    const auto done = f.app->engine()->launchCapture();
    REQUIRE(done);
    CHECK_FALSE(done->endsBeat);
    const model::Session s = f.app->head();
    const double rate = f.app->engine()->config().sampleRate;
    CHECK(done->startSample + done->frames < time::samplesAt(s.timeMap->secondsAt(ends), rate));
    f.exec("engine.stop", "{}");
    CHECK(f.errors.empty());
}

TEST_CASE("launcher: an agent's quantized capture end dashes the cell; a click ends it at once") {
    // The cell shows the engine's pending end, not only the toggle's own. An
    // agent ends its capture on the next beat while the project quantizes to
    // the bar: the cell is dashed, and a click ends the capture at once and
    // commits it, rather than moving the end to the project's bar.
    LauncherFixture f;
    f.song();
    views::LauncherHeader& header = f.view->launcherHeader();
    gui::CaptureControl capture(*f.app, *f.dispatcher);
    std::vector<Error> refused;
    capture.onError = [&](const Error& e) { refused.push_back(e); };
    views::LauncherCallbacks callbacks = f.view->launcherCallbacks();
    callbacks.capture = [&](bool on) { REQUIRE(capture.set(on)); };
    f.view->setLauncherCallbacks(callbacks);
    auto show = [&] {  // as the shell does once a pass
        capture.service();
        f.view->setCaptureArmed(capture.lit());
        f.view->setCaptureEnding(capture.ending());
        f.sync();
    };
    REQUIRE(f.app->head().project->launchQuantize == model::LaunchQuantize::Bar);
    f.startPlayback();
    f.exec("launch.capture", R"({"on":true})");
    show();
    CHECK_FALSE(capture.armed());
    CHECK(header.stats.captureLit);
    CHECK_FALSE(header.stats.captureEnding);
    f.hear("cl_1", "tr_1", "Kit A", show, 0.25);
    const std::uint64_t before = f.app->head().version;
    const double ends =
        f.exec("launch.capture", R"({"on":false,"quantize":"beat"})")["ends_at"].asDouble();
    show();
    CHECK(capture.ending());
    CHECK(header.stats.captureLit);
    CHECK(header.stats.captureEnding);
    f.click(centre(header.captureRect()));  // ends now, not on the project's bar
    show();
    CHECK(refused.empty());
    CHECK_FALSE(capture.ending());
    CHECK_FALSE(f.app->launchCapturing());
    CHECK_FALSE(header.stats.captureLit);
    CHECK_FALSE(header.stats.captureEnding);
    CHECK(f.app->head().version == before + 1);  // committed, one undo step
    const auto done = f.app->engine()->launchCapture();
    REQUIRE(done);
    CHECK_FALSE(done->endsBeat);
    const model::Session s = f.app->head();
    const double rate = f.app->engine()->config().sampleRate;
    CHECK(done->startSample + done->frames < time::samplesAt(s.timeMap->secondsAt(ends), rate));
    f.exec("engine.stop", "{}");
    CHECK(f.errors.empty());
}

TEST_CASE("launcher: a Capture commit says which clips it copied under another key") {
    // The commit's mismatches in the status line, as a lay's.
    LauncherFixture f;
    f.song();
    f.exec("key.set", R"({"at": 0, "tonic": "C", "scale": "minor"})");
    f.exec("clip.set", R"({"clip":"cl_3","context":"1: key D minor ~:w"})");
    gui::CaptureControl capture(*f.app, *f.dispatcher);
    std::vector<Error> refused;
    std::vector<std::string> notices;
    capture.onError = [&](const Error& e) { refused.push_back(e); };
    capture.onNotice = [&](const std::string& n) { notices.push_back(n); };
    f.startPlayback();
    REQUIRE(capture.set(true));
    // Root (Bass), written in D minor, launched under C minor.
    const auto service = [&] { capture.service(); };
    f.hear("cl_3", "tr_2", "Root", service);
    f.exec("transport.stop", "{}");
    f.app->tick();
    capture.service();
    CHECK(refused.empty());
    REQUIRE(notices.size() == 1);
    CHECK(notices[0] ==
          "Committed: Root is laid as written: its key D minor differs from C minor at bar 1");
    // Kit A, with no key, commits with nothing to say.
    f.hear("cl_1", "tr_1", "Kit A", service);
    REQUIRE(capture.set(false));
    CHECK(notices.size() == 1);
    f.exec("engine.stop", "{}");
    CHECK(f.errors.empty());
}

TEST_CASE("launcher: a refused capture commit keeps the performance; a click commits it") {
    LauncherFixture f;
    f.song();
    // A locked arrangement item on Drums, under the whole capture: the commit
    // that clears it is refused (item.locked).
    f.exec(
        "item.add",
        R"({"track":"tr_1","bar":1,"notation":"voice d; 1: C2:w | C2:w | C2:w | C2:w | )"
        R"(C2:w | C2:w | C2:w | C2:w | C2:w | C2:w | C2:w | C2:w | C2:w | C2:w | C2:w | C2:w"})");
    REQUIRE(f.app->head().items.size() == 1);
    const std::string item = f.app->head().items.begin()->id.str();
    auto lock = [&](bool on) {
        f.exec("item.set",
               R"({"item":")" + item + R"(","locked":)" + (on ? "true" : "false") + "}");
    };
    lock(true);
    gui::CaptureControl capture(*f.app, *f.dispatcher);
    std::vector<Error> refused;
    capture.onError = [&](const Error& e) { refused.push_back(e); };
    f.startPlayback();
    const model::Id drums = *model::Id::parse("tr_1");
    // Kit A launched and heard, then a stop. The bounds only keep a broken
    // build from hanging.
    auto perform = [&](const std::string& take) {
        const auto service = [&] { capture.service(); };
        f.hear("cl_1", "tr_1", take + ": Kit A", service);
        // The stop ends the capture on the main thread; the next pass commits.
        f.exec("transport.stop", "{}");
        f.app->tick();
        capture.service();
    };
    auto heldFrames = [&] {
        const auto held = f.app->engine()->launchCapture();
        return held && !held->launches.empty() ? held->frames : 0;
    };
    REQUIRE(capture.set(true));
    const std::uint64_t armedAt = f.app->head().version;
    perform("the first take");
    // Refused: nothing written, the toggle dark, the performance kept.
    REQUIRE(refused.size() == 1);
    CHECK(refused[0].code == "item.locked");
    CHECK(refused[0].message.find("the performance is kept") != std::string::npos);
    CHECK(f.app->head().version == armedAt);
    CHECK_FALSE(capture.armed());
    CHECK(capture.kept());
    CHECK_FALSE(f.app->launchCapturing());
    CHECK(heldFrames() > 0);
    // A click while it is still locked: refused again, still kept, dark.
    const Status again = capture.set(true);
    REQUIRE_FALSE(again);
    CHECK(again.error().code == "item.locked");
    CHECK(again.error().message.find("click Capture again to drop it") != std::string::npos);
    CHECK_FALSE(capture.armed());
    CHECK(capture.kept());
    CHECK(heldFrames() > 0);
    // Unlocked, a click commits it in one undo step, then arms the next.
    lock(false);
    const std::uint64_t unlocked = f.app->head().version;
    REQUIRE(capture.set(true));
    CHECK(f.app->head().version == unlocked + 1);
    CHECK_FALSE(capture.kept());
    CHECK(capture.armed());
    CHECK(f.app->launchCapturing());
    bool laid = false;
    for (const auto& e : f.app->head().items)
        laid = laid || (e.value->track == drums && e.id.str() != item);
    CHECK(laid);
    // Refused at stop and at the click after it, a third click drops it and
    // arms: nothing is written.
    for (const auto& e : f.app->head().items)
        if (e.value->track == drums)
            f.exec("item.set", R"({"item":")" + e.id.str() + R"(","locked":true})");
    perform("the second take");
    REQUIRE(refused.size() == 2);
    CHECK_FALSE(capture.armed());
    const std::uint64_t locked = f.app->head().version;
    REQUIRE_FALSE(capture.set(true));
    REQUIRE(capture.set(true));
    CHECK_FALSE(capture.kept());
    CHECK(capture.armed());
    CHECK(f.app->head().version == locked);
    // Dropped: the app keeps no copy of it either (ADR-0097, a capture kept).
    CHECK_FALSE(f.app->captures().uncommitted());
    REQUIRE(capture.set(false));
    CHECK(f.app->head().version == locked);
    f.exec("engine.stop", "{}");
    CHECK(f.errors.empty());
}

TEST_CASE("launcher: a locked item under a fade-out's tail counts in a refused take's words") {
    // The commit clears under an audio clip's fade-out still sounding at the
    // take's end, past endBeat. A locked item there is the one in the way; a
    // locked item earlier on the track, where it still followed the
    // arrangement, must not be named instead.
    LauncherFixture f;
    f.song();
    REQUIRE(f.app->head().timeMap->secondsAt(4) == doctest::Approx(2));  // 120 bpm, 4/4
    // Twelve beats a pass, the last eight fading out.
    const std::string pad = addAudioClip(f, "tr_1", "sc_3", [&] {
        audio::AudioData tone;
        tone.sampleRate = 48000;
        tone.channels.assign(1, std::vector<float>(6 * 48000, 0.3f));
        const auto path = f.dir / "pad.wav";
        REQUIRE(audio::writeWav(path, tone));
        return path.string();
    }());
    f.exec("clip.set", R"({"clip":")" + pad + R"(","fade_out":4})");
    gui::CaptureControl capture(*f.app, *f.dispatcher);
    std::vector<Error> refused;
    capture.onError = [&](const Error& e) { refused.push_back(e); };
    f.startPlayback();
    const auto service = [&] { capture.service(); };
    // The take starts with Root on Bass; Drums follows the arrangement.
    REQUIRE(capture.set(true));
    const double b0 = f.exec("launch.clip", R"({"clip":"cl_3"})")["beat"].asDouble();
    REQUIRE(f.runUntil([&] { return f.playingBeat() >= b0 + 1; }, b0, "Root heard", service));
    SUBCASE("the pad alone") {}
    SUBCASE("Kit A, then the pad: the run's last launch has the tail") {
        // The refusal names Kit A, the run's first launch; the tail is the
        // pad's.
        const double kit = f.exec("launch.clip", R"({"clip":"cl_1"})")["beat"].asDouble();
        REQUIRE(kit >= b0 + 4);
        REQUIRE(
            f.runUntil([&] { return f.playingBeat() >= kit + 1; }, kit, "Kit A heard", service));
    }
    const double b1 = f.exec("launch.clip", R"({"clip":")" + pad + R"("})")["beat"].asDouble();
    REQUIRE(b1 >= b0 + 4);
    const auto lockAt = [&](double beat) {
        auto add =
            json::Value::object({{"track", "tr_1"}, {"bar", static_cast<int>(beat / 4) + 1}});
        add["notation"] = "voice d; 1: C2:w";
        f.exec("item.add", *json::write(add));
        for (const auto& e : f.app->head().items)
            if (!e.value->locked)
                f.exec("item.set", R"({"item":")" + e.id.str() + R"(","locked":true})");
    };
    lockAt(b0);      // under the take, before the pad: not in the way
    lockAt(b1 + 8);  // past the take's end, under the pad's fade-out
    // Stopped six beats into the pad's pass: inside its fade-out.
    REQUIRE(
        f.runUntil([&] { return f.playingBeat() >= b1 + 6; }, b1 + 6, "into the fade", service));
    f.exec("engine.stop", "{}");
    capture.service();
    REQUIRE(refused.size() == 1);
    CHECK(refused[0].code == "item.locked");
    CHECK(refused[0].path.ends_with("/performance/launches/1"));  // Drums' first launch
    REQUIRE(f.app->captures().current());
    REQUIRE(f.app->captures().current()->endBeat < b1 + 8);  // the tail's item is past the take
    const std::string line = capture.keptLine();
    INFO(line);
    CHECK(line.find("Its commit was refused: a locked item on Drums is in the way.") !=
          std::string::npos);
    CHECK(f.errors.empty());
}

TEST_CASE("launcher: a take with audio played time-stretched says so as it is committed") {
    // ADR-0097, revision 2026-11-29 (Gap 3b): under a pitch-keeping playrate
    // the take runs over a launched audio clip, and its commit says, in the
    // pane's words, that the audio on that track will not sound exactly the
    // same (launch.commit's `stretched`). With the pitch moving it does not.
    for (const bool pitch : {true, false}) {
        INFO("pitch kept " << pitch);
        LauncherFixture f;
        f.song();
        const std::string pad = addAudioClip(f, "tr_3", "sc_3", writeTone(f, "pad.wav", 0.3f));
        f.exec("transport.playrate.set",
               std::string(R"({"rate":0.75,"preserve_pitch":)") + (pitch ? "true" : "false") + "}");
        gui::CaptureControl capture(*f.app, *f.dispatcher);
        std::vector<Error> refused;
        std::vector<std::string> said;
        capture.onError = [&](const Error& e) { refused.push_back(e); };
        capture.onNotice = [&](const std::string& n) { said.push_back(n); };
        f.startPlayback();
        REQUIRE(capture.set(true));
        const double at = f.exec("launch.clip", R"({"clip":")" + pad + R"("})")["beat"].asDouble();
        const auto service = [&] { capture.service(); };
        REQUIRE(
            f.runUntil([&] { return f.playingBeat() >= at + 1; }, at, "the pad heard", service));
        f.exec("engine.stop", "{}");
        capture.service();  // commits the kept take
        CHECK(refused.empty());
        REQUIRE(said.size() == 1);
        INFO(said[0]);
        const bool says =
            said[0].find(
                "The audio on Keys was time-stretched as it played, so the committed take "
                "will not sound exactly the same there.") != std::string::npos;
        CHECK(says == pitch);
        CHECK(said[0].find("launch.commit") == std::string::npos);  // no command names
        CHECK(f.errors.empty());
    }
}
