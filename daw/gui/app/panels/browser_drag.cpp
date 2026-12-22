// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "panels/browser_drag.h"

#include <algorithm>
#include <utility>

#include "supple/ui/canvas.h"
#include "supple/ui/design.h"
#include "supple/ui/theme.h"

namespace supple::gui {

namespace {

// The feedback: the place outlined, and the thing's name on a chip beside the
// pointer. The chip is quiet while there is nowhere to drop.
class Ghost : public ui::Node {
  public:
    explicit Ghost(std::shared_ptr<const BrowserDrag::View> view)
        : Node("browser.drag"), view_(std::move(view)) {}
    void arrange(const ui::Canvas&, const ui::Rect&) override {
        if (parent()) setBounds(parent()->bounds());
    }
    void paint(ui::Canvas& c) override {
        const BrowserDrag::View& d = *view_;
        if (!d.active) return;
        const ui::Theme& t = c.theme();
        const auto accent = t.color("accent");
        const std::optional<ui::Rect>& mark = d.place;
        const float radius = t.radius("s");
        if (mark && !mark->empty()) {
            c.fillRound(*mark, radius, accent.withAlpha(.11f));
            if (mark->w > 3 && mark->h > 3)
                c.strokeRound(mark->inset(1), radius, accent, 1.7f);
            else
                c.fillRect(*mark, accent);
        }
        const auto area = bounds().inset(6);
        if (area.w < 40 || area.h < 30) return;
        const float size = t.type("small");
        const float width =
            std::min({area.w, 326.f, c.textWidth(d.label, ui::Font::UiBold, size) + 45});
        float x = d.pos.x + 14;
        float y = d.pos.y + 14;
        if (x + width > area.right()) x = d.pos.x - width - 12;
        if (y + 30 > area.bottom()) y = d.pos.y - 42;
        const ui::Rect chip{std::clamp(x, area.x, std::max(area.x, area.right() - width)),
                            std::clamp(y, area.y, area.bottom() - 30), width, 30};
        const auto face = mark ? accent : t.color("raised");
        const auto ink = mark ? t.on(accent) : t.color("ink-quiet");
        c.fillRound({chip.x, chip.y + 2, chip.w, chip.h + 1}, radius + 1,
                    t.color("well").withAlpha(.8f));
        c.fillRound(chip, radius, face);
        if (!mark) c.strokeRound(chip, radius, t.color("rule"));
        ui::drawIcon(c, mark ? ui::Icon::Plus : ui::Icon::Layers, {chip.x + 8, chip.y, 18, chip.h},
                     ink, 16);
        c.text({chip.x + 31, chip.y, chip.w - 40, chip.h}, d.label, ui::Font::UiBold, size, ink);
    }
    std::string valueText() const override { return view_->label; }

  private:
    std::shared_ptr<const BrowserDrag::View> view_;
};

}  // namespace

void BrowserDrag::begin(const std::string& label) {
    end();
    view_->active = true;
    view_->label = label;
    ghost_ = root_.addOverlay(std::make_unique<Ghost>(view_));
}

void BrowserDrag::end() {
    *view_ = View{};
    root_.setDragCursor(std::nullopt);
    ghost_.reset();
    root_.damageAll();
}

bool BrowserDrag::step(ui::DragPhase phase, ui::Point at, std::optional<ui::Rect> place) {
    if (phase == ui::DragPhase::End) {
        end();
        return place.has_value();
    }
    view_->pos = at;
    view_->place = place;
    const bool atHome = home && home().contains(at);
    root_.setDragCursor(place || atHome ? ui::Cursor::Move : ui::Cursor::NotAllowed);
    root_.requestAnimationFrame();
    return false;
}

void BrowserDrag::toTrack(const std::string& label, ui::DragPhase phase, ui::Point at,
                          const std::function<void(const model::Id& track)>& drop) {
    if (phase == ui::DragPhase::Cancel) return end();
    if (phase == ui::DragPhase::Begin) begin(label);
    if (!view_->active) return;
    std::optional<TrackTarget> under;
    for (const TrackFinder& find : finders_)
        if ((under = find(at))) break;
    view_->track = under ? std::optional(under->track) : std::nullopt;
    if (step(phase, at, under ? std::optional(under->rect) : std::nullopt)) drop(under->track);
}

void BrowserDrag::toPlace(const std::string& label, ui::DragPhase phase, ui::Point at,
                          const Place& where, const std::function<void(ui::Point)>& drop) {
    if (phase == ui::DragPhase::Cancel) return end();
    if (phase == ui::DragPhase::Begin) begin(label);
    if (!view_->active) return;
    if (step(phase, at, where ? where(at) : std::nullopt)) drop(at);
}

}  // namespace supple::gui
