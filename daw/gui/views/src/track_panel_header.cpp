// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "track_panel_header.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "supple/ui/canvas.h"
#include "supple/ui/design.h"
#include "supple/ui/theme.h"
#include "supple/ui/widgets.h"

namespace supple::views {

// The track menu is separate from the four workspace tabs. An icon and a
// caption share one target in each tab, even on the compact panel.
class HeaderAction : public ui::Button {
  public:
    using Button::Button;
    void paint(ui::Canvas& c) override {
        const auto b = bounds();
        const auto& t = c.theme();
        const auto ink = ui::drawKey(c, b, {enabled, hovered(), pressed(), focused()});
        ui::drawIcon(c, ui::Icon::Plus, {b.x + 5, b.y, 18, b.h}, ink, 16);
        c.text({b.x + 24, b.y, b.w - 44, b.h}, valueText(), ui::Font::UiBold, t.type("small"), ink,
               ui::kCenter | ui::kMiddle);
        ui::drawIcon(c, ui::Icon::Down, {b.right() - 19, b.y, 16, b.h}, ink, 12);
    }
};

class HeaderToggle : public ui::Button {
  public:
    HeaderToggle(std::string id, std::string text, std::function<void()> run,
                 std::function<bool()> isOn)
        : Button(std::move(id), std::move(text), std::move(run)), on_(std::move(isOn)) {}
    bool on() const { return on_ && on_(); }
    std::string valueText() const override { return on() ? "on" : "off"; }  // as ui::Toggle
    void paint(ui::Canvas& c) override {
        const auto& t = c.theme();
        const auto b = bounds();
        const bool lit = on();
        const auto ink = t.color(lit ? "accent" : hovered() ? "ink" : "ink-quiet");
        if (lit || hovered() || pressed())
            c.fillRound(b.inset(1), t.radius("s"), t.color(lit ? "selection" : "hover"));
        if (focused()) c.strokeRound(b, t.radius("s"), t.color("focus"));
        if (lit) c.fillRect({b.x + 8, b.bottom() - 2, b.w - 16, 2}, ink);
        if (b.h < 32)
            ui::drawIcon(c, icon, b, ink, 17);
        else {
            ui::drawIcon(c, icon, {b.x, b.y + 2, b.w, b.h - 19}, ink, 20);
            c.text({b.x, b.bottom() - 20, b.w, 16}, text_, ui::Font::UiBold, t.type("caption"), ink,
                   ui::kCenter | ui::kMiddle);
        }
    }

  private:
    std::string text_ = Button::valueText();
    std::function<bool()> on_;
};

TcpHeader::TcpHeader(ArrangeView& view) : Node("tcp-header"), view_(view) {
    add_ = &emplace<HeaderAction>("tcp-header.add", "Add track", [this] {
        view_.tcpPanel().openAddMenu(add_->bounds(), ui::Placement::Below);
    });
    add_->hint = {"Add a track", {}};
    // The mixer and the racks window are the app's: it says whether each
    // is shown (TcpCallbacks), asked again each pass (refreshToggles).
    mixer_ = &emplace<HeaderToggle>(
        "tcp-header.mixer", "Mixer",
        [this] {
            if (view_.tcpCallbacks().mixer) view_.tcpCallbacks().mixer();
        },
        [this] { return shown(view_.tcpCallbacks().mixerShown); });
    mixer_->hint = {{}, "ui.mixer"};  // the action's own name and keys
    racks_ = &emplace<HeaderToggle>(
        "tcp-header.racks", "Racks",
        [this] {
            if (view_.tcpCallbacks().racks) view_.tcpCallbacks().racks();
        },
        [this] { return shown(view_.tcpCallbacks().racksShown); });
    racks_->hint = {{}, "ui.rack"};
    // The chord row and the clip launcher, as View > Chord row and
    // View > Clip launcher toggle them (gui.md §4.3, §4.15): the
    // state is the view's, so the menu and a project's own rule show
    // here too.
    chords_ = &emplace<HeaderToggle>(
        "tcp-header.chords", "Chords", [this] { view_.setChordRow(!view_.chordRowShown()); },
        [this] { return view_.chordRowShown(); });
    chords_->hint = {{}, "ui.view.chords"};
    clips_ = &emplace<HeaderToggle>(
        "tcp-header.clips", "Clips", [this] { view_.setLauncherShown(!view_.launcherShown()); },
        [this] { return view_.launcherShown(); });
    clips_->hint = {{}, "ui.clips"};
    mixer_->icon = ui::Icon::Mixer;
    racks_->icon = ui::Icon::Rack;
    chords_->icon = ui::Icon::Chords;
    clips_->icon = ui::Icon::Launcher;
}

void TcpHeader::refreshToggles() {
    const bool mixer = mixer_->on(), racks = racks_->on();
    if (mixer == mixerShown_ && racks == racksShown_) return;
    mixerShown_ = mixer;
    racksShown_ = racks;
    invalidate();
}

void TcpHeader::arrange(const ui::Canvas& c, const ui::Rect& r) {
    setBounds(r);
    const float h = std::min(46.f, std::floor(r.h * 0.46f));
    const float width = (r.w - 16) / 4;
    const float middle = r.y + (r.h - h - 6) * 0.5f;
    const float actionHeight = std::min(28.f, std::max(0.f, r.h - h - 10));
    add_->arrange(c, {r.right() - 115, std::floor(middle - actionHeight / 2), 105, actionHeight});
    float x = r.x + 8;
    for (auto* button : {mixer_, racks_, chords_, clips_}) {
        button->arrange(c, {x, r.bottom() - h - 6, width, h});
        x += width;
    }
}

void TcpHeader::paint(ui::Canvas& c) {
    const auto r = bounds();
    const auto& t = c.theme();
    c.fillRect(r, t.color("panel"));
    const auto b = add_->bounds();
    ui::drawHeading(c, {r.x + 12, b.y, b.x - r.x - 17, b.h},
                    r.w > 220 ? ui::Icon::Track : ui::Icon::None, "Tracks");
    c.fillRect({r.x, r.bottom() - 1, r.w, 1}, t.color("key-edge"));
    c.fillRect({r.right() - 1, r.y, 1, r.h - 1}, t.color("rule"));
}

}  // namespace supple::views
