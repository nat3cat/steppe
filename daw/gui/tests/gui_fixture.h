// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The startup every GUI test fixture shares: a scratch folder, the offscreen
// window with the app's fonts, and an engine with its commands on a
// dispatcher. Fixtures derive from the parts they use and keep their own
// members after them, so these are destroyed last (the engine before the
// window), as when each fixture declared them first.
#pragma once
#include <filesystem>
#include <memory>
#include <string>
#include "offscreen.h"
#include "supple/gui/window.h"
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
#include <utility>
#include "supple/cmd/bus.h"
#include "supple/engine/app.h"

namespace supple::gui::test {

// Whether the engine's scripts reach the fixture's dispatcher
// (EngineApp::attachCommands), as the app's do.
enum class Attach : bool { No, Yes };

struct TestEngine {
    std::unique_ptr<engine::EngineApp> app;
    cmd::Registry registry;
    std::unique_ptr<cmd::Dispatcher> dispatcher;

    // Creates the engine from `options` and registers its commands, then
    // `extra`'s (the GUI's, for fixtures that use them), before the
    // dispatcher is made.
    void startEngine(engine::AppOptions options, Attach attach,
                     const std::function<void(cmd::Registry&)>& extra = {}) {
        auto a = engine::EngineApp::create(std::move(options));
        REQUIRE(a);
        app = std::move(*a);
        engine::registerEngineCommands(registry);
        if (extra) extra(registry);
        dispatcher = std::make_unique<cmd::Dispatcher>(registry, *app);
        if (attach == Attach::Yes) app->attachCommands(*dispatcher);
    }
};

}  // namespace supple::gui::test
#endif
