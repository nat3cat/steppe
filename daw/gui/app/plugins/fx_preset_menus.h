// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The FX window's lists of saved chains and presets, and the header's buttons
// that open one (docs/specs/gui-editors.md#fx-window).
#pragma once

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "supple/json/value.h"
#include "supple/ui/popup.h"
#include "supple/ui/widgets.h"

namespace supple::ui {
class TextField;
}

namespace supple::gui::fx_detail {

// Modifier-aware buttons and menu activation keep scripted input and SDL
// input on the same path (Shift chooses replacement at either click).
class LoadChainButton : public ui::Button {
  public:
    explicit LoadChainButton(std::function<void(bool)> open);
    bool onPointer(const ui::PointerEvent& e) override {
        shift_ = (e.mods & ui::kShift) != 0;
        return Button::onPointer(e);
    }
    bool onKey(const ui::KeyEvent& e) override {
        shift_ = (e.mods & ui::kShift) != 0;
        return Button::onKey(e);
    }

  private:
    bool shift_ = false;
};

// The header's title: the shown chain and a caret (the UI font has no arrow
// glyphs); a click lists every strip to switch to.
class TrackButton : public ui::Button {
  public:
    using Button::Button;
    void paint(ui::Canvas& c) override;
};

// A bar that asks the name to save something under; hidden until it asks.
class SavePrompt : public ui::PanelBar {
  public:
    // Its nodes are `id`'s ("fx.chain.name"). `save` says whether the name was
    // taken; the bar stays until one is.
    SavePrompt(const std::string& id, const std::string& title,
               std::function<bool(const std::string& name)> save);
    std::string opener = {};  // the node that has the keyboard after it
    void ask();
    void dismiss();  // and lets go of what it holds

  private:
    void submit();
    void close();
    std::function<bool(const std::string&)> save_;
    ui::TextField* name_ = nullptr;
};

// The saved chains: a click loads one (Shift replaces), a right click offers
// to delete it (`remove` gets the preset's file name, true when it is gone).
class ChainMenu : public ui::PopupRows {
  public:
    ChainMenu(ui::Root& root, json::Value chains, bool replace,
              std::function<void(const std::string&, bool)> load,
              std::function<bool(const std::string&)> remove);
    bool onPointer(const ui::PointerEvent& e) override {
        shift_ = (e.mods & ui::kShift) != 0;
        return PopupRows::onPointer(e);
    }
    bool onKey(const ui::KeyEvent& e) override {
        shift_ = (e.mods & ui::kShift) != 0;
        return PopupRows::onKey(e);
    }

  private:
    void removeRow(std::size_t i);
    ui::Root& root_;
    json::Value chains_;
    bool replace_, shift_ = false;
    std::function<void(const std::string&, bool)> load_;
    std::function<bool(const std::string&)> remove_;
};

// One plugin's presets (fx.preset.list): the factory ones, the user's, those
// of the plug-in's own library under its groups, then "Save preset…". A click
// loads a preset; the user's have a delete mark at the right, and a right click
// on one offers Delete too (the others cannot be deleted).
class PresetMenu : public ui::PopupRows {
  public:
    struct Hooks {
        // `id` instead of a name for one of the plug-in's own.
        std::function<void(const std::string& name, const std::string& source,
                           const std::string& id)>
            load;
        std::function<bool(const std::string& name)> remove;  // true when it is gone
        std::function<void()> save;
    };
    PresetMenu(ui::Root& root, const json::Value& presets, Hooks hooks);
    void show(const json::Value& presets);
    void filter(const std::string& text);  // part of a name or group; empty: all
    void loadFirst();                      // of those the filter leaves
    bool onPointer(const ui::PointerEvent& e) override;
    void onHover(bool on) override {
        if (!on) hoverDelete_.reset();
    }

  private:
    enum class Kind { Heading, Group, Factory, User, Own, Separator, Save };
    struct Entry {
        Kind kind;
        std::string name;
        std::string id = {}, group = {};  // of the plug-in's own
        bool factory = false;
    };
    static bool preset(Kind kind) {
        return kind == Kind::Factory || kind == Kind::User || kind == Kind::Own;
    }
    bool selectable(std::size_t i) const override {
        return preset(rows_[i].kind) || rows_[i].kind == Kind::Save;
    }
    void updateRows();
    void paintEntry(ui::Canvas& c, std::size_t i, const ui::Rect& r) const;
    static ui::Rect deleteMark(const ui::Rect& row) {
        return {row.right() - 30, row.y + (row.h - 22) / 2, 22, 22};
    }
    void offerDelete(std::size_t i, ui::Point at);
    ui::Root& root_;
    Hooks hooks_;
    std::vector<Entry> all_;   // the presets, in the order of their headings
    std::vector<Entry> rows_;  // what is shown of them, with headings
    std::string filter_;
    std::optional<std::size_t> hoverDelete_, pressedDelete_;
};

// The same for a plug-in with a library of its own, which may be large and is
// searched while the menu is open: a field that filters the rows, and a line
// that says what is missing.
class PresetPicker : public ui::Node {
  public:
    PresetPicker(ui::Root& root, const json::Value& listed, PresetMenu::Hooks hooks);
    void show(const json::Value& listed);  // fx.preset.list's result
    ui::TextField& search() { return *search_; }
    void paint(ui::Canvas&) override {}
    bool onText(std::string_view typed) override;

  private:
    ui::Root& root_;
    ui::TextField* search_ = nullptr;
    PresetMenu* menu_ = nullptr;
    ui::Label* note_ = nullptr;
};

}  // namespace supple::gui::fx_detail
