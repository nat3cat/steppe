// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "rack_pick_list.h"

#include <algorithm>
#include <optional>
#include <utility>

#include "rack_search.h"
#include "supple/ui/list.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"

namespace supple::gui {

PickList::PickList(ui::Root& root, std::string id, const std::string& title,
                   std::vector<PickRow> rows, const std::string& note, const std::string& text,
                   const std::string& placeholder, float width,
                   std::function<void(const PickRow&)> chosen)
    : Node(id), root_(root), rows_(std::move(rows)), chosen_(std::move(chosen)) {
    layout.dir = ui::Layout::Dir::Column;
    layout.width = ui::SizeRule::fixed(width);
    layout.padding = ui::Insets::all(10);
    layout.gap = 6;
    auto& heading = emplace<ui::Heading>(id + ".title", ui::Icon::Rack, title);
    heading.layout.height = ui::SizeRule::fixed(26);
    if (rows_.empty()) {
        layout.height = ui::SizeRule::content();
        auto& line = emplace<ui::Label>(id + ".note", note, ui::Font::Ui, "small", "ink-quiet");
        line.layout.height = ui::SizeRule::fixed(20);
        return;
    }
    layout.height =
        ui::SizeRule::fixed(std::min(380.0f, 124.0f + 32.0f * static_cast<float>(rows_.size())));
    search_ = &emplace<ui::TextField>(id + ".search", text, placeholder);
    search_->search = true;
    search_->layout.height = ui::SizeRule::fixed(32);
    list_ = &emplace<ui::List>(id + ".list");
    list_->layout.height = ui::SizeRule::fraction();
    list_->rowHeight = 32;
    auto& keys = emplace<ui::Label>(id + ".hint", "Enter chooses · Esc closes", ui::Font::Ui,
                                    "caption", "ink-faint");
    keys.layout.height = ui::SizeRule::fixed(16);
    search_->onChange = [this](const std::string& q) { filter(q); };
    search_->onSubmit = [this](const std::string&) { choose(); };
    search_->onCancel = [this] { root_.closePopup(); };
    search_->onOtherKey = [this](const ui::KeyEvent& e) { return list_->onKey(e); };
    list_->onActivate = [this](std::size_t) { choose(); };
    list_->paintRow = [this](ui::Canvas& c, std::size_t i, const ui::Rect& r, bool) {
        const ui::Theme& t = c.theme();
        const PickRow& row = rows_[matches_[i]];
        const float labelW = c.textWidth(row.label, ui::Font::Ui, t.type("small"));
        c.text({r.x + 8, r.y, r.w - 16, r.h}, row.label, ui::Font::Ui, t.type("small"),
               t.color("ink"));
        if (!row.detail.empty() && labelW + 30 < r.w) {
            c.save();
            c.clip({r.x + 18 + labelW, r.y, r.w - 26 - labelW, r.h});
            c.text({r.x + 18 + labelW, r.y, r.w - 26 - labelW, r.h}, row.detail, ui::Font::Ui,
                   t.type("caption"), t.color("ink-quiet"));
            c.restore();
        }
    };
    filter(text);
}

bool PickList::onText(std::string_view typed) {
    if (!search_) return false;
    root_.focus(search_);
    return search_->onText(typed);
}

void PickList::filter(const std::string& q) {
    const RackSearch search(q);
    std::vector<std::pair<int, std::size_t>> ranked;
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        const auto& row = rows_[i];
        const int rank =
            search.rank(row.label, row.key, row.detail + " " + row.search, row.tags, row.related);
        if (rank >= 0) ranked.emplace_back(rank, i);
    }
    std::sort(ranked.begin(), ranked.end());
    matches_.clear();
    for (const auto& r : ranked) matches_.push_back(r.second);
    list_->setCount(matches_.size());
    list_->select(matches_.empty() ? std::nullopt : std::optional<std::size_t>(0));
    if (!matches_.empty()) list_->scrollTo(0);
}

void PickList::choose() {
    const auto row = list_->selected();
    if (!row || *row >= matches_.size()) return;
    const PickRow chosen = rows_[matches_[*row]];  // closing destroys the list
    auto run = chosen_;
    root_.closePopup();
    run(chosen);
}

}  // namespace supple::gui
