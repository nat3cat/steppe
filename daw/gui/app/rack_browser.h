// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The rack window's browser (docs/specs/rack.md §8): the module types to add,
// host first, then stock, library and project, and the rack patches.
#pragma once

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "supple/json/value.h"
#include "supple/rack/module_type.h"
#include "supple/ui/root.h"

namespace supple::rack {
class Catalog;
}

namespace supple::ui {
class Dropdown;
class ScrollView;
class TextField;
}  // namespace supple::ui

namespace supple::gui {

// A browser entry for a rack patch (a saved preset or a factory patch):
// "preset:<name>".
constexpr std::string_view kPresetPrefix = "preset:";

// A stock module's first tag chooses its home. The rest still work as
// cross-category filters. Library and project modules keep their own sections.
struct Category {
    std::string_view name;
    std::size_t order = 0;
};

class RackBrowser : public ui::Node {
  public:
    struct Entry {
        std::string id, name, description;
        std::vector<std::string> tags;
        rack::Origin origin = rack::Origin::Stock;
        // A rack patch ("preset:<name>"), listed in the Patches view: the
        // user's saved preset, or a factory patch that ships with the app.
        bool preset = false, factory = false;
        std::string detail;  // the hover card's last line (what it holds)
        Category category{};
        std::string extra{};    // control and jack labels, or module keys
        std::string related{};  // choice labels, or tags of a patch's modules
        std::string terms() const {
            return std::string(category.name) + " " + detail + " " + extra;
        }
    };
    struct Hooks {
        std::function<void(const std::string& type)> add;
        // A right-click on a row.
        std::function<void(const std::string& type, ui::Point at)> menu;
        // A row dragged out over the window (none: back over the list or done).
        std::function<void(const std::string& name, std::optional<ui::Point> at)> dragOver;
        std::function<void(const std::string& type, ui::Point at)> drop;
    };
    explicit RackBrowser(Hooks hooks);
    void arrange(const ui::Canvas& c, const ui::Rect& b) override;
    void setEntries(std::vector<Entry> entries);

  private:
    std::string& category() { return patches_ ? patchCategory_ : moduleCategory_; }
    void updateCategories();
    void updateTags();

  public:
    std::vector<std::string> shown() const;
    // The Patches view (the user's and the factory's rack patches) or the
    // Modules view (the module types: the default, so what it shows does
    // not move as patches come and go).
    void setPatches(bool on);
    bool patches() const { return patches_; }
    // The hover card away (the browser hidden).
    void dismissCard() { hideCard(); }
    void paint(ui::Canvas& c) override;
    void setTag(std::optional<std::string> tag);
    std::optional<std::string> tag() const { return tag_; }
    void focusSearch();
    // Tests: the switch's halves, and a shown row (by id), as window points.
    ui::Point viewAt(bool patches) const;
    std::optional<ui::Point> rowAt(const std::string& id) const;
    // The tags: one row (the chosen tag, then the most used) and "+N" for
    // the rest, or all of them, alphabetically, with "Less".
    void setTagsOpen(bool open);
    bool tagsOpen() const { return tagsOpen_; }
    // Tests: the chips shown, in order ("+N" and "Less" included), and where.
    std::vector<std::string> tagChips() const;
    std::optional<ui::Point> tagChipAt(const std::string& label) const;

  private:
    struct Row {
        std::optional<std::size_t> entry;  // none: a section heading
        std::string heading;
    };
    void filter();

    void showCard(std::size_t row, float y);
    void hideCard();

    class Views;
    class Card;
    class Tags;
    class List;

    Hooks hooks_;
    std::vector<Entry> entries_;
    std::vector<Row> rows_;
    std::vector<std::string> allTags_;     // alphabetical
    std::vector<std::string> commonTags_;  // the most used first
    bool tagsOpen_ = false;
    std::optional<std::string> tag_;
    bool patches_ = false;
    ui::Root::OverlayHandle card_;
    Card* cardNode_ = nullptr;
    Views* views_ = nullptr;
    ui::TextField* search_ = nullptr;
    ui::Dropdown* category_ = nullptr;
    std::string moduleCategory_, patchCategory_;
    ui::ScrollView* tagView_ = nullptr;
    Tags* tags_ = nullptr;
    List* list_ = nullptr;
};

// What can be added: Plugin… first, then the types by origin, as the
// Modules view lists them; then the rack patches, the user's before the
// factory's, as the Patches view does.
std::vector<RackBrowser::Entry> entriesOf(const rack::Catalog& catalog, const json::Value& presets);

}  // namespace supple::gui
