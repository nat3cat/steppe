// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The mixer with an engine and the stock plug-ins, and what its tests share.
#pragma once
#include <doctest/doctest.h>

#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <string>
#include <vector>

#include "gui_fixture.h"
#include "image_checks.h"
#include "mixer/meter_feed.h"
#include "mixer/mixer.h"
#include "product_fixture.h"
#include "shell/app_actions.h"
#include "supple/engine/app.h"
#include "supple/gui/window.h"
#include "supple/json/parse.h"
#include "supple/ui/controls.h"
#include "supple/ui/forms.h"
#include "supple/ui/list.h"
#include "supple/ui/root.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"
#include "ui_driver.h"

namespace supple::gui::test::mixer {

inline bool near(float a, float b) { return std::fabs(a - b) < 0.6f; }

struct Fixture : gui::test::OffscreenWindow, gui::test::TestEngine, gui::test::UiDriver {
    std::filesystem::path dir;
    views::Selection selection;
    std::unique_ptr<ui::Root> root;
    std::unique_ptr<gui::AppActions> actions;
    std::unique_ptr<gui::MeterFeed> feed;
    std::unique_ptr<gui::Mixer> mixer;
    std::vector<std::string> editors, errors;  // ui.fx.editor calls; reported errors
    std::vector<std::string> enables;          // ui.fx.enable calls
    bool ok = false;

    Fixture() {
        dir = gui::test::freshConfigDir("mixer");
        if (!openWindow("mixer-test", 1400, 900)) return;
        engine::AppOptions options;
        options.workdir = dir;
        options.pluginPath = {std::filesystem::path(SUPPLE_SESSION_CLAP_DIR),
                              std::filesystem::path(SUPPLE_CLAP_DIR) / "Script Player.clap"};
        startEngine(std::move(options), gui::test::Attach::No);
        root = std::make_unique<ui::Root>(*window, fonts, ui::Theme::dark());
        actions = std::make_unique<gui::AppActions>(
            registry, *commands, selection, actions::Keymap::defaultFile(gui::test::slug()));
        actions->addUi("ui.fx.editor", "FX: open or close editor", "fx",
                       [this](const json::Value& v) -> Status {
                           editors.push_back(v.asString());
                           return {};
                       });
        actions->addUi("ui.fx.enable", "FX: enable a disabled plug-in", "fx",
                       [this](const json::Value& v) -> Status {
                           enables.push_back(v.asString());
                           return {};
                       });
        notices.onError = [this](const std::string& e) { errors.push_back(e); };
        feed = std::make_unique<gui::MeterFeed>([] { return std::vector<gui::StripReading>{}; });
        mixer = std::make_unique<gui::Mixer>(*root, *actions, *feed);
        auto frame = std::make_unique<ui::Node>("window");
        frame->layout.dir = ui::Layout::Dir::Column;
        frame->emplace<ui::Node>("arrange").layout.height = ui::SizeRule::fraction();
        frame->add(mixer->build());
        root->setContent(std::move(frame));
        mixer->setVisible(true);
        root->frame(false);
        ok = true;
    }
    ~Fixture() {
        mixer.reset();
        actions.reset();
        root.reset();
        dispatcher.reset();
        app.reset();
        std::filesystem::remove_all(dir);
    }

    std::string addTrack(const char* type, const char* name) {
        return exec("track.add",
                    std::string(R"({"type":")") + type + R"(","name":")" + name + R"("})")["track"]
            .asString();
    }
    std::string addFx(const std::string& track, const char* plugin) {
        return exec("fx.add", R"({"track":")" + track + R"(","plugin":")" + plugin + R"("})")["fx"]
            .asString();
    }
    // The time of every pass the fixture makes. A test moves it on by hand:
    // no pass reads the real clock, so nothing here depends on how long the
    // machine has been up or how fast it runs.
    std::chrono::steady_clock::time_point now{std::chrono::hours(1)};
    void refresh() {
        mixer->sync(now);
        root->frame(false);
    }
    const model::Track& track(const std::string& id) {
        return *app->head().tracks.find(*model::Id::parse(id));
    }
    std::vector<std::string> chain(const std::string& id) {
        std::vector<std::string> out;
        for (model::Id fx : track(id).chain) out.push_back(fx.str());
        return out;
    }
    std::vector<std::string> children(const std::string& id) {
        std::vector<std::string> out;
        for (model::Id c : track(id).children) out.push_back(c.str());
        return out;
    }
    const gui::Mixer::Strip& strip(const std::string& id) {
        for (const auto& s : mixer->strips())
            if (s.track == id) return s;
        FAIL("no strip " << id);
        return mixer->strips().front();
    }
    ui::Node* node(const std::string& id) {
        ui::Node* n = root->find(id);
        REQUIRE_MESSAGE(n, id);
        return n;
    }
    ui::Root& handRoot() override { return *root; }
    void afterEvent() override { root->frame(false); }
    void afterAction() override {}
    // A point on a strip no control uses: its name.
    ui::Point empty(const std::string& track) { return centre(node("mixer.name." + track)); }
    void snapshot(const char* name) { gui::test::snapshot(*root, name); }
    void golden(const char* name) { gui::test::golden(*root, name); }
};

inline bool is(const std::array<int, 3>& pixel, const ui::Color& c) {
    return std::abs(pixel[0] - static_cast<int>(std::lround(c.r * 255))) <= 2 &&
           std::abs(pixel[1] - static_cast<int>(std::lround(c.g * 255))) <= 2 &&
           std::abs(pixel[2] - static_cast<int>(std::lround(c.b * 255))) <= 2;
}

}  // namespace supple::gui::test::mixer
