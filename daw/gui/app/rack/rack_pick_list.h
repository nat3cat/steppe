// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "supple/ui/root.h"

namespace supple::gui {

struct PickRow {
    std::string label, detail, key;
    std::string search{};  // more words that match (an id, tags, a description)
    std::vector<std::string> tags{};
    std::string related{};
};

// A search field over a list: the plug-in parameters a cable can modulate, or
// the modules to add at the pointer. Enter or a double click chooses; Escape
// closes. Without rows it says why (`note`).
struct PickListOptions {
    std::string id, title;
    std::vector<PickRow> rows;
    std::string note;
    std::string text = {};  // typed so far
    std::string placeholder;
    float width = 300;
    std::function<void(const PickRow&)> chosen;
};
void openPickList(ui::Root& root, PickListOptions options, ui::Point at);

}  // namespace supple::gui
