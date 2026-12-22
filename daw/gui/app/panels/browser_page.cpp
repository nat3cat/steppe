// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "panels/browser_page.h"

#include <algorithm>
#include <cctype>
#include <string_view>
#include <utility>

#include "supple/ui/canvas.h"
#include "supple/ui/root.h"
#include "supple/ui/text_field.h"
#include "supple/ui/theme.h"
#include "supple/ui/widgets.h"

namespace supple::gui {
namespace {

// Play and Stop are one button: wide enough for either, so that it and Add
// stay where they are when it changes. Add beside it is as wide.
constexpr float kPlayWidth = 76;

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

void paintItem(ui::Canvas& c, const ui::Rect& r, const BrowserItem& item) {
    const auto& t = c.theme();
    const auto w =
        std::min(r.w * 0.43f, c.textWidth(item.detail, ui::Font::Mono, t.type("caption")) + 1);
    const auto tint = t.color(item.icon == ui::Icon::Folder    ? "ink-quiet"
                              : item.icon == ui::Icon::Midi    ? "track-violet"
                              : item.icon == ui::Icon::Effects ? "track-blue"
                                                               : "accent");
    ui::drawIcon(c, item.icon, {r.x + 9, r.y, 18, r.h}, tint, 16);
    c.text({r.x + 34, r.y, std::max(0.f, r.w - 52 - w), r.h}, item.name,
           item.folder ? ui::Font::UiBold : ui::Font::Ui, t.type("small"), t.color("ink"));
    c.text({r.right() - w - 9, r.y, w, r.h}, item.detail, ui::Font::Mono, t.type("caption"),
           t.color("ink-quiet"), ui::kRight | ui::kMiddle);
}

std::string cutStart(const ui::Canvas& c, const std::string& text, float size, float width) {
    auto fits = [&](const std::string& s) { return c.textWidth(s, ui::Font::Mono, size) <= width; };
    if (fits(text)) return text;
    // From the left, the first separator from which the rest fits.
    for (std::size_t i = 1; i < text.size(); ++i)
        if ((text[i] == '/' || text[i] == '\\') && fits("\u2026" + text.substr(i)))
            return "\u2026" + text.substr(i);
    // One long name: its end, cut on a UTF-8 boundary.
    for (std::size_t i = 1; i < text.size(); ++i) {
        if ((static_cast<unsigned char>(text[i]) & 0xC0) == 0x80) continue;
        if (fits("\u2026" + text.substr(i))) return "\u2026" + text.substr(i);
    }
    return "\u2026";
}

}  // namespace

void PathLabel::setText(const std::string& text) {
    if (text == text_) return;
    text_ = text;
    invalidate();
}

void PathLabel::paint(ui::Canvas& c) {
    const ui::Theme& t = c.theme();
    const float size = t.type("caption");
    shown_ = cutStart(c, text_, size, bounds().w);
    c.text(bounds(), shown_, ui::Font::Mono, size, t.color("ink-quiet"));
}

BrowserPage::BrowserPage(std::string id) : Node(std::move(id)) {
    layout.dir = ui::Layout::Dir::Column;
    layout.padding = ui::Insets::all(12);
    layout.gap = 8;
}

void BrowserPage::addResults(Texts texts) {
    texts_ = std::move(texts);
    search_ = &emplace<ui::TextField>(id() + ".search", "", texts_.search);
    search_->search = true;
    search_->layout.height = ui::SizeRule::fixed(32);
    search_->onChange = [this](const std::string&) { filter(); };
    search_->onSubmit = [this](const std::string&) { add(list_->selected()); };
    search_->onOtherKey = [this](const ui::KeyEvent& e) { return list_->onKey(e); };
    list_ = &emplace<ui::List>(id() + ".results");
    list_->rowHeight = 32;
    list_->paintRow = [this](ui::Canvas& c, std::size_t i, const ui::Rect& r, bool) {
        if (i < shown_.size()) paintItem(c, r, row(i));
    };
    list_->onSelect = [this](std::size_t) { choose(); };
    list_->onActivate = [this](std::size_t i) { add(i); };
    list_->onDrag = [this](std::size_t i, ui::DragPhase phase, ui::Point at) {
        drag(i, phase, at);
    };
    auto& footer = emplace<ui::Node>(id() + ".footer");
    footer.layout.dir = ui::Layout::Dir::Row;
    footer.layout.height = ui::SizeRule::fixed(28);
    footer.layout.align = ui::Layout::Align::Center;
    footer.layout.gap = 6;
    footer.emplace<ui::Node>(id() + ".footer.rest").layout.width = ui::SizeRule::fraction();
    if (texts_.plays) {
        play_ = &footer.emplace<ui::Button>(id() + ".play", "Play", [this] {
            if (onPlay) onPlay();
        });
        play_->icon = ui::Icon::Play;
        play_->layout.width = ui::SizeRule::fixed(kPlayWidth);
    }
    add_ = &footer.emplace<ui::Button>(id() + ".add", "Add", [this] { add(list_->selected()); });
    add_->icon = ui::Icon::Plus;
    add_->primary = true;
    if (play_) add_->layout.width = ui::SizeRule::fixed(kPlayWidth);
    status_ = &emplace<ui::Label>(id() + ".status", "", ui::Font::Ui, "caption", "ink-quiet");
    status_->layout.height = ui::SizeRule::fixed(16);
    filter();
}

void BrowserPage::setItems(std::vector<BrowserItem> items, bool keepChosen) {
    const BrowserItem* was = keepChosen ? chosen() : nullptr;
    const std::string keep = was ? was->id : std::string();
    items_ = std::move(items);
    filter(keep);
}

void BrowserPage::clearSearch() {
    if (!search_->text().empty()) search_->setText("");
}

const BrowserItem* BrowserPage::chosen() const {
    const auto i = list_ ? list_->selected() : std::nullopt;
    return i && *i < shown_.size() ? &row(*i) : nullptr;
}

// By the search. The row with the id `keep` stays chosen.
void BrowserPage::filter(const std::string& keep) {
    const std::string query = lower(search_->text());
    shown_.clear();
    std::optional<std::size_t> hit;
    for (std::size_t i = 0; i < items_.size(); ++i) {
        if (!query.empty() && lower(items_[i].name).find(query) == std::string::npos) continue;
        if (!keep.empty() && items_[i].id == keep) hit = shown_.size();
        shown_.push_back(i);
    }
    if (!hit && !query.empty() && !shown_.empty()) hit = 0;
    const Empty& empty = items_.empty() ? texts_.none : texts_.noMatch;
    list_->setEmptyState(empty.icon, empty.title, empty.hint, id() + ".empty");
    list_->setCount(shown_.size());
    list_->select(hit);
    list_->invalidate();
    if (ui::Root* r = root()) r->relayout();
    choose();
}

// The buttons follow the chosen row.
void BrowserPage::choose() {
    const BrowserItem* item = chosen();
    add_->enabled = item != nullptr;
    if (play_) play_->enabled = item && item->playable;
    if (ui::Root* r = root()) r->damageAll();
    if (onChosen) onChosen();
}

void BrowserPage::add(std::optional<std::size_t> i) {
    if (!i || *i >= shown_.size() || !onAdd) return;
    const BrowserItem item = row(*i);  // a folder that opens replaces the rows
    onAdd(item);
}

void BrowserPage::drag(std::size_t i, ui::DragPhase phase, ui::Point at) {
    if (phase == ui::DragPhase::Begin && i < shown_.size() && !row(i).folder) dragged_ = row(i);
    if (!dragged_) return;
    const BrowserItem item = *dragged_;
    if (phase == ui::DragPhase::End || phase == ui::DragPhase::Cancel) dragged_.reset();
    if (onDrag) onDrag(item, phase, at);
}

void BrowserPage::setStatus(const std::string& text) {
    status_->setText(text);
    if (ui::Root* r = root()) r->damageAll();
}

std::string BrowserPage::status() const { return status_->text(); }

void BrowserPage::setPlaying(bool playing) {
    if (!play_) return;
    play_->icon = playing ? ui::Icon::Stop : ui::Icon::Play;
    play_->setText(playing ? "Stop" : "Play");
}

}  // namespace supple::gui
