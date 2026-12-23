// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The clip launcher in the arrange view with an engine and the stock plug-ins,
// and what its tests share.
#pragma once
#include <doctest/doctest.h>

#include <chrono>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "arrange/clip_clipboard.h"
#include "arrange/launch_capture.h"
#include "arrange/launch_views.h"
#include "gui_fixture.h"
#include "image_checks.h"
#include "settings/audio_device.h"
#include "shell/app_actions.h"
#include "supple/audio/audio_file.h"
#include "supple/gui/window.h"
#include "supple/json/parse.h"
#include "supple/json/write.h"
#include "supple/peaks/peaks.h"
#include "supple/product.h"
#include "supple/ui/forms.h"
#include "supple/ui/root.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/widgets.h"
#include "supple/views/arrange.h"
#include "test_support.h"
#include "ui_driver.h"

namespace supple::gui::test::launcher {

using gui::test::kUser;

struct LauncherFixture : gui::test::OffscreenWindow, gui::test::TestEngine, gui::test::UiDriver {
    std::filesystem::path dir;
    std::unique_ptr<peaks::PeakService> peaks;
    std::unique_ptr<ui::Root> root;
    views::ArrangeView* view = nullptr;
    std::vector<std::string> ran;
    std::vector<json::Value> sent;  // each command's arguments, as sent
    std::vector<Error> errors;
    std::vector<std::string> notices;  // the status line's notes (onNotice)
    std::vector<model::Id> opened, removed, takeFx;
    gui::RefusalWatch refusals;  // as the shell keeps them, each pass

    LauncherFixture() {
        dir = std::filesystem::temp_directory_path() /
              ("supple-launcher-test-" + std::to_string(testProcessId()));
        std::filesystem::create_directories(dir);
        REQUIRE(openWindow("launcher-test", 1100, 600));
        engine::AppOptions options;
        options.workdir = dir;
        options.pluginPath = {std::filesystem::path(SUPPLE_SESSION_CLAP_DIR),
                              std::filesystem::path(SUPPLE_CLAP_DIR) / "Script Player.clap"};
        startEngine(std::move(options), gui::test::Attach::Yes);
        peaks = std::make_unique<peaks::PeakService>(dir / "cache", [](std::function<void()>) {});
        root = std::make_unique<ui::Root>(*window, fonts, ui::Theme::dark());
        auto arrange = std::make_unique<views::ArrangeView>(
            *peaks, [](const model::MediaSource& s) { return std::filesystem::path(s.path); });
        view = arrange.get();
        root->setContent(std::move(arrange));
        view->setLauncherCallbacks(
            {[this](const std::string& command, json::Value args) {
                 ran.push_back(command);
                 sent.push_back(args);
                 return dispatcher->execute({command, std::move(args), kUser});
             },
             [this](const Error& error) { errors.push_back(error); },
             [this](model::Id clip) { opened.push_back(clip); },
             [this](const std::vector<model::Id>& clips) { removed = clips; },
             {},
             [this](model::Id take) { takeFx.push_back(take); },
             [this](const std::string& notice) { notices.push_back(notice); }});
        sync();
    }
    ~LauncherFixture() {
        root.reset();
        peaks.reset();
        dispatcher.reset();
        app.reset();
        std::filesystem::remove_all(dir);
    }
    void sync() {
        view->show(app->head());
        refusals.update(*app, *view);
        root->frame(false);
    }
    json::Value exec(const std::string& command, std::string_view args) {
        json::Value result = TestEngine::exec(command, args);
        sync();
        return result;
    }
    void startPlayback() {
        startManualPlayback();
        sync();
    }
    // The song beat the transport is at while it plays, else -1.
    double playingBeat() {
        const auto t = app->transport().state();
        return t && t->playing ? t->beat : -1;
    }
    // Runs the app's main-loop service (EngineApp::tick, which services the
    // engine: a launch's ack reaches the launch log there, so launchState()
    // can report it heard), then `pass`, until `done`. The engine decides: a
    // launch placed at `beat` is heard before the transport has played a
    // further bar, so that fails it. The wall-clock bound only stops an
    // engine that does not run at all. A failure prints launch.state and the
    // transport, as the engine reports them.
    bool runUntil(const std::function<bool()>& done, double beat, const std::string& what,
                  const std::function<void()>& pass = {}) {
        const auto start = std::chrono::steady_clock::now();
        std::string why;
        for (;;) {
            app->tick();
            if (pass) pass();
            if (done()) return true;
            if (const double at = playingBeat(); at > beat + 4) {  // a 4/4 bar past it
                why = "the transport reached beat " + std::to_string(at) + " without it";
                break;
            }
            if (std::chrono::steady_clock::now() - start > std::chrono::minutes(2)) {
                why = "the engine did not reach a bar past beat " + std::to_string(beat) +
                      " in two minutes (a hang guard, not a timing check)";
                break;
            }
            if (manualBackend)
                advancePlayback();
            else
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        auto state = dispatcher->execute({"launch.state", json::Value::object(), kUser});
        auto transport = dispatcher->execute({"transport.get", json::Value::object(), kUser});
        MESSAGE(
            what << ": " << why << "\n  launch.state "
                 << (state ? json::writeCompact(*state) : state.error().toString())
                 << "\n  transport "
                 << (transport ? json::writeCompact(*transport) : transport.error().toString()));
        return false;
    }
    // Whether the engine plays a clip on `track` (its launch state).
    bool playsClip(const char* track) {
        const model::Id id = *model::Id::parse(track);
        for (const auto& t : app->launchState())
            if (t.track == id && t.plays == engine::TrackLaunch::Plays::Clip) return true;
        return false;
    }
    // Launches `clip` (`name`) on `track` and runs until the engine plays it,
    // then until the transport is `beats` past where it launched, `pass` each
    // time (as the shell's pass). Where it launched.
    double hear(const char* clip, const char* track, const std::string& name,
                const std::function<void()>& pass, double beats = 1) {
        const double at =
            exec("launch.clip", std::string(R"({"clip":")") + clip + R"("})")["beat"].asDouble();
        REQUIRE(runUntil([&] { return playsClip(track); }, at, name + " heard", pass));
        REQUIRE(runUntil([&] { return playingBeat() >= at + beats; }, at, "into " + name, pass));
        return at;
    }
    // Whether an arrangement item lies on `track`.
    bool laidOn(const char* track) {
        const model::Id id = *model::Id::parse(track);
        for (const auto& e : app->head().items)
            if (e.value->track == id) return true;
        return false;
    }
    ui::Root& handRoot() override { return *root; }
    void afterAction() override { sync(); }
    void snapshot(const char* name) { gui::test::snapshot(*root, name); }
    void golden(const char* name) { gui::test::golden(*root, name); }
    // A song with three channels, a buss, three scenes and clips in some cells.
    void song() {
        for (const char* name : {"Drums", "Bass", "Keys"})
            exec("track.add", std::string(R"({"type":"channel","name":")") + name + R"("})");
        exec("track.add", R"({"type":"buss","name":"Verb"})");
        for (const char* name : {"Intro", "Verse", "Chorus"})
            exec("scene.add", std::string(R"({"name":")") + name + R"("})");
        exec("clip.add",
             R"({"track":"tr_1","scene":"sc_1","notation":"voice d; 1: C2:q D2:q C2:q D2:q"})");
        exec("clip.add",
             R"({"track":"tr_1","scene":"sc_2","notation":"voice d; 1: C2:e C2:e D2:h."})");
        exec("clip.add", R"({"track":"tr_2","scene":"sc_2","notation":"voice b; 1: C2:h G1:h"})");
        exec("clip.set", R"({"clip":"cl_1","name":"Kit A"})");
        exec("clip.set", R"({"clip":"cl_2","name":"Kit B"})");
        exec("clip.set", R"({"clip":"cl_3","name":"Root"})");
    }
    std::size_t row(const char* track) {
        auto r = view->trackLayout().indexOf(*model::Id::parse(track));
        REQUIRE(r);
        return *r;
    }
};

inline ui::Point centre(const ui::Rect& r) { return {r.x + r.w / 2, r.y + r.h / 2}; }

// A mono file of one second at `level`, at the fixture's 48 kHz.
inline std::string writeTone(LauncherFixture& f, const char* name, float level) {
    audio::AudioData tone;
    tone.sampleRate = 48000;
    tone.channels.assign(1, std::vector<float>(48000, level));
    const auto path = f.dir / name;
    REQUIRE(audio::writeWav(path, tone));
    return path.string();
}

inline std::string addAudioClip(LauncherFixture& f, const char* track, const char* scene,
                                const std::string& file) {
    auto add = json::Value::object({{"track", track}, {"scene", scene}, {"audio_file", file}});
    return f.exec("clip.add", *json::write(add))["clip"].asString();
}

inline views::ArrangeView::Cell cell(const char* track, const char* scene) {
    return {*model::Id::parse(track), *model::Id::parse(scene)};
}

}  // namespace supple::gui::test::launcher
