// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The app's root, actions and chrome over an engine, for tests of one part of
// the window at a time. app_fixture.h has the whole app.
#pragma once

#include <doctest/doctest.h>

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <utility>

#include "gui_fixture.h"
#include "help/help_support.h"
#include "image_checks.h"
#include "mixer/meter_feed.h"
#include "panels/actions_list.h"
#include "product_fixture.h"
#include "shell/app_actions.h"
#include "shell/chrome.h"
#include "shell/native_dialogs.h"
#include "shell/shell.h"
#include "supple/actions/actions.h"
#include "supple/engine/app.h"
#include "supple/gui/process.h"
#include "supple/json/parse.h"
#include "supple/peaks/peaks.h"
#include "supple/ui/controls.h"
#include "supple/ui/root.h"
#include "supple/views/selection.h"
#include "test_support.h"

namespace supple::gui::test {

using Paths = gui::NativeDialogs::Paths;

struct App : gui::test::OffscreenWindow, gui::test::TestEngine {
    std::filesystem::path dir;
    views::Selection selection;
    std::unique_ptr<ui::Root> root;
    std::unique_ptr<gui::AppActions> actions;
    std::unique_ptr<gui::Chrome> chrome;
    bool ok = false;
    // The engine's workers begin once this is false: a test may act while one runs.
    std::atomic<bool> holdJobs{false};
    void releaseJobs() {
        holdJobs.store(false);
        holdJobs.notify_all();
    }

    // `scratch`: the unsaved project's folder, relative to `dir` (as the
    // GUI's unsaved/<run>); empty keeps the engine's default.
    App(int width = 1000, int height = 640,
        gui::Platform::Driver driver = gui::Platform::Driver::Offscreen,
        const std::filesystem::path& scratch = {}) {
        dir = std::filesystem::temp_directory_path() /
              ("supple-app-test-" + std::to_string(testProcessId()));
        (void)gui::help::removeExportTree(dir);
        std::filesystem::create_directories(dir / "config");
        testConfigHome(dir / "config");
        if (!openWindow("app-test", width, height, driver)) return;
        engine::AppOptions options;
        options.workdir = dir;
        if (!scratch.empty()) options.scratchDir = dir / scratch;
        options.jobStartedHook = [this] { holdJobs.wait(true); };
        startEngine(std::move(options), gui::test::Attach::Yes,
                    [this](cmd::Registry& r) { gui::registerGuiCommands(r, selection); });
        root = std::make_unique<ui::Root>(*window, fonts, ui::Theme::dark());
        root->onUnhandledKey = [this](const ui::KeyEvent& e) {
            const bool typing = root->focused() && root->focused()->role() == ui::Role::TextField;
            return actions->key(e.key, e.mods, typing);
        };
        start({});
        ok = true;
    }
    // The actions and the window's bars over them; once more for a test that
    // keeps its MIDI controls in a file.
    void start(const std::filesystem::path& controlsFile) {
        auto next = std::make_unique<gui::AppActions>(
            registry, *commands, selection, actions::Keymap::defaultFile(slug()), controlsFile);
        next->addUi("ui.actions", "View: actions list",
                    [this] { gui::openActionsList(*root, *actions); });
        auto bars = std::make_unique<gui::Chrome>(*root, *next, gui::ChromeLayout::defaults(),
                                                  std::filesystem::path());
        auto frame = std::make_unique<ui::Node>("window");
        frame->layout.dir = ui::Layout::Dir::Column;
        frame->add(bars->build());
        frame->emplace<ui::Node>("body");
        root->setContent(std::move(frame));  // the old bars go before what they show
        chrome = std::move(bars);
        actions = std::move(next);
        root->frame(false);
    }
    ~App() {
        releaseJobs();
        chrome.reset();
        actions.reset();
        root.reset();
        dispatcher.reset();
        app.reset();
        (void)gui::help::removeExportTree(dir);
    }
    std::size_t tracks(std::string_view type = {}) const {
        std::size_t n = 0;
        for (const auto& e : app->head().tracks)
            n += type.empty() || model::stripTypeName(e.value->type) == type;
        return n;
    }
    void type(std::string_view text) {
        root->text(text);
        root->frame(false);
    }
    void snapshot(const char* name) { gui::test::snapshot(*root, name); }
    void key(const char* chord) {
        const auto c = actions::parseChord(chord);
        REQUIRE(c);
        root->key(c->key, c->mods);
        root->frame(false);
    }
    // Runs `command` with `args` (JSON text) from `origin`; it must succeed.
    json::Value exec(const std::string& command, std::string_view args = "{}",
                     cmd::Origin origin = {}) {
        auto r = dispatcher->execute({command, json::parse(args).value(), std::move(origin)});
        INFO(command << ": " << (r ? std::string() : r.error().toString()));
        REQUIRE(r);
        return *r;
    }
};

// The shell as the app builds it on `a`, over a peak service that runs its
// jobs at once (`runPeaks` false: never). The root lets go of the shell's
// views before the shell goes.
struct AppShell {
    peaks::PeakService peaks;
    gui::MeterFeed meters;
    gui::Shell shell;
    App& app;
    explicit AppShell(App& a, gui::StripMenus::InputsSource inputs = {}, bool runPeaks = true)
        : peaks(a.dir / "cache",
                [runPeaks](std::function<void()> job) {
                    if (runPeaks) job();
                }),
          shell(*a.commands, a.selection, "", peaks, meters, std::move(inputs)),
          app(a) {
        a.notices.onSay =
            a.notices.onError = [this](const std::string& text) { shell.setStatus(text); };
    }
    ~AppShell() {
        app.root->setContent(std::make_unique<ui::Node>("detached"));
        app.notices = {};
    }
};

// A control's rect as it is laid out (the toolkit arranges a container's
// children in the container's own space, so this is the point to press).
inline void pressAt(ui::Root& root, const ui::Node& node) {
    const ui::Rect b = node.bounds();
    const ui::Point at{b.x + b.w / 2, b.y + b.h / 2};
    root.pointer({ui::PointerEvent::Type::Move, at});
    root.pointer({ui::PointerEvent::Type::Down, at, 1});
    root.pointer({ui::PointerEvent::Type::Up, at, 1});
}

// The app's shell with its transport and the restart notice under it, as the GUI builds it.
struct NoticeShell {
    peaks::PeakService peaks;
    gui::MeterFeed meters;
    gui::Shell shell;
    // `withMenus`: the window as the app builds it, the menu row above the shell.
    explicit NoticeShell(App& a, bool withMenus = false)
        : peaks(a.dir / "cache", [](std::function<void()> f) { f(); }),
          shell(*a.commands, a.selection, "", peaks, meters) {
        if (!withMenus) {
            a.root->setContent(shell.build(*a.root, *a.actions));
        } else {
            auto frame = std::make_unique<ui::Node>("window");
            frame->layout.dir = ui::Layout::Dir::Column;
            frame->add(a.chrome->build());
            frame->add(shell.build(*a.root, *a.actions));
            a.root->setContent(std::move(frame));
        }
        a.root->frame(false);
    }
};

}  // namespace supple::gui::test
