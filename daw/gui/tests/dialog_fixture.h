// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// An engine and an empty window for a dialog to open in.
#pragma once

#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <filesystem>
#include <memory>
#include <string>
#include <utility>

#include "gui_fixture.h"
#include "image_checks.h"
#include "supple/engine/app.h"
#include "supple/json/parse.h"
#include "supple/ui/root.h"
#include "test_support.h"

namespace supple::gui::test {

struct DialogFixture : OffscreenWindow, TestEngine {
    std::filesystem::path dir;
    std::unique_ptr<ui::Root> root;
    bool ok = false;

    // `name`: the test's folder and window. `prepare` adds to the engine's options.
    explicit DialogFixture(const std::string& name, int width = 1400, int height = 900,
                           const std::function<void(engine::AppOptions&)>& prepare = {}) {
        dir = freshConfigDir(name.c_str());
        if (!openWindow((name + "-test").c_str(), width, height)) return;
        engine::AppOptions options;
        options.workdir = dir;
        if (prepare) prepare(options);
        startEngine(std::move(options), Attach::No);
        root = std::make_unique<ui::Root>(*window, fonts, ui::Theme::dark());
        root->setContent(std::make_unique<ui::Node>("window"));
        root->frame(false);
        ok = true;
    }
    ~DialogFixture() {
        root.reset();
        dispatcher.reset();
        app.reset();
        std::filesystem::remove_all(dir);
    }

    json::Value exec(const std::string& command, const std::string& args) {
        return requireValue(dispatcher->execute(
            {command, json::parse(args).value(), {cmd::Origin::Type::Test, "dialog-test", {}}}));
    }
    ui::Node* node(const std::string& id) {
        ui::Node* n = root->find(id);
        REQUIRE_MESSAGE(n, id);
        return n;
    }
    ui::Point centre(const ui::Node* n) {
        const ui::Rect b = n->bounds();
        return {b.x + b.w / 2, b.y + b.h / 2};
    }
    void snapshot(const char* name) { gui::test::snapshot(*root, name); }
};

}  // namespace supple::gui::test
