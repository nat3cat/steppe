// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio

#include "workspace.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "panel_grip.h"
#include "panel_height.h"
#include "supple/ui/root.h"
#include "supple/ui/widgets.h"

namespace supple::gui {
namespace {

// A page owns only the space given to a dock. The dock owns its open state
// and preferred height. Hiding a page preserves the selection and edits.
class Page final : public DockSlot {
  public:
    Page(std::string id, std::unique_ptr<ui::Node> node)
        : DockSlot(std::move(id)), panel(add(std::move(node))) {
        clipsChildren = true;
        for (const auto& child : panel.children())
            if (auto* grip = dynamic_cast<PanelGrip*>(child.get())) grip_ = grip;
    }

    void place(const ui::Canvas& c, ui::Rect area, bool show, float limit, bool fillsView = false) {
        allowance = limit;
        visible = show;
        if (!visible) return;
        if (grip_) grip_->visible = !fillsView;
        setBounds(area);
        panel.arrange(c, area);
    }

    ui::Node& panel;
    ui::TabButton* tab = nullptr;
    bool wasOpen = false;

  private:
    PanelGrip* grip_ = nullptr;
};

// The slots always retain their order in the node tree, even when a short
// display calls for tabs. This also keeps keyboard traversal predictable.
class Center final : public ui::Node {
  public:
    Center(std::unique_ptr<ui::Node> arrangement, std::unique_ptr<ui::Node> editor,
           std::unique_ptr<ui::Node> mixer)
        : Node("center") {
        tabs_ = &emplace<ui::PanelBar>("workspace.tabs", kTabHeight);
        tabs_->layout.padding = {6, 3, 6, 3};
        auto addPage = [&](const char* name, ui::Icon icon, const char* label,
                           std::unique_ptr<ui::Node> child) -> Page* {
            if (!child) return nullptr;
            auto* page = &emplace<Page>(std::string("workspace.") + name, std::move(child));
            auto& tab = tabs_->emplace<ui::TabButton>(
                std::string("workspace.show.") + name, icon, label, [this, page] { select(page); },
                [this, page] { return active_ == page; });
            tab.layout.width = ui::SizeRule::fraction();
            tab.layout.maxWidth = 156;
            tab.layout.height = ui::SizeRule::fixed(kTabHeight - 6);
            page->tab = &tab;
            return page;
        };
        tracks_ = addPage("tracks", ui::Icon::Arrange, "Arrange", std::move(arrangement));
        editor_ = addPage("editor", ui::Icon::Piano, "Editor", std::move(editor));
        mixer_ = addPage("mixer", ui::Icon::Mixer, "Mixer", std::move(mixer));
        active_ = tracks_;
    }

    void request(Page* page) {
        requested_ = page;
        relayout();
    }
    void arrange(const ui::Canvas& c, const ui::Rect& b) override {
        setBounds(b);
        auto open = [](const Page* page) { return page && page->panel.visible; };
        auto minimum = [&](const Page* page) {
            return open(page) ? page->panel.layout.minHeight : 0.f;
        };
        const float first = minimum(editor_), second = minimum(mixer_);
        const bool both = open(editor_) && open(mixer_);
        const bool stacked = b.h >= kTrackSpace + first + second;
        const bool tabs = !stacked && (open(editor_) || open(mixer_));
        const bool whole = tabs && b.h < kTrackSpace + kTabHeight + std::max(first, second);
        for (auto* page : {editor_, mixer_}) {
            if (!page) continue;
            if (open(page) && !page->wasOpen) active_ = page;
            page->wasOpen = open(page);
        }
        if (open(requested_)) active_ = requested_;
        requested_ = nullptr;
        if (!open(active_) || (tabs && !whole && active_ == tracks_))
            active_ = open(editor_) ? editor_ : open(mixer_) ? mixer_ : tracks_;

        tabs_->visible = tabs;
        tracks_->tab->visible = whole;
        for (auto* page : {editor_, mixer_})
            if (page) page->tab->visible = tabs && open(page);

        // Take any shortage from the flexible part of both docks, in
        // proportion. Each grip still has a hard stop at its neighbour.
        auto desired = [&](const Page* p) {
            return open(p) && (!tabs || active_ == p)
                       ? std::max(minimum(p), p->panel.layout.height.value)
                       : 0.f;
        };
        const float maxSpace =
            std::max(0.f, b.h - (tabs ? kTabHeight : 0.f) - (whole ? 0.f : kTrackSpace));
        float editH = desired(editor_), mixH = desired(mixer_);
        if (whole) {
            editH = active_ == editor_ ? maxSpace : 0;
            mixH = active_ == mixer_ ? maxSpace : 0;
        } else if (editH + mixH > maxSpace) {
            if (both && stacked) {
                const float room = std::max(0.f, maxSpace - first - second);
                const float fraction =
                    (editH - first) / std::max(1.f, editH + mixH - first - second);
                editH = first + std::floor(room * fraction);
                mixH = maxSpace - editH;
            } else {
                editH = std::min(editH, maxSpace);
                mixH = std::min(mixH, maxSpace);
            }
        }
        const float top = b.bottom() - mixH - editH;
        const float tabY = top - (tabs ? kTabHeight : 0);
        const float trackY = b.y + (whole ? kTabHeight : 0);
        const float trackH = whole ? maxSpace : tabY - b.y;
        tracks_->place(c, {b.x, trackY, b.w, trackH}, !whole || active_ == tracks_, trackH);
        if (tabs) tabs_->arrange(c, {b.x, whole ? b.y : tabY, b.w, kTabHeight});
        auto dock = [&](Page* p, float y, float h, float reserved) {
            if (!p) return;
            p->place(c, {b.x, y, b.w, h}, h > 0, std::max(0.f, maxSpace - (tabs ? 0 : reserved)),
                     whole);
        };
        dock(editor_, top, editH, mixH);
        dock(mixer_, b.bottom() - mixH, mixH, editH);
    }

  private:
    void select(Page* page) {
        if (active_ == page) return;
        active_ = page;
        relayout();
        if (root()) root()->damageAll();
    }
    static constexpr float kTrackSpace = 176, kTabHeight = 34;
    Page *tracks_ = nullptr, *editor_ = nullptr, *mixer_ = nullptr, *active_ = nullptr,
         *requested_ = nullptr;
    ui::PanelBar* tabs_ = nullptr;
};

class Workspace final : public ui::Node {
  public:
    Workspace(std::unique_ptr<ui::Node> transport, std::unique_ptr<ui::Node> notice,
              std::unique_ptr<ui::Node> arrangement, DockPanels panels,
              std::unique_ptr<ui::Node> status)
        : Node("shell"),
          deck_(add(std::move(transport))),
          notice_(add(std::move(notice))),
          center_(emplace<Center>(std::move(arrangement), std::move(panels.editor),
                                  std::move(panels.mixer))),
          side_(panels.sidebar ? &add(std::move(panels.sidebar)) : nullptr),
          status_(add(std::move(status))) {}

    void arrange(const ui::Canvas& c, const ui::Rect& b) override {
        setBounds(b);
        const bool bottom = c.theme().design() == ui::Design::Ion;
        const bool analog = c.theme().design() == ui::Design::Ochre;
        const float deck = (bottom || analog) && b.h >= 575 ? 76.f : deck_.layout.height.value;
        const float status = status_.layout.height.value;
        const float y = b.y + (bottom ? 0 : deck);
        const float end = b.bottom() - status;
        deck_.arrange(c, {b.x, bottom ? end - deck : b.y, b.w, deck});
        status_.arrange(c, {b.x, end, b.w, status});
        float banner = 0;
        if (notice_.visible) {
            banner = notice_.measure(c, {b.w, b.h}).h;
            notice_.arrange(c, {b.x, y, b.w, banner});
        }
        const float h = std::max(0.f, b.h - deck - status - banner);
        float width = 0;
        if (side_ && side_->visible) {
            side_->layout.maxWidth = std::max(240.f, b.w - 465);
            width = std::min(side_->layout.width.value, side_->layout.maxWidth);
            width = std::min(b.w, width);
            side_->arrange(c, {b.right() - width, y + banner, width, h});
        }
        center_.arrange(c, {b.x, y + banner, b.w - width, h});
    }

  private:
    ui::Node& deck_;
    ui::Node& notice_;
    Center& center_;
    ui::Node* side_;
    ui::Node& status_;
};

}  // namespace

std::unique_ptr<ui::Node> makeWorkspace(std::unique_ptr<ui::Node> transport,
                                        std::unique_ptr<ui::Node> notice,
                                        std::unique_ptr<ui::Node> arrangement, DockPanels panels,
                                        std::unique_ptr<ui::Node> status) {
    return std::make_unique<Workspace>(std::move(transport), std::move(notice),
                                       std::move(arrangement), std::move(panels),
                                       std::move(status));
}

void revealDock(ui::Node& panel) {
    if (auto* page = dynamic_cast<Page*>(panel.parent())) {
        static_cast<Center*>(page->parent())->request(page);
    }
}

}  // namespace supple::gui
