// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

#include "supple/ui/root.h"

namespace supple::ui {
class List;
class TextField;
}  // namespace supple::ui

namespace supple::gui {

// A search field over a list, in a popup: the plug-in parameters a cable can
// modulate, or the modules to add at the pointer. Enter or a double click
// chooses; Escape closes. Without rows it says why (`note`).
struct PickRow {
    std::string label, detail, key;
    std::string search;  // more words that match (an id, tags, a description)
    std::vector<std::string> tags{};
    std::string related{};
};

class PickList : public ui::Node {
  public:
    PickList(ui::Root& root, std::string id, const std::string& title, std::vector<PickRow> rows,
             const std::string& note, const std::string& text, const std::string& placeholder,
             float width, std::function<void(const PickRow&)> chosen);
    ui::TextField* search() const { return search_; }
    void paint(ui::Canvas&) override {}
    bool onText(std::string_view typed) override;
    std::string valueText() const override {
        std::string out;
        for (std::size_t i : matches_) out += (out.empty() ? "" : " | ") + rows_[i].label;
        return out;
    }

  private:
    void filter(const std::string& q);
    void choose();
    ui::Root& root_;
    std::vector<PickRow> rows_;
    std::function<void(const PickRow&)> chosen_;
    std::vector<std::size_t> matches_;
    ui::TextField* search_ = nullptr;
    ui::List* list_ = nullptr;
};

}  // namespace supple::gui
