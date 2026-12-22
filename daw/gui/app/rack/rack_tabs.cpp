// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "rack/rack_tabs.h"

#include <algorithm>
#include <cmath>

#include "supple/ui/design.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"

namespace supple::gui {

std::string RackTabs::valueText() const {
    std::string out;
    for (const auto& t : tabs_)
        out += (out.empty() ? "" : " | ") + std::string(current_ == t.rack ? "*" : "") + t.label;
    return out;
}

void RackTabs::paint(ui::Canvas& c) {
    const ui::Theme& t = c.theme();
    const ui::Rect b = bounds();
    boxes_.assign(tabs_.size(), {});
    more_ = {};
    float x = b.x + 4;
    const auto maxTabs = static_cast<std::size_t>(std::max(1.f, std::floor((b.w - 42) / 91)));
    const bool overflow = tabs_.size() > maxTabs;
    const auto count = overflow ? std::max<std::size_t>(1, maxTabs - 1) : tabs_.size();
    const auto active = std::find_if(tabs_.begin(), tabs_.end(),
                                     [this](const Tab& tab) { return tab.rack == current_; });
    const std::size_t first =
        overflow && active != tabs_.end()
            ? std::min(tabs_.size() - count, static_cast<std::size_t>(active - tabs_.begin()))
            : 0;
    const float maxWidth = std::max(
        0.f,
        (b.w - (overflow ? 72 : 42)) / static_cast<float>(std::max<std::size_t>(1, count)) - 4);
    for (std::size_t i = first; i < first + count; ++i) {
        const auto& tab = tabs_[i];
        const float w = std::min(
            maxWidth, std::clamp(c.textWidth(tab.label, ui::Font::UiBold, 12) + 40, 88.f, 206.f));
        const ui::Rect r{x, b.y + (b.h - 30) / 2, w, 30};
        boxes_[i] = r;
        const bool on = current_ == tab.rack, over = hoverAt_ && r.contains(*hoverAt_);
        const auto tint = t.trackColor(tab.color).value_or(t.color("channel"));
        if (on || over) {
            c.fillRound(r, t.radius("s"),
                        on ? t.color("panel").toward(tint, 0.15f) : t.color("hover"));
            if (on) c.strokeRound(r, t.radius("s"), tint.withAlpha(0.45f));
        }
        c.fillCircle({r.x + 13, r.y + r.h / 2}, 3.8f, on ? tint : tint.withAlpha(0.7f));
        c.text({r.x + 23, r.y, r.w - 31, r.h}, tab.label, ui::Font::UiBold, t.type("small"),
               t.color(on ? "ink" : "ink-quiet"));
        x += w + 4;
    }
    auto key = [&](ui::Rect r, ui::Icon symbol) {
        const bool over = hoverAt_ && r.contains(*hoverAt_);
        if (over) c.fillRound(r, t.radius("s"), t.color("hover"));
        ui::drawIcon(c, symbol, r, t.color(over ? "ink" : "ink-quiet"), 18);
    };
    if (overflow) {
        more_ = {x, b.y + (b.h - 28) / 2, 28, 28};
        key(more_, ui::Icon::More);
        x += 29;
    }
    plus_ = {x, b.y + (b.h - 28) / 2, 28, 28};
    key(plus_, ui::Icon::Plus);
}

bool RackTabs::onPointer(const ui::PointerEvent& e) {
    using T = ui::PointerEvent::Type;
    if (e.type == T::Move || e.type == T::Enter) {
        hoverAt_ = e.pos;
        invalidate();
        return true;
    }
    if (e.type == T::Leave) {
        hoverAt_.reset();
        invalidate();
        return true;
    }
    if (e.type != T::Down) return false;
    if (more_.contains(e.pos) && e.button == 1 && root()) {
        std::vector<ui::MenuItem> items;
        for (const auto& tab : tabs_) {
            ui::MenuItem entry;
            entry.label = tab.label;
            entry.checked = tab.rack == current_;
            entry.swatch = root()->theme().trackColor(tab.color);
            entry.run = [select = hooks_.select, id = tab.rack] {
                if (select) select(id);
            };
            items.push_back(std::move(entry));
        }
        ui::openMenu(*this, "rack.tabs.all", std::move(items), more_);
        return true;
    }
    if (plus_.contains(e.pos) && e.button == 1) {
        if (hooks_.add) hooks_.add();
        return true;
    }
    for (std::size_t i = 0; i < boxes_.size() && i < tabs_.size(); ++i) {
        if (!boxes_[i].contains(e.pos)) continue;
        const model::Id id = tabs_[i].rack;
        if (e.button == 3) {
            if (hooks_.select) hooks_.select(id);
            if (hooks_.menu) hooks_.menu(id, e.pos);
        } else if (e.button == 1) {
            if (hooks_.select) hooks_.select(id);
            if (e.clicks >= 2 && hooks_.rename) hooks_.rename(id);
        }
        return true;
    }
    return true;
}

}  // namespace supple::gui
