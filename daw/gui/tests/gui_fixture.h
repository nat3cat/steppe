// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The startup every GUI test fixture shares: a scratch folder, the offscreen
// window with the app's fonts, and an engine with its commands on a
// dispatcher. Fixtures derive from the parts they use and keep their own
// members after them, so these are destroyed last (the engine before the
// window), as when each fixture declared them first.
#pragma once
#include <doctest/doctest.h>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>

#include "offscreen.h"
#include "supple/gui/window.h"
#include "supple/json/config.h"
#include "test_support.h"

namespace supple::gui::test {

// A fresh folder for one fixture, <temp>/supple-<stem>-test-<pid>, emptied
// first, whose config/ is the test's settings home (testConfigHome).
inline std::filesystem::path freshConfigDir(const std::string& stem) {
    const auto dir = std::filesystem::temp_directory_path() /
                     ("supple-" + stem + "-test-" + std::to_string(testProcessId()));
    std::filesystem::remove_all(dir);
    testConfigHome(dir / "config");
    return dir;
}

// freshConfigDir(stem), made, for a test that needs no window; removed when
// it goes.
struct ScratchDir {
    std::filesystem::path path;
    explicit ScratchDir(const std::string& stem) : path(freshConfigDir(stem)) {
        std::filesystem::create_directories(path);
    }
    ~ScratchDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

// `doc` saved as a settings file and loaded again: what a T makes of it.
template <class T>
json::Loaded<T> reloaded(const json::Value& doc) {
    const auto file = std::filesystem::temp_directory_path() /
                      ("supple-reloaded-" + std::to_string(testProcessId())) / "settings.json";
    REQUIRE(json::saveConfig(file, doc));
    auto loaded = T::load(file);
    std::filesystem::remove_all(file.parent_path());
    return loaded;
}

// The platform, one window and the app's fonts.
struct OffscreenWindow {
    std::unique_ptr<Platform> platform;
    std::unique_ptr<Window> window;
    Fonts fonts;

    // Starts `driver`, opens a `width` x `height` window titled `title` (hidden
    // when offscreen) and loads the fonts, each step through offscreenStarted.
    // True when all three started; false when the fixture is to stop early
    // (the skip was reported, or the test has already failed).
    bool openWindow(const char* title, int width, int height,
                    Platform::Driver driver = Platform::Driver::Offscreen) {
        auto p = Platform::start(driver);
        if (!offscreenStarted(p)) return false;
        platform = std::move(*p);
        auto w =
            Window::open(*platform, {title, width, height, driver == Platform::Driver::Offscreen});
        if (!offscreenStarted(w)) return false;
        window = std::move(*w);
        auto f = loadFonts(window->vg(), SUPPLE_GUI_FONTS_DIR);
        if (!offscreenStarted(f)) return false;
        fonts = *f;
        return true;
    }
};

}  // namespace supple::gui::test

// The engine half, for the targets that link the engine (gui-ui.tests links
// only the platform and the UI toolkit).
#if __has_include("supple/engine/app.h")
#include <functional>
#include <map>
#include <utility>
#include <vector>
#include "shell/native_dialogs.h"
#include "shell/ui_commands.h"
#include "supple/cmd/bus.h"
#include "supple/engine/app.h"
#include "supple/engine/dummy_backend.h"
#include "supple/host/scan.h"
#include "supple/json/parse.h"
#include "supple/model/ids.h"

namespace supple::gui::test {

// A selection written and read as the ids' text ("tr_1"); what is no id is left out.
inline std::vector<model::Id> ids(const std::vector<std::string>& texts) {
    std::vector<model::Id> out;
    for (const std::string& text : texts)
        if (const auto id = model::Id::parse(text)) out.push_back(*id);
    return out;
}

inline std::vector<std::string> texts(const std::vector<model::Id>& ids) {
    std::vector<std::string> out;
    for (model::Id id : ids) out.push_back(id.str());
    return out;
}

// Gives `app` the catalogue of `path`, scanned once per test process and
// shared by every fixture that searches the same folders, as
// PluginLibrary::catalogue() would scan it (the stock folder's modules load in
// process: a scan per fixture loaded every one of them again).
inline void installScanned(engine::EngineApp& app, const std::vector<std::filesystem::path>& path) {
    struct Scan {
        std::vector<host::PluginInfo> list;
        host::ScanReport report;
    };
    static std::map<std::vector<std::filesystem::path>, Scan> scans;
    auto it = scans.find(path);
    if (it == scans.end()) {
        Scan scan;
        auto list = host::scan(path, host::ScanOptions{}, &scan.report);
        if (!list) return;  // the engine's own scan says why, when it is asked
        scan.list = std::move(*list);
        it = scans.emplace(path, std::move(scan)).first;
    }
    app.plugins().install(it->second.list, it->second.report);
}

// Stops the engine a test started on a backend of its own before that
// backend goes, on a failed check's early exit too.
struct EngineStop {
    engine::EngineApp& app;
    ~EngineStop() { app.stopEngine(); }
};

// Whether the engine's scripts reach the fixture's dispatcher
// (EngineApp::attachCommands), as the app's do.
enum class Attach : bool { No, Yes };

inline const cmd::Origin kUser = cmd::Origin::gui();

struct TestEngine {
    std::unique_ptr<engine::DummyBackend> manualBackend;  // outlives the app
    std::unique_ptr<engine::EngineApp> app;
    cmd::Registry registry = engine::engineCommands();
    std::unique_ptr<cmd::Dispatcher> dispatcher;
    gui::Notices notices;  // unset: what a window says goes nowhere
    std::unique_ptr<gui::UiCommands> commands;
    // Work for a later pass of the app; a test that wants to hold it back
    // sets its own. A dialog's stand-in is dialogs.onShow.
    gui::NativeDialogs::Post post = [](auto work) { work(); };
    gui::NativeDialogs dialogs{nullptr, [this](auto work) { post(std::move(work)); }, notices};

    // Capture tests can drive the device as fast as the renderer fills it.
    void startManualPlayback() {
        manualBackend = std::make_unique<engine::DummyBackend>(engine::DummyBackend::Options{});
        REQUIRE(app->startEngine(*manualBackend, {.sampleRate = 48000, .blockSize = 256},
                                 {.workers = 0}));
    }
    void advancePlayback() {
        REQUIRE(app->engine()->awaitRendered(8 * 256));
        manualBackend->run(8);
    }

    // Creates the engine from `options` and registers its commands, then
    // `extra`'s (the GUI's, for fixtures that use them), before the
    // dispatcher is made.
    // It finds the plug-ins of options.pluginPath alone: never those installed on the machine
    // that runs the test.
    void startEngine(engine::AppOptions options, Attach attach,
                     const std::function<void(cmd::Registry&)>& extra = {}) {
        const auto pluginPath = options.pluginPath;
        auto a = engine::EngineApp::create(std::move(options));
        REQUIRE(a);
        app = std::move(*a);
        installScanned(*app, pluginPath);
        if (extra) extra(registry);
        dispatcher = std::make_unique<cmd::Dispatcher>(registry, *app);
        commands = std::make_unique<gui::UiCommands>(*app, *dispatcher, notices);
        if (attach == Attach::Yes) app->attachCommands(*dispatcher);
    }

    // Runs a command as the user would; it must succeed. Its result. `args` is
    // JSON text.
    json::Value exec(const std::string& command, std::string_view args = "{}") {
        auto r = dispatcher->execute({command, json::parse(args).value(), kUser});
        INFO(command << ": " << (r ? std::string() : r.error().toString()));
        REQUIRE(r);
        return *r;
    }
    // The undo history's length: one edit, one step.
    std::size_t steps() { return exec("history.list")["versions"].size(); }
};

}  // namespace supple::gui::test
#endif
