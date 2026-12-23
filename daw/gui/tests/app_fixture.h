// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The whole app, built offscreen as main() builds it, with its files and its
// settings in a folder of its own.
#pragma once

#include <SDL3/SDL_events.h>

#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include <doctest/doctest.h>

#include "gui_fixture.h"
#include "image_checks.h"
#include "shell/application.h"
#include "supple/actions/actions.h"
#include "supple/json/parse.h"

namespace supple::gui::test {

struct WholeApp {
    ScratchDir scratch;
    std::unique_ptr<Application> gui;  // null: no offscreen window here (the skip was reported)

    explicit WholeApp(const std::string& stem = "whole-app", int width = 1280, int height = 800,
                      std::filesystem::path project = {})
        : scratch(stem) {
        start(width, height, std::move(project));
    }
    // Ends the app, as closing it does, and starts it again on the same folder.
    void restart(std::filesystem::path project = {}) {
        gui.reset();
        start(1280, 800, std::move(project));
    }
    explicit operator bool() const { return gui != nullptr; }
    Application* operator->() const { return gui.get(); }
    Application& operator*() const { return *gui; }

    // Brings the window up to date and draws it, as a pass of the loop does.
    void frame() {
        gui->loop.pass();
        gui->root.frame(false);
    }
    json::Value exec(const std::string& command, std::string_view args = "{}") {
        auto r = gui->dispatcher.execute(
            {command, json::parse(args).value(), {cmd::Origin::Type::Test, "whole-app", {}}});
        INFO(command << ": " << (r ? std::string() : r.error().toString()));
        REQUIRE(r);
        frame();
        return *r;
    }
    void key(const char* chord) {
        const auto c = actions::parseChord(chord);
        REQUIRE(c);
        gui->root.key(c->key, c->mods);
        frame();
    }
    ui::Node& node(const std::string& id) {
        ui::Node* found = gui->root.find(id);
        REQUIRE_MESSAGE(found, id);
        return *found;
    }
    void click(const std::string& id) {
        REQUIRE_MESSAGE(gui->root.click(id), id);
        frame();
    }
    const std::string& note() const { return gui->shell.note.text(); }

  private:
    void start(int width, int height, std::filesystem::path project) {
        Options options;
        options.offscreen = true;
        options.serve = false;
        options.audio = "none";
        options.workdir = scratch.path;
        options.width = width;
        options.height = height;
        auto window = Application::MainWindow::open(options);
        if (!offscreenStarted(window)) return;
        engine::AppOptions engineOptions = Application::engineOptions(options);
        engineOptions.pluginPath = {std::filesystem::path(SUPPLE_SESSION_CLAP_DIR),
                                    std::filesystem::path(SUPPLE_CLAP_DIR) / "Script Player.clap"};
        auto engine = engine::EngineApp::create(engineOptions);
        REQUIRE(engine);
        installScanned(**engine, engineOptions.pluginPath);
        if (!project.empty()) REQUIRE((*engine)->open(project));
        gui = std::make_unique<Application>(std::move(options), std::move(*window),
                                            std::move(*engine));
        frame();
    }
};

}  // namespace supple::gui::test
