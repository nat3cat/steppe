// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "rack/rack_pick_list.h"

#include <algorithm>
#include <optional>
#include <utility>

#include "rack/rack_search.h"
#include "supple/ui/list.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"

namespace supple::gui {

namespace {

class PickList : public ui::Node {
  public:
    PickList(ui::Root& root, PickListOptions options);
    void focusSearch();
    void paint(ui::Canvas&) override {}
    bool onText(std::string_view typed) override;
    std::string valueText() const override {
        std::string out;
        for (std::size_t i : matches_) out += (out.empty() ? "" : " | ") + options_.rows[i].label;
        return out;
    }

  private:
    void filter(const std::string& q);
    void choose();
    ui::Root& root_;
    PickListOptions options_;
    std::vector<std::size_t> matches_;
    ui::TextField* search_ = nullptr;
    ui::List* list_ = nullptr;
};

PickList::PickList(ui::Root& root, PickListOptions options)
    : Node(options.id), root_(root), options_(std::move(options)) {
    const std::string& id = options_.id;
    layout.dir = ui::Layout::Dir::Column;
    layout.width = ui::SizeRule::fixed(options_.width);
    layout.padding = ui::Insets::all(10);
    layout.gap = 6;
    auto& heading = emplace<ui::Heading>(id + ".title", ui::Icon::Rack, options_.title);
    heading.layout.height = ui::SizeRule::fixed(26);
    if (options_.rows.empty()) {
        layout.height = ui::SizeRule::content();
        auto& line =
            emplace<ui::Label>(id + ".note", options_.note, ui::Font::Ui, "small", "ink-quiet");
        line.layout.height = ui::SizeRule::fixed(20);
        return;
    }
    layout.height = ui::SizeRule::fixed(
        std::min(380.0f, 124.0f + 32.0f * static_cast<float>(options_.rows.size())));
    search_ = &emplace<ui::TextField>(id + ".search", options_.text, options_.placeholder);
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
        const PickRow& row = options_.rows[matches_[i]];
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
    filter(options_.text);
}

bool PickList::onText(std::string_view typed) {
    if (!search_) return false;
    root_.focus(search_);
    return search_->onText(typed);
}

void PickList::filter(const std::string& q) {
    const RackSearch search(q);
    std::vector<std::pair<int, std::size_t>> ranked;
    for (std::size_t i = 0; i < options_.rows.size(); ++i) {
        const auto& row = options_.rows[i];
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
    const PickRow chosen = options_.rows[matches_[*row]];  // closing destroys the list
    auto run = options_.chosen;
    root_.closePopup();
    run(chosen);
}

void PickList::focusSearch() {
    if (!search_) return;
    root_.focus(search_);
    if (!options_.text.empty()) search_->setText(options_.text);  // the cursor after it
}

}  // namespace

void openPickList(ui::Root& root, PickListOptions options, ui::Point at) {
    auto list = std::make_unique<PickList>(root, std::move(options));
    PickList& opened = *list;
    root.openPopup(std::move(list), {at.x, at.y, 0, 0});
    opened.focusSearch();
}

}  // namespace supple::gui
