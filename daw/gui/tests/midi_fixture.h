// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The MIDI editor in a window with an engine: a four-note item open to edit,
// and the hand that plays it.
#pragma once
#include <doctest/doctest.h>
#include <supple/test/result.h>
#include "gui_fixture.h"
#include "image_checks.h"
#include "product_fixture.h"
#include "ui_driver.h"

#include <SDL3/SDL.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>

#include "app_actions.h"
#include "control_map.h"
#include "midi_editor.h"
#include "midi_event_list.h"
#include "supple/json/write.h"
#include "supple/ui/popup.h"
#include "supple/ui/scroll_view.h"

namespace supple::gui::test {

template <class T>
doctest::Approx near(T v) {
    return doctest::Approx(static_cast<double>(v));
}

inline const cmd::Origin kTest{cmd::Origin::Type::Ui, "test", {}};

struct MidiFixture : OffscreenWindow, TestEngine, UiDriver {
    std::filesystem::path dir;
    views::Selection selection;
    std::unique_ptr<ui::Root> root;
    std::unique_ptr<AppActions> actions;
    std::unique_ptr<MidiEditor> editor;
    std::string item;
    bool ok = false;

    // `plugins`: the plug-in path (empty: the default).
    explicit MidiFixture(std::vector<std::filesystem::path> plugins = {}, int width = 1100,
                         int height = 560) {
        dir = freshConfigDir("midi");
        if (!openWindow("midi-test", width, height)) return;
        engine::AppOptions options;
        options.workdir = dir;
        if (!plugins.empty()) options.pluginPath = std::move(plugins);
        startEngine(std::move(options), Attach::No);
        root = std::make_unique<ui::Root>(*window, fonts, ui::Theme::dark());
        actions = std::make_unique<AppActions>(registry, *commands, selection,
                                               actions::Keymap::defaultFile(slug()));
        editor = std::make_unique<MidiEditor>(*root, *actions, *dispatcher, *app, selection);
        auto frame = std::make_unique<ui::Node>("window");
        frame->layout.dir = ui::Layout::Dir::Column;
        frame->emplace<ui::Node>("arrange").layout.height = ui::SizeRule::fraction();
        frame->add(editor->build());
        root->setContent(std::move(frame));
        root->onUnhandledKey = [this](const ui::KeyEvent& e) {  // as the app routes them
            const bool typing = root->focused() && root->focused()->role() == ui::Role::TextField;
            return actions->key(e.key, e.mods, typing, keySections(*root));
        };
        auto t = exec("track.add", R"({"name":"Keys"})");
        auto it =
            exec("item.add", R"({"track":")" + t["track"].asString() +
                                 R"(","position":4,"notation":"voice v; 1: C4:q E4:q G4:q C5:q"})");
        item = it["item"].asString();
        root->frame(false);
        ok = true;
    }
    ~MidiFixture() {
        editor.reset();
        actions.reset();
        root.reset();
        dispatcher.reset();
        app.reset();
        std::filesystem::remove_all(dir);
    }
    json::Value notes() { return exec("midi.notes", R"({"item":")" + item + R"("})")["notes"]; }
    // The Lanes menu's rows, a checked one as "[x] label"; the menu is closed again.
    std::vector<std::string> lanesMenu() {
        REQUIRE(root->click("midi.lanes"));
        root->frame(false);
        ui::Node* menu = root->find("midi.lanes.menu");
        REQUIRE(menu);
        std::vector<std::string> out;
        for (const auto& m : ui::menuItems(*menu))
            if (!m.separator) out.push_back((m.checked ? "[x] " : "") + m.label);
        root->closePopup();
        return out;
    }
    // Runs the Lanes menu's row `label`, as a click on it does.
    void pickLane(const std::string& label) {
        REQUIRE(root->click("midi.lanes"));
        root->frame(false);
        ui::Node* menu = root->find("midi.lanes.menu");
        REQUIRE(menu);
        std::function<void()> run;
        for (const auto& m : ui::menuItems(*menu))
            if (m.label == label) run = m.run;
        REQUIRE_MESSAGE(run, "no Lanes row " << label);
        root->closePopup();
        run();
        root->frame(false);
    }
    // The time of every pass the fixture makes. A test moves it on by hand:
    // no pass reads the real clock, so nothing here depends on how long the
    // machine has been up or how fast it runs.
    std::chrono::steady_clock::time_point now{std::chrono::hours(1)};
    // Input helpers run a frame that can collect a fast audition before
    // settleTrial gets control. Keep its ID for the cleanup check.
    std::string hearingBeforeSync;
    void frame() {
        hearingBeforeSync = editor->hearingJob();
        editor->sync(now);
        root->frame(false);
    }
    ui::Root& handRoot() override { return *root; }
    void afterEvent() override { frame(); }
    void afterAction() override {}
    // Where a note's middle is drawn, from the roll's geometry.
    ui::Point at(double itemBeat, int pitch) const {
        const auto& s = editor->state();
        const ui::Rect b = editor->roll()->bounds();
        return {b.x + static_cast<float>((itemBeat - s.scrollBeat) * s.pixelsPerBeat),
                b.y + static_cast<float>(s.topPitch - pitch) * s.rowHeight + s.rowHeight / 2};
    }
    ui::Point grip() const {
        const ui::Rect b = root->find("midi.grip")->bounds();
        return {b.x + b.w / 2, b.y + b.h / 2};
    }
    void golden(const char* name) { test::golden(*root, name); }
    void snapshot(const char* name, ui::Root* source = nullptr) {
        test::snapshot(source ? *source : *root, name);
    }
};

inline void showEventList(MidiFixture& f) {
    REQUIRE(f.editor->open(f.item));
    f.frame();
    REQUIRE(f.root->click("midi.list.toggle"));
    f.frame();
    REQUIRE(f.root->find("midi.list")->visible);
}

inline ui::Point eventCell(MidiFixture& f, std::size_t row, MidiEventList::Column column) {
    const auto* list = f.editor->eventList()->list();
    const auto b = list->bounds();
    return {b.x + (static_cast<float>(column) + 0.5f) * (b.w - ui::ScrollBar::kThickness) / 6,
            b.y + (static_cast<float>(row) + 0.5f) * list->rowHeight - list->scroll()};
}

inline void editEventCell(MidiFixture& f, std::size_t row, MidiEventList::Column column,
                          const std::string& text, bool commit = true) {
    const auto p = eventCell(f, row, column);
    f.click(p, {.clicks = 2});
    REQUIRE(f.root->focused() == f.root->find("midi.list.edit"));
    f.root->text(text);  // the inline field selects its old value
    f.root->key(commit ? SDLK_RETURN : SDLK_ESCAPE);
    f.frame();
}

// The fixture item's heard take given its own context and follow (schema
// 2.21) through a save and an open, as a file holds them.
// `context` is the points' JSON array, `follow` "key" or "chords".
inline void followTake(MidiFixture& f, const std::string& context, const std::string& follow) {
    const auto itemId = model::Id::parse(f.item);
    REQUIRE(itemId);
    const model::Item* item = f.app->head().items.find(*itemId);
    REQUIRE(item);
    REQUIRE(item->activeTake);
    const std::string take = item->activeTake->str();
    const auto path = f.dir / ("follow." + std::string(product::kSlug));
    auto args = json::Value::object({{"path", path.string()}});
    REQUIRE(f.dispatcher->execute({"project.save", args, kTest}));
    std::string bytes;
    {
        std::ifstream in(path, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    auto doc = requireValue(json::parse(bytes));
    json::Value& tk = doc["takes"][take];
    tk["context"] = json::parse(context).value();
    tk["follow"] = follow;
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << json::writeCompact(doc);
    }
    REQUIRE(f.app->open(path));
    REQUIRE(f.editor->open(f.item));
    f.frame();
}

}  // namespace supple::gui::test
