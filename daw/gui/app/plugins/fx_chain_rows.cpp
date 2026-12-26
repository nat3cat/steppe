// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "plugins/fx_chain_rows.h"

#include <SDL3/SDL_keycode.h>

#include <algorithm>
#include <cmath>

#include "supple/ui/design.h"
#include "supple/ui/root.h"
#include "supple/views/envelope_lane.h"

namespace supple::gui::fx_detail {

Row::Row(std::string id, model::Id effect, std::function<void(unsigned mods, int clicks)> onSelect)
    : Node(std::move(id)), fx(effect), onSelect_(std::move(onSelect)) {
    interactive = true;
    focusable = true;
    layout.dir = ui::Layout::Dir::Column;
    layout.height = ui::SizeRule::content();
    layout.gap = 3;
    layout.padding = {46, 8, 10, 7};
}

void Row::paint(ui::Canvas& c) {
    const ui::Theme& t = c.theme();
    const auto b = bounds();
    const auto accent = t.color(disabledMark ? "meter-hot" : running ? "accent" : "ink-faint");
    const auto panel = t.color("panel");
    const auto face = selected    ? panel.toward(accent, 0.07f)
                      : hovered() ? t.color("raised")
                                  : panel;
    const auto radius = t.radius("m");
    c.fillRound(b, radius, face);
    c.strokeRound(b.inset(0.5f), radius, selected ? accent.toward(face, 0.35f) : t.color("rule"));
    if (disabledMark) c.fillRect({b.x + 1, b.y + 7, 3, b.h - 14}, accent);
    const auto mid = b.x + 23;
    ui::drawTrackNumber(c, {mid - 13, b.y + 11, 26, 20}, slot,
                        selected ? accent : t.color("ink-faint").toward(t.color("ink"), 0.34f));
    if (onDrag) {
        for (int i = 0; i < 3; ++i)
            for (float dx : {-3.f, 3.f})
                c.fillCircle({mid + dx, b.bottom() - 26 + 5 * i}, 1.24f, t.color("ink-faint"));
    } else
        ui::drawIcon(c, ui::Icon::Audio, {mid - 9, b.bottom() - 30, 18, 18}, t.color("ink-faint"));
    if (focused()) c.strokeRound(b.inset(1), radius, t.color("focus"));
    if (dragged) c.fillRound(b, radius, t.color("ground").withAlpha(0.5f));
    if (markerTop) c.fillRect({b.x, b.y - 3, b.w, 3}, t.color("focus"));
    if (markerBottom) c.fillRect({b.x, b.bottom(), b.w, 3}, t.color("focus"));
}

bool Row::onPointer(const ui::PointerEvent& e) {
    using T = ui::PointerEvent::Type;
    if (e.type == T::Down && e.button == 1) {
        pressAt_ = e.pos;
        moving_ = false;
        if (auto callback = onSelect_)
            callback(e.mods, e.clicks);  // may rebuild the rows: nothing after
        return true;
    }
    if (e.type == T::Move && onDrag && pressAt_) {
        if (!moving_ && std::hypot(e.pos.x - pressAt_->x, e.pos.y - pressAt_->y) < 4) return true;
        if (!moving_ && root()) root()->focus(this);  // Escape cancels
        moving_ = true;
        auto callback = onDrag;
        callback(ui::DragPhase::Move, e.pos);
        return true;
    }
    if (e.type == T::Up && e.button == 1) {
        const bool was = std::exchange(moving_, false);
        pressAt_.reset();
        if (was && onDrag) {
            auto callback = onDrag;
            callback(ui::DragPhase::End, e.pos);  // rebuilds the rows: nothing after
        }
        return true;
    }
    if (e.type == T::Cancel) {
        giveUp();
        return true;
    }
    return e.type == T::Down && e.button == 3 && onContext && onContext(e.pos);
}

bool Row::onKey(const ui::KeyEvent& e) {
    if (e.key != SDLK_ESCAPE || !moving_) return false;
    if (root()) root()->capture(nullptr);
    giveUp();
    return true;
}

void RowName::setModulation(bool modulated, bool on, bool frozen) {
    modulated_ = modulated;
    on_ = on;
    setMark(modulated ? std::string(views::kModMark) : std::string(),
            on && !frozen ? "signal-cv" : "ink-faint");
}

bool EmptyChainScroll::onPointer(const ui::PointerEvent& e) {
    if (e.type == ui::PointerEvent::Type::Down && e.button == 1 && e.clicks == 2) {
        add_(e.pos);
        return true;
    }
    return ScrollView::onPointer(e);
}

void EmptyFlow::paint(ui::Canvas& c) {
    const auto b = bounds();
    const auto& t = c.theme();
    const auto x = b.x + b.w / 2, y = b.y + 44;
    c.fillRound(b, t.radius("m"), t.color("panel"));
    for (const float d : {-1.f, 1.f}) {
        c.line({x + 19 * d, y}, {x + 80 * d, y}, t.color("ink-faint"));
        c.strokeCircle({x + 84 * d, y}, 4, t.color("ink-quiet"), 1.5f);
    }
    c.strokeRound({x - 18, y - 18, 36, 36}, t.radius("m"), t.color("rule"));
    ui::drawIcon(c, ui::Icon::Effects, {x - 18, y - 18, 36, 36}, t.color("accent"), 21);
    c.text({b.x, b.y + 72, b.w, 24}, "Double-click to add an effect", ui::Font::Ui, t.type("small"),
           t.color("ink-quiet"), ui::kCenter | ui::kMiddle);
}

void EmptyInputSpace::paint(ui::Canvas& c) {
    const auto b = bounds();
    const auto y = b.y + b.h / 2;
    const auto ink = c.theme().color(hovered() ? "accent" : "rule");
    c.strokeCircle({b.x + 23, y}, 3, ink, 1.5f);
    c.line({b.x + 26, y}, {b.right() - 26, y}, ink, 1.4f);
    c.strokeCircle({b.right() - 23, y}, 3, ink, 1.5f);
}

bool EmptyInputSpace::onPointer(const ui::PointerEvent& e) {
    if (e.type == ui::PointerEvent::Type::Down && e.button == 1 && e.clicks == 2) {
        add_();
        return true;
    }
    return false;
}

namespace {
constexpr float kRing = 5;  // how far RunsBadge's focus ring stands off its text
}

RunsBadge::RunsBadge(std::string id, std::vector<ui::TextRun> runs, std::function<void()> click)
    : RichText(std::move(id), std::move(runs), "caption"), click_(std::move(click)) {
    interactive = focusable = true;
    hint.name = "Where this plug-in runs";
    layout.height = ui::SizeRule::fixed(20);
}

void RunsBadge::paint(ui::Canvas& c) {
    constexpr float kArrow = 14;
    const ui::Theme& t = c.theme();
    const ui::Rect b = bounds();
    const float size = t.type("caption"), end = b.right() - kArrow;
    const bool lit = hovered() || press_.held();
    float x = b.x;
    for (const ui::TextRun& run : runs()) {
        const float w = std::clamp(c.textWidth(run.text, run.font, size) + 1, 0.f, end - x);
        const bool quiet = run.colorToken == "ink-quiet";
        c.text({x, b.y, w, b.h}, run.text, run.font, size,
               t.color(quiet && lit ? "ink" : run.colorToken));
        x += w;
    }
    ui::drawIcon(c, ui::Icon::Down, {x + 2, b.y, kArrow - 2, b.h},
                 t.color(lit ? "ink" : "ink-quiet"), kArrow - 2);
    if (focused())
        c.strokeRound({b.x - kRing, b.y, x + kArrow - b.x + 2 * kRing, b.h}, t.radius("s"),
                      t.color("focus"), 1.4f);
}

// The ring stands off the text, which is in line with the name above it.
void RunsBadge::onFocus(bool) {
    const ui::Rect b = bounds();
    invalidate({b.x - kRing, b.y, b.w + 2 * kRing, b.h});
}

bool RunsBadge::onPointer(const ui::PointerEvent& e) {
    return press_.handle(*this, e, [this] {
        if (auto callback = click_) callback();
    });
}

bool RunsBadge::onKey(const ui::KeyEvent& e) {
    if (e.key != SDLK_RETURN && e.key != SDLK_KP_ENTER) return false;
    if (auto callback = click_) callback();
    return true;
}

ui::Node& line(ui::Node& row, const std::string& id, float height) {
    auto& n = row.emplace<ui::Node>(id);
    n.layout.dir = ui::Layout::Dir::Row;
    n.layout.height = ui::SizeRule::fixed(height);
    n.layout.gap = 6;
    n.layout.align = ui::Layout::Align::Center;
    return n;
}

}  // namespace supple::gui::fx_detail
