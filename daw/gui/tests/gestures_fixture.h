// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The arrange view with an engine and the generated song, and what the tests of
// its gestures share.
#pragma once
#include <doctest/doctest.h>

#include <chrono>
#include <filesystem>
#include <thread>

#include "arrange/audio_edit.h"
#include "generated_media.h"
#include "gui_fixture.h"
#include "image_checks.h"
#include "shell/edit_runner.h"
#include "shell/generate.h"
#include "supple/engine/app.h"
#include "supple/gui/window.h"
#include "supple/model/active_take.h"
#include "supple/peaks/peaks.h"
#include "supple/ui/list.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"
#include "supple/ui/widgets.h"
#include "supple/views/arrange.h"
#include "supple/views/envelope_lane.h"
#include "supple/views/tcp.h"
#include "test_support.h"
#include "ui_driver.h"

namespace supple::gui::test::arrange {

struct Fixture : gui::test::OffscreenWindow, gui::test::TestEngine, gui::test::UiDriver {
    std::filesystem::path dir;
    std::unique_ptr<peaks::PeakService> peaks;
    std::unique_ptr<ui::Root> root;
    views::ArrangeView* view = nullptr;
    std::vector<model::Id> opened;
    std::vector<double> seeks;
    bool ok = false;

    Fixture(std::function<void()> jobFinished = {}) {
        dir = std::filesystem::temp_directory_path() /
              ("supple-gesture-test-" + std::to_string(testProcessId()));
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
        if (!openWindow("gesture-test", 1100, 600)) return;
        engine::AppOptions options;
        options.workdir = dir;
        options.jobFinishedHook = std::move(jobFinished);
        options.pluginPath = {std::filesystem::path(SUPPLE_SESSION_CLAP_DIR),
                              std::filesystem::path(SUPPLE_CLAP_DIR) / "Script Player.clap"};
        startEngine(std::move(options), gui::test::Attach::Yes);
        gui::test::linkGeneratedMedia(app->mediaDir());
        REQUIRE(gui::generateSession(*dispatcher, app->mediaDir(), 6));
        peaks = std::make_unique<peaks::PeakService>(dir / "cache", [](std::function<void()>) {});
        root = std::make_unique<ui::Root>(*window, fonts, ui::Theme::dark());
        auto arrange = std::make_unique<views::ArrangeView>(
            *peaks,
            [this](const model::MediaSource& src) {
                const std::filesystem::path path(src.path);
                return path.is_absolute() ? path : app->mediaDir() / path;
            },
            views::TransportSource{});
        view = arrange.get();
        root->setContent(std::move(arrange));
        view->installOverlay(*root);
        auto& g = view->gestures();
        g.pinVersion = [this](std::uint64_t version) { return app->versions().pin(version); };
        g.run = [this](const std::string& label, const std::vector<views::EditStep>& steps) {
            return gui::runEditSteps(*commands, label, steps);
        };
        g.onOpenMidi = [this](model::Id id) { opened.push_back(id); };
        g.onSeek = [this](double s) { seeks.push_back(s); };
        g.onError = [](const Error& e) { MESSAGE("gesture refused: " << e.toString()); };
        views::Viewport v = view->viewport();
        v.pixelsPerSecond = 16;  // the audio items and the MIDI items at bar 21 both visible
        view->setViewport(v);
        sync();
        ok = true;
    }
    ~Fixture() {
        view = nullptr;
        root.reset();
        peaks.reset();
        dispatcher.reset();
        app.reset();
        std::filesystem::remove_all(dir);
    }
    void sync() {
        view->show(app->head());
        root->frame(false);
    }
    // Until every job of `edits` has ended and is published.
    void finish(gui::AudioEdit& edits) {
        while (!edits.underway().empty()) {
            dispatcher->flushJobEvents();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        edits.poll();
        sync();
    }
    const model::Item& item(model::Id id) { return *app->head().items.find(id); }
    // The first item on a row whose active take is audio (or MIDI).
    model::Id itemOnRow(std::size_t row, bool midi = false) {
        const model::Session& s = app->head();
        const model::Id track = view->trackLayout().rows()[row].track;
        std::optional<model::Id> best;
        double bestPos = 1e300;
        for (const auto& e : s.items) {
            if (e.value->track != track) continue;
            const model::Take* t = model::activeTake(s, &*e.value);
            const bool isMidi = t && t->source && t->source->kind == model::Kind::Midi;
            if (isMidi != midi || e.value->position >= bestPos) continue;
            best = e.id;
            bestPos = e.value->position;
        }
        REQUIRE(best);
        return *best;
    }
    ui::Rect rectOf(model::Id id) {
        const model::Item& it = item(id);
        return view->lanes().itemRect(*view->trackLayout().indexOf(it.track), it);
    }
    float beatPx() {
        const model::Session& s = app->head();
        return static_cast<float>((s.timeMap->secondsAt(1) - s.timeMap->secondsAt(0)) *
                                  view->viewport().pixelsPerSecond);
    }

  protected:
    ui::Root& handRoot() override { return *root; }
    void afterAction() override { sync(); }
};

inline void rightClick(Fixture& f, ui::Point p) {
    f.pointer(ui::PointerEvent::Type::Down, p, {.button = 3});
    f.pointer(ui::PointerEvent::Type::Up, p, {.button = 3});
    f.sync();
}

// The menu bar's Item menu over `item` (selected first unless it is), opened
// in place of the item menu so pick and menuIndex read it.
inline void barMenu(Fixture& f, model::Id item) {
    auto& g = f.view->gestures();
    if (!g.isSelected(item)) g.select({item});
    f.root->closePopups();
    f.root->openPopup(ui::makeMenu("item.menu", g.itemBarMenu(), [&f] { f.root->closePopup(); }),
                      {0, 0, 1, 1});
    f.sync();
}

// Runs the open item menu's row `index` (by activation: a tall menu can be
// clamped to the window and scroll).
inline void pick(Fixture& f, int index) {
    auto* menu = dynamic_cast<ui::List*>(f.root->find("item.menu"));
    REQUIRE(menu);
    REQUIRE(static_cast<std::size_t>(index) < menu->count());
    auto activate = menu->onActivate;  // closes (destroys) the menu
    activate(static_cast<std::size_t>(index));
    f.sync();
}

inline std::size_t menuIndex(Fixture& f, std::string_view label) {
    const auto* menu = f.root->find("item.menu");
    REQUIRE(menu);
    const auto items = ui::menuItems(*menu);
    for (std::size_t i = 0; i < items.size(); ++i)
        if (items[i].label.starts_with(label)) return i;
    FAIL("missing menu entry: " << label);
    return 0;
}

inline void pick(Fixture& f, std::string_view label) {
    pick(f, static_cast<int>(menuIndex(f, label)));
}

// A point at height `y` inside `it` that no later item on its track covers.
inline ui::Point onItem(Fixture& f, model::Id it, float y) {
    const ui::Rect r = f.rectOf(it);
    for (float x = r.x + 8; x < r.right() - 8; x += 4)
        if (const auto h = f.view->gestures().hit({x, y}); h && h->item == it) return {x, y};
    FAIL("no free point on " << it.str());
    return {};
}

}  // namespace supple::gui::test::arrange
